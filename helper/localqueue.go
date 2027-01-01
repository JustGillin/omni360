package main

// Local games queued from the helper's 127.0.0.1 page: a dropped ISO is
// inspected and converted to GOD here, then the paired console pulls the
// prepared files. Already-built GOD packages, extracted XEX/XBE folders and
// XBLA/indie STFS packages skip conversion and are staged as they are.
//
// Console endpoints follow /pc/queue and /pc/done, on new paths so an older
// console that only asks /pc/queue never sees them:
//
//	GET /pc/local/queue
//	GET /pc/local/files?id=<id>&offset=<n>&limit=<m>
//	GET /pc/local/file/<id>/<rel>
//	GET /pc/local/done?id=
//	GET /pc/local/stopped?id=<id>&why=stopped|space|failed

import (
	"crypto/rand"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf16"
)

const (
	localKindGod360 = "god360"
	localKindGodOG  = "godog"
	localKindXBLA   = "xbla"
	localKindFolder = "folder"

	localStatePreparing = "preparing"
	localStateReady     = "ready"
	localStateFailed    = "failed"
	localStateMissing   = "missing"
	localStateStopped   = "stopped" // on the Xbox: not sent again until asked
)

// What the page says went wrong with one that's stopped, by the console's word
// for it: nothing, if someone stopped it there.
var localStopped = map[string]string{
	"stopped": "",
	"space":   "There isn't enough room on the Xbox. Make some, then send it again.",
	"failed":  "The Xbox couldn't copy it.",
}

type localFile struct {
	Path   string `json:"path"`
	Size   int64  `json:"size"`
	Header bool   `json:"header,omitempty"`
}

type localJob struct {
	ID          string      `json:"id"`
	Kind        string      `json:"kind"`
	Name        string      `json:"name"`
	TitleID     string      `json:"titleId,omitempty"`
	MediaID     string      `json:"mediaId,omitempty"`
	ContentType string      `json:"contentType,omitempty"`
	Platform    string      `json:"platform,omitempty"`
	Size        int64       `json:"size"`
	State       string      `json:"state"`
	Error       string      `json:"error,omitempty"`
	Files       []localFile `json:"files,omitempty"`
	Source      string      `json:"source,omitempty"`
	StageDir    string      `json:"stageDir,omitempty"`
	OwnedSource bool        `json:"ownedSource,omitempty"`
	Created     int64       `json:"created"`
}

// Summary sent by GET /pc/local/queue. File lists are fetched per-job in pages
// from GET /pc/local/files so a folder with thousands of files can never push
// the queue reply past the console's buffer limit or block other jobs.
type localXboxJob struct {
	ID          string `json:"id"`
	Kind        string `json:"kind"`
	Name        string `json:"name"`
	TitleID     string `json:"titleId,omitempty"`
	MediaID     string `json:"mediaId,omitempty"`
	ContentType string `json:"contentType,omitempty"`
	Platform    string `json:"platform,omitempty"`
	Size        int64  `json:"size"`
	FileCount   int    `json:"fileCount"`
}

type localFilesPage struct {
	Total  int         `json:"total"`
	Offset int         `json:"offset"`
	Files  []localFile `json:"files"`
}

type pendingFolder struct {
	stageDir string
	srcDir   string
	name     string
}

type localQueue struct {
	dir       string
	queuePath string

	mu      sync.Mutex
	jobs    []*localJob
	folders map[string]pendingFolder // in-progress folder upload id -> staging info
	wake    chan struct{}
}

func newLocalQueue(dir string) *localQueue {
	q := &localQueue{
		dir:       dir,
		queuePath: filepath.Join(dir, "local-queue.json"),
		folders:   map[string]pendingFolder{},
		wake:      make(chan struct{}, 1),
	}
	jobsRoot := filepath.Join(dir, "local-jobs")
	if err := os.MkdirAll(jobsRoot, 0o755); err != nil {
		log.Printf("couldn't make the local jobs folder: %v", err)
	}
	keptDirs := map[string]bool{}
	if b, err := os.ReadFile(q.queuePath); err == nil {
		var jobs []*localJob
		if err := json.Unmarshal(b, &jobs); err != nil {
			// Kept, with the files it's about: without the list, every one of
			// them would look left over below.
			log.Printf("couldn't read %s: %v", q.queuePath, err)
			os.Rename(q.queuePath, q.queuePath+".bad")
			return q
		}
		for _, j := range jobs {
			if j == nil || j.ID == "" {
				continue
			}
			if j.StageDir == "" {
				j.StageDir = filepath.Join(jobsRoot, j.ID)
			}
			if j.State == localStatePreparing {
				j.State = localStateFailed
				j.Error = "The helper restarted while this was being prepared. Add it again."
			}
			keptDirs[filepath.Clean(j.StageDir)] = true
			if j.OwnedSource && j.Source != "" {
				keptDirs[filepath.Clean(j.Source)] = true
			}
			q.jobs = append(q.jobs, j)
		}
	}
	// Remove orphaned upload/stage directories left behind by an interrupted
	// upload or an earlier helper run.
	if entries, err := os.ReadDir(jobsRoot); err == nil {
		for _, e := range entries {
			full := filepath.Clean(filepath.Join(jobsRoot, e.Name()))
			if !keptDirs[full] {
				os.RemoveAll(full)
			}
		}
	}
	return q
}

func (q *localQueue) wakeUp() {
	select {
	case q.wake <- struct{}{}:
	default:
	}
}

func (q *localQueue) run() {
	for range q.wake {
		q.preparePending()
	}
}

func (q *localQueue) saveLocked() {
	b, _ := json.MarshalIndent(q.jobs, "", "  ")
	// Written beside it and swapped in, so the PC going off halfway leaves
	// the old list, not half of the new one.
	tmp := q.queuePath + ".new"
	err := os.WriteFile(tmp, b, 0o644)
	if err == nil {
		err = os.Rename(tmp, q.queuePath)
	}
	if err != nil {
		log.Printf("couldn't save %s: %v", q.queuePath, err)
	}
}

func newLocalID() string {
	var b [8]byte
	rand.Read(b[:])
	return hex.EncodeToString(b[:])
}

func (q *localQueue) snapshot() []localJob {
	q.mu.Lock()
	defer q.mu.Unlock()
	out := make([]localJob, 0, len(q.jobs))
	for _, j := range q.jobs {
		cp := *j
		if j.State == localStateReady || j.State == localStateStopped {
			if _, err := os.Stat(j.StageDir); err != nil {
				cp.State = localStateMissing
			}
		}
		out = append(out, cp)
	}
	return out
}

func (q *localQueue) forXbox() []localXboxJob {
	q.mu.Lock()
	defer q.mu.Unlock()
	out := make([]localXboxJob, 0)
	for _, j := range q.jobs {
		if j.State != localStateReady || len(j.Files) == 0 || j.Size <= 0 {
			continue
		}
		if _, err := os.Stat(j.StageDir); err != nil {
			continue
		}
		out = append(out, localXboxJob{
			ID: j.ID, Kind: j.Kind, Name: j.Name, TitleID: j.TitleID, MediaID: j.MediaID,
			ContentType: j.ContentType, Platform: j.Platform, Size: j.Size, FileCount: len(j.Files),
		})
		if len(out) == 16 {
			break
		}
	}
	return out
}

func (q *localQueue) jobFilesPage(id string, offset, limit int) (localFilesPage, error) {
	if offset < 0 {
		offset = 0
	}
	if limit <= 0 {
		limit = 200
	}
	if limit > 500 {
		limit = 500
	}
	q.mu.Lock()
	defer q.mu.Unlock()
	for _, j := range q.jobs {
		if j.ID != id {
			continue
		}
		if j.State != localStateReady {
			return localFilesPage{}, os.ErrNotExist
		}
		if _, err := os.Stat(j.StageDir); err != nil {
			return localFilesPage{}, os.ErrNotExist
		}
		total := len(j.Files)
		if offset >= total {
			return localFilesPage{Total: total, Offset: offset, Files: []localFile{}}, nil
		}
		end := offset + limit
		if end > total {
			end = total
		}
		page := make([]localFile, end-offset)
		copy(page, j.Files[offset:end])
		return localFilesPage{Total: total, Offset: offset, Files: page}, nil
	}
	return localFilesPage{}, os.ErrNotExist
}

// The Xbox has stopped copying it. It stays here, and isn't offered again
// until the page asks for it: otherwise a game stopped on purpose would start
// by itself the next time Omni360 does.
func (q *localQueue) stopJob(id, why string) bool {
	text, ok := localStopped[why]
	if !ok {
		text = localStopped["failed"]
	}
	q.mu.Lock()
	defer q.mu.Unlock()
	for _, j := range q.jobs {
		if j.ID == id && j.State == localStateReady {
			j.State, j.Error = localStateStopped, text
			q.saveLocked()
			log.Printf("%s stopped on the Xbox (%s)", j.Name, why)
			return true
		}
	}
	return false
}

func (q *localQueue) sendAgain(id string) error {
	q.mu.Lock()
	defer q.mu.Unlock()
	for _, j := range q.jobs {
		if j.ID == id && j.State == localStateStopped {
			j.State, j.Error = localStateReady, ""
			q.saveLocked()
			return nil
		}
	}
	return errors.New("That game isn't waiting to be sent again.")
}

func (q *localQueue) filePath(id, rel string) (string, error) {
	stage := ""
	q.mu.Lock()
	for _, j := range q.jobs {
		if j.ID == id && j.State == localStateReady {
			stage = j.StageDir
		}
	}
	q.mu.Unlock()
	if stage == "" {
		return "", os.ErrNotExist
	}
	clean, err := safeRelPath(rel)
	if err != nil {
		return "", err
	}
	full := filepath.Join(stage, filepath.FromSlash(clean))
	if !strings.HasPrefix(full, stage+string(os.PathSeparator)) {
		return "", errors.New("bad path")
	}
	return full, nil
}

func safeRelPath(rel string) (string, error) {
	rel = strings.ReplaceAll(rel, "\\", "/")
	rel = strings.TrimPrefix(rel, "/")
	// A colon is a drive, or a second stream of a file, on Windows.
	if rel == "" || strings.ContainsAny(rel, ":\x00") {
		return "", errors.New("bad path")
	}
	for _, part := range strings.Split(rel, "/") {
		if part == "" || part == "." || part == ".." {
			return "", errors.New("bad path")
		}
	}
	return rel, nil
}

func cleanupJobFiles(stage, source string, ownedSource bool) {
	if stage != "" {
		os.RemoveAll(stage)
	}
	if ownedSource && source != "" && filepath.Clean(source) != filepath.Clean(stage) {
		os.RemoveAll(source)
	}
}

func (q *localQueue) completeJob(id string) bool {
	q.mu.Lock()
	var stage, source string
	var owned bool
	found := false
	for i, j := range q.jobs {
		if j.ID == id {
			stage = j.StageDir
			source = j.Source
			owned = j.OwnedSource
			q.jobs = append(q.jobs[:i], q.jobs[i+1:]...)
			q.saveLocked()
			found = true
			break
		}
	}
	q.mu.Unlock()
	if !found {
		return false
	}
	cleanupJobFiles(stage, source, owned)
	log.Printf("local job %s installed on the Xbox - removed it from this PC", id)
	return true
}

func (q *localQueue) removeJob(id string) error {
	q.mu.Lock()
	var stage, source string
	var owned bool
	found := false
	for i, j := range q.jobs {
		if j.ID == id {
			if j.State == localStatePreparing {
				q.mu.Unlock()
				return errors.New("That game is still being prepared.")
			}
			stage = j.StageDir
			source = j.Source
			owned = j.OwnedSource
			q.jobs = append(q.jobs[:i], q.jobs[i+1:]...)
			q.saveLocked()
			found = true
			break
		}
	}
	q.mu.Unlock()
	if !found {
		return errors.New("That game isn't in the queue any more.")
	}
	cleanupJobFiles(stage, source, owned)
	return nil
}

func (q *localQueue) enqueuePath(path string) (*localJob, error) {
	path = strings.TrimSpace(path)
	if path == "" {
		return nil, errors.New("Choose a file or folder.")
	}
	abs, err := filepath.Abs(path)
	if err != nil {
		return nil, err
	}
	info, err := os.Stat(abs)
	if err != nil {
		return nil, errors.New("That path isn't on this PC.")
	}
	id := newLocalID()
	stage := filepath.Join(q.dir, "local-jobs", id)
	return q.enqueueDetectedWithID(id, stage, abs, info.IsDir(), filepath.Base(abs), false)
}

func (q *localQueue) enqueueUpload(name string, r io.Reader) (*localJob, error) {
	name = filepath.Base(strings.ReplaceAll(name, "\\", "/"))
	if name == "" || name == "." || name == ".." {
		return nil, errors.New("That file has no name.")
	}
	id := newLocalID()
	stage := filepath.Join(q.dir, "local-jobs", id)
	if err := os.MkdirAll(stage, 0o755); err != nil {
		return nil, err
	}
	dst := filepath.Join(stage, "upload-"+name)
	f, err := os.Create(dst)
	if err != nil {
		os.RemoveAll(stage)
		return nil, err
	}
	_, copyErr := io.Copy(f, r)
	closeErr := f.Close()
	if copyErr != nil {
		os.RemoveAll(stage)
		return nil, copyErr
	}
	if closeErr != nil {
		os.RemoveAll(stage)
		return nil, closeErr
	}
	job, err := q.enqueueDetectedWithID(id, stage, dst, false, name, true)
	if err != nil {
		os.RemoveAll(stage)
		return nil, err
	}
	return job, nil
}

func (q *localQueue) beginFolderUpload(name string) (string, error) {
	id := newLocalID()
	stage := filepath.Join(q.dir, "local-jobs", id)
	src := filepath.Join(stage, "upload")
	if err := os.MkdirAll(src, 0o755); err != nil {
		return "", err
	}
	q.mu.Lock()
	q.folders[id] = pendingFolder{
		stageDir: stage,
		srcDir:   src,
		name:     sanitizeFolderName(name),
	}
	q.mu.Unlock()
	return id, nil
}

func (q *localQueue) addFolderFile(id, rel string, r io.Reader) error {
	q.mu.Lock()
	pf, ok := q.folders[id]
	q.mu.Unlock()
	if !ok || pf.srcDir == "" {
		return errors.New("That folder upload isn't open.")
	}
	clean, err := safeRelPath(rel)
	if err != nil {
		return errors.New("A file in that folder has a bad path.")
	}
	dst := filepath.Join(pf.srcDir, filepath.FromSlash(clean))
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	f, err := os.Create(dst)
	if err != nil {
		return err
	}
	_, copyErr := io.Copy(f, r)
	closeErr := f.Close()
	if copyErr != nil {
		return copyErr
	}
	return closeErr
}

func (q *localQueue) commitFolderUpload(id, fallbackName string) (*localJob, error) {
	q.mu.Lock()
	pf, ok := q.folders[id]
	delete(q.folders, id)
	q.mu.Unlock()
	if !ok || pf.srcDir == "" {
		return nil, errors.New("That folder upload isn't open.")
	}
	name := pf.name
	if name == "" {
		name = sanitizeFolderName(fallbackName)
	}
	job, err := q.enqueueDetectedWithID(id, pf.stageDir, pf.srcDir, true, name, true)
	if err != nil {
		os.RemoveAll(pf.stageDir)
		return nil, err
	}
	return job, nil
}

func (q *localQueue) enqueueFolderUpload(name string, files []folderUpload) (*localJob, error) {
	if len(files) == 0 {
		return nil, errors.New("That folder is empty.")
	}
	id := newLocalID()
	stage := filepath.Join(q.dir, "local-jobs", id)
	src := filepath.Join(stage, "upload")
	if err := os.MkdirAll(src, 0o755); err != nil {
		return nil, err
	}
	for _, f := range files {
		rel, err := safeRelPath(f.Rel)
		if err != nil {
			os.RemoveAll(stage)
			return nil, errors.New("A file in that folder has a bad path.")
		}
		dst := filepath.Join(src, filepath.FromSlash(rel))
		if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
			os.RemoveAll(stage)
			return nil, err
		}
		if err := os.WriteFile(dst, f.Data, 0o644); err != nil {
			os.RemoveAll(stage)
			return nil, err
		}
	}
	job, err := q.enqueueDetectedWithID(id, stage, src, true, sanitizeFolderName(name), true)
	if err != nil {
		os.RemoveAll(stage)
		return nil, err
	}
	return job, nil
}

type folderUpload struct {
	Rel  string
	Data []byte
}

func (q *localQueue) enqueueDetectedWithID(id, stageDir, path string, isDir bool, display string, ownedSource bool) (*localJob, error) {
	kind, name, err := detectLocal(path, isDir, display)
	if err != nil {
		return nil, err
	}
	job := &localJob{
		ID:          id,
		Kind:        kind,
		Name:        name,
		State:       localStatePreparing,
		Source:      path,
		StageDir:    stageDir,
		OwnedSource: ownedSource,
		Created:     time.Now().Unix(),
	}
	q.mu.Lock()
	q.jobs = append(q.jobs, job)
	q.saveLocked()
	q.mu.Unlock()
	q.wakeUp()
	log.Printf("queued local %s %s", kind, name)
	return job, nil
}

func detectLocal(path string, isDir bool, display string) (kind, name string, err error) {
	if isDir {
		if god, n, e := detectGodFolder(path); e == nil {
			return god, n, nil
		}
		if hasDefaultExe(path) {
			return localKindFolder, folderDisplayName(path, display), nil
		}
		return "", "", errors.New("That folder isn't a GOD package or an extracted game (default.xex / default.xbe).")
	}
	ext := strings.ToLower(filepath.Ext(path))
	if ext == ".iso" || ext == ".xiso" {
		info, ierr := godInspectFile(path)
		if ierr != nil {
			return "", "", ierr
		}
		n := info.Title.Name
		if n == "" {
			n = discName(strings.TrimSuffix(display, filepath.Ext(display)))
		}
		if info.Title.ContentType == godContentOG {
			return localKindGodOG, n, nil
		}
		return localKindGod360, n, nil
	}
	if stfs, n, e := inspectStfsFile(path); e == nil {
		if stfs == godContent360 || stfs == godContentOG {
			if _, err := os.Stat(path + ".data"); err == nil {
				if stfs == godContentOG {
					return localKindGodOG, n, nil
				}
				return localKindGod360, n, nil
			}
			return "", "", errors.New("That looks like a GOD header, but its .data folder isn't beside it.")
		}
		switch stfs {
		case stfsSavedGame, stfsProfile:
			return "", "", errors.New("That's a saved game or a profile, which belongs to one person on the Xbox. Only games, add-ons and updates can be sent.")
		case stfsInstalledDisc:
			return "", "", errors.New("That's a disc installed on a hard drive, which still needs its disc. Send the disc's .iso instead.")
		}
		return localKindXBLA, n, nil
	}
	return "", "", errors.New("Drop an .iso/.xiso, a GOD package, an extracted game folder, or an XBLA/indie package.")
}

var nameTag = regexp.MustCompile(`\s*(\([^()]*\)|\[[^\[\]]*\])`)

// The game's name in a disc image's file name: "Halo 3 (USA) (En,Fr).iso" is
// Halo 3. Which disc it is stays, as that tells two of them apart.
func discName(file string) string {
	s := strings.TrimSpace(nameTag.ReplaceAllStringFunc(file, func(tag string) string {
		if strings.Contains(strings.ToLower(tag), "disc") {
			return tag
		}
		return ""
	}))
	if s == "" {
		return file
	}
	return s
}

func sanitizeFolderName(raw string) string {
	s := strings.TrimSpace(strings.ReplaceAll(raw, "\\", "/"))
	s = strings.Trim(s, "/")
	if s == "" {
		return ""
	}
	if i := strings.IndexByte(s, '/'); i >= 0 {
		s = s[:i]
	}
	s = strings.TrimSpace(s)
	if s == "" || s == "." || s == ".." || strings.EqualFold(s, "upload") {
		return ""
	}
	return fatxSafeName(s)
}

func folderDisplayName(path, display string) string {
	if s := sanitizeFolderName(display); s != "" {
		return s
	}
	base := filepath.Base(path)
	if !strings.HasPrefix(base, "folder-") {
		if s := sanitizeFolderName(base); s != "" {
			return s
		}
	}
	return "Game"
}

func hasDefaultExe(dir string) bool {
	for _, name := range []string{"default.xex", "default.xbe", "Default.xex", "Default.xbe"} {
		if st, err := os.Stat(filepath.Join(dir, name)); err == nil && !st.IsDir() {
			return true
		}
	}
	entries, err := os.ReadDir(dir)
	if err != nil {
		return false
	}
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		n := strings.ToLower(e.Name())
		if n == "default.xex" || n == "default.xbe" {
			return true
		}
	}
	return false
}

// Package types that aren't a game to send.
const (
	stfsSavedGame     = 0x00000001
	stfsInstalledDisc = 0x00004000
	stfsProfile       = 0x00010000
)

func inspectStfsFile(path string) (contentType uint32, name string, err error) {
	f, err := os.Open(path)
	if err != nil {
		return 0, "", err
	}
	defer f.Close()
	head := make([]byte, 0x491)
	n, err := io.ReadFull(f, head)
	if err != nil && n < 0x491 {
		return 0, "", errors.New("not a package")
	}
	sig := string(head[:4])
	if sig != "CON " && sig != "LIVE" && sig != "PIRS" {
		return 0, "", errors.New("not a package")
	}
	contentType = be32(head[0x344:])
	name = decodeStfsName(head[0x411 : 0x411+0x80])
	if name == "" {
		name = strings.TrimSuffix(filepath.Base(path), filepath.Ext(path))
	}
	return contentType, name, nil
}

func decodeStfsName(field []byte) string {
	// Display names are UTF-16BE.
	u := make([]uint16, 0, len(field)/2)
	for i := 0; i+1 < len(field); i += 2 {
		c := uint16(field[i])<<8 | uint16(field[i+1])
		if c == 0 {
			break
		}
		u = append(u, c)
	}
	return strings.TrimSpace(string(utf16.Decode(u)))
}

func detectGodFolder(path string) (kind, name string, err error) {
	// A folder that is the package itself: header file + .data beside it.
	if k, n, e := godFromHeaderDir(path); e == nil {
		return k, n, nil
	}
	// TitleID\00007000\MediaID layout, or a folder of those.
	var foundKind, foundName string
	_ = filepath.Walk(path, func(p string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() {
			return nil
		}
		if strings.HasSuffix(strings.ToLower(p), ".data") {
			return nil
		}
		ct, n, e := inspectStfsFile(p)
		if e != nil {
			return nil
		}
		if ct != godContent360 && ct != godContentOG {
			return nil
		}
		if _, e := os.Stat(p + ".data"); e != nil {
			return nil
		}
		if ct == godContentOG {
			foundKind = localKindGodOG
		} else {
			foundKind = localKindGod360
		}
		foundName = n
		return filepath.SkipAll
	})
	if foundKind == "" {
		return "", "", errors.New("not a GOD folder")
	}
	return foundKind, foundName, nil
}

func godFromHeaderDir(path string) (kind, name string, err error) {
	entries, err := os.ReadDir(path)
	if err != nil {
		return "", "", err
	}
	for _, e := range entries {
		if e.IsDir() {
			continue
		}
		p := filepath.Join(path, e.Name())
		ct, n, e2 := inspectStfsFile(p)
		if e2 != nil {
			continue
		}
		if ct != godContent360 && ct != godContentOG {
			continue
		}
		if _, e2 := os.Stat(p + ".data"); e2 != nil {
			continue
		}
		if ct == godContentOG {
			return localKindGodOG, n, nil
		}
		return localKindGod360, n, nil
	}
	return "", "", errors.New("not a GOD folder")
}

func (q *localQueue) preparePending() {
	for {
		q.mu.Lock()
		var job *localJob
		for _, j := range q.jobs {
			if j.State == localStatePreparing {
				job = j
				break
			}
		}
		q.mu.Unlock()
		if job == nil {
			return
		}
		q.prepareJob(job)
	}
}

func (q *localQueue) prepareJob(job *localJob) {
	if err := os.MkdirAll(job.StageDir, 0o755); err != nil {
		q.failJob(job, err)
		return
	}
	// Worked out on a copy, as the page and the Xbox read the real one
	// meanwhile.
	var err error
	q.mu.Lock()
	work := *job
	q.mu.Unlock()
	switch work.Kind {
	case localKindGod360, localKindGodOG:
		err = q.prepareGod(&work)
	case localKindXBLA:
		err = q.prepareXbla(&work)
	case localKindFolder:
		err = q.prepareFolder(&work)
	default:
		err = errors.New("unknown job kind")
	}
	q.mu.Lock()
	job.Kind, job.Name, job.Platform = work.Kind, work.Name, work.Platform
	job.TitleID, job.MediaID, job.ContentType = work.TitleID, work.MediaID, work.ContentType
	q.mu.Unlock()
	if err != nil {
		q.failJob(job, err)
		return
	}
	// Once prepared, drop the temporary uploaded copy so it doesn't sit on the
	// PC alongside the staged output.
	if job.OwnedSource && job.Source != "" && filepath.Clean(job.Source) != filepath.Clean(job.StageDir) {
		os.RemoveAll(job.Source)
	}
	files, size, err := listStageFiles(job.StageDir, job.Kind == localKindFolder)
	if err != nil {
		q.failJob(job, err)
		return
	}
	q.mu.Lock()
	if job.OwnedSource {
		job.Source = ""
	}
	job.Files = files
	job.Size = size
	job.State = localStateReady
	job.Error = ""
	q.saveLocked()
	q.mu.Unlock()
	log.Printf("%s is ready for the Xbox (%d files, %d bytes)", job.Name, len(files), size)
}

func (q *localQueue) failJob(job *localJob, err error) {
	q.mu.Lock()
	job.State = localStateFailed
	job.Error = err.Error()
	q.saveLocked()
	q.mu.Unlock()
	log.Printf("couldn't prepare %s: %v", job.Name, err)
}

func (q *localQueue) prepareGod(job *localJob) error {
	src := job.Source
	st, err := os.Stat(src)
	if err != nil {
		return err
	}
	if !st.IsDir() {
		ext := strings.ToLower(filepath.Ext(src))
		if ext == ".iso" || ext == ".xiso" {
			header, info, err := godConvertFile(src, job.StageDir, job.Name, nil)
			if err != nil {
				return err
			}
			job.TitleID = hex8(info.Title.TitleID)
			job.MediaID = hex8(info.Title.MediaID)
			job.ContentType = hex8(info.Title.ContentType)
			if info.Title.ContentType == godContentOG {
				job.Kind = localKindGodOG
				job.Platform = "xbox"
			} else {
				job.Kind = localKindGod360
				job.Platform = "x360"
			}
			if info.Title.Name != "" {
				job.Name = info.Title.Name
			}
			_ = header
			return nil
		}
		// A GOD header file: copy it and its .data folder.
		return copyGodPackage(src, job)
	}
	header, err := findGodHeader(src)
	if err != nil {
		return err
	}
	return copyGodPackage(header, job)
}

func findGodHeader(root string) (string, error) {
	var found string
	err := filepath.Walk(root, func(p string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() {
			return nil
		}
		ct, _, e := inspectStfsFile(p)
		if e != nil {
			return nil
		}
		if ct != godContent360 && ct != godContentOG {
			return nil
		}
		if _, e := os.Stat(p + ".data"); e != nil {
			return nil
		}
		found = p
		return filepath.SkipAll
	})
	if found == "" {
		if err != nil {
			return "", err
		}
		return "", errors.New("couldn't find the GOD header and .data folder")
	}
	return found, nil
}

func copyGodPackage(header string, job *localJob) error {
	ct, name, err := inspectStfsFile(header)
	if err != nil {
		return err
	}
	head, err := readHead(header, 0x364)
	if err != nil {
		return err
	}
	titleID := be32(head[0x360:])
	mediaID := be32(head[0x354:])
	if ct == godContentOG {
		mediaID = titleID
		job.Kind = localKindGodOG
		job.Platform = "xbox"
	} else {
		job.Kind = localKindGod360
		job.Platform = "x360"
	}
	job.TitleID = hex8(titleID)
	job.MediaID = hex8(mediaID)
	job.ContentType = hex8(ct)
	if name != "" {
		job.Name = name
	}
	typeDir := filepath.Join(job.StageDir, hex8(titleID), hex8(ct))
	if err := os.MkdirAll(typeDir, 0o755); err != nil {
		return err
	}
	dstHeader := filepath.Join(typeDir, hex8(mediaID))
	if err := copyFile(header, dstHeader); err != nil {
		return err
	}
	return copyDir(header+".data", dstHeader+".data")
}

func (q *localQueue) prepareXbla(job *localJob) error {
	ct, name, err := inspectStfsFile(job.Source)
	if err != nil {
		return err
	}
	head, err := readHead(job.Source, 0x364) // not all of it: it can be 2 GB
	if err != nil {
		return err
	}
	titleID := be32(head[0x360:])
	job.TitleID = hex8(titleID)
	job.ContentType = hex8(ct)
	job.Platform = "xbla"
	if titleID == 0x584E07D2 { // every indie game's; 00000002 alone is an add-on
		job.Platform = "xblig"
	}
	if name != "" {
		job.Name = name
	}
	base := filepath.Base(job.Source)
	if strings.HasPrefix(base, "upload-") {
		base = strings.TrimPrefix(base, "upload-")
	}
	dst := filepath.Join(job.StageDir, base)
	return copyFile(job.Source, dst)
}

func (q *localQueue) prepareFolder(job *localJob) error {
	job.Platform = "x360"
	if hasDefaultXbe(job.Source) && !hasDefaultXex(job.Source) {
		job.Platform = "xbox"
	}
	dst := filepath.Join(job.StageDir, "game")
	if job.OwnedSource {
		// Move the uploaded folder into place instead of duplicating it.
		if err := os.Rename(job.Source, dst); err == nil {
			return nil
		}
	}
	return copyDir(job.Source, dst)
}

func hasDefaultXex(dir string) bool {
	return fileExistsFold(dir, "default.xex")
}
func hasDefaultXbe(dir string) bool {
	return fileExistsFold(dir, "default.xbe")
}
func fileExistsFold(dir, want string) bool {
	entries, err := os.ReadDir(dir)
	if err != nil {
		return false
	}
	for _, e := range entries {
		if !e.IsDir() && strings.EqualFold(e.Name(), want) {
			return true
		}
	}
	return false
}

func readHead(path string, n int) ([]byte, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	head := make([]byte, n)
	if _, err := io.ReadFull(f, head); err != nil {
		return nil, errors.New("That package is cut short.")
	}
	return head, nil
}

// What the Xbox copies, in this order. The file that makes it a game - a GOD
// package's header, or a folder's default.xex or default.xbe - is last, so one
// half copied isn't in the library.
func listStageFiles(root string, folder bool) ([]localFile, int64, error) {
	var files []localFile
	var header *localFile
	var total int64
	err := filepath.Walk(root, func(p string, info os.FileInfo, err error) error {
		if err != nil || info.IsDir() {
			return err
		}
		rel, err := filepath.Rel(root, p)
		if err != nil {
			return err
		}
		rel = filepath.ToSlash(rel)
		item := localFile{Path: rel, Size: info.Size()}
		if folder && (strings.EqualFold(rel, "game/default.xex") || strings.EqualFold(rel, "game/default.xbe")) {
			if header != nil {
				files = append(files, *header) // one with both has one of them last
			}
			cp := item
			header = &cp
			total += info.Size()
			return nil
		}
		// GOD headers have no extension and sit beside a .data folder.
		if _, e := os.Stat(p + ".data"); e == nil && !folder {
			item.Header = true
			cp := item
			header = &cp
			total += info.Size()
			return nil
		}
		files = append(files, item)
		total += info.Size()
		return nil
	})
	if err != nil {
		return nil, 0, err
	}
	if header != nil {
		files = append(files, *header) // header last
	}
	if len(files) == 0 {
		return nil, 0, errors.New("nothing to send")
	}
	return files, total, nil
}

func copyFile(src, dst string) error {
	in, err := os.Open(src)
	if err != nil {
		return err
	}
	defer in.Close()
	if err := os.MkdirAll(filepath.Dir(dst), 0o755); err != nil {
		return err
	}
	out, err := os.Create(dst)
	if err != nil {
		return err
	}
	_, copyErr := io.Copy(out, in)
	closeErr := out.Close()
	if copyErr != nil {
		return copyErr
	}
	return closeErr
}

func copyDir(src, dst string) error {
	return filepath.Walk(src, func(p string, info os.FileInfo, err error) error {
		if err != nil {
			return err
		}
		rel, err := filepath.Rel(src, p)
		if err != nil {
			return err
		}
		target := filepath.Join(dst, rel)
		if info.IsDir() {
			return os.MkdirAll(target, 0o755)
		}
		return copyFile(p, target)
	})
}

func serveLocalFile(w http.ResponseWriter, r *http.Request, path string) {
	f, err := os.Open(path)
	if err != nil {
		http.NotFound(w, r)
		return
	}
	defer f.Close()
	st, err := f.Stat()
	if err != nil || st.IsDir() {
		http.NotFound(w, r)
		return
	}
	size := st.Size()
	from, to := int64(0), size
	status := http.StatusOK
	if h := r.Header.Get("Range"); h != "" {
		var a, b int64
		n, _ := fmt.Sscanf(h, "bytes=%d-%d", &a, &b)
		switch {
		case n == 2:
			from, to = a, b+1
		case n == 1:
			from = a
		default:
			http.Error(w, "bad range", http.StatusRequestedRangeNotSatisfiable)
			return
		}
		if to > size {
			to = size
		}
		if from >= to || from < 0 {
			w.Header().Set("Content-Range", fmt.Sprintf("bytes */%d", size))
			w.WriteHeader(http.StatusRequestedRangeNotSatisfiable)
			return
		}
		status = http.StatusPartialContent
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to-1, size))
	}
	w.Header().Set("Content-Length", fmt.Sprint(to-from))
	w.Header().Set("Accept-Ranges", "bytes")
	w.Header().Set("Content-Type", "application/octet-stream")
	w.WriteHeader(status)
	if _, err := f.Seek(from, io.SeekStart); err != nil {
		return
	}
	io.CopyN(w, f, to-from)
}

func fatxSafeName(name string) string {
	var b strings.Builder
	for _, r := range name {
		if r < 0x20 || r >= 0x7f || strings.ContainsRune(`"*+,/:;<=>?|\`, r) {
			b.WriteByte('_')
			continue
		}
		if unicode.IsSpace(r) && r != ' ' {
			b.WriteByte('_')
			continue
		}
		b.WriteRune(r)
	}
	s := strings.TrimLeft(b.String(), " ")
	s = strings.TrimRight(s, " .")
	if len(s) > 42 {
		s = strings.TrimRight(s[:42], " .")
	}
	return s
}
