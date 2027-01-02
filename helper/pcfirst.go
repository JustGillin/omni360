package main

import (
	"crypto/subtle"
	_ "embed"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

// Downloading games on the PC with the console off (issue #157).
//
// The console sets the pace while it is on: it queues a game, the helper
// fetches it ahead, and the console reads the copy over the LAN. This adds the
// other order: the user queues a Store game from a page the helper serves on
// 127.0.0.1 only, the PC fetches it into the same cache with the helper's own
// archive.org keys, and when the console is switched on and installs that game
// from the Store, its /fetch and /file requests find the whole file already
// here. The console stays in charge of checking and installing; only where the
// bytes come from changes.

//go:embed catalog.json
var catalogJSON []byte

//go:embed page.html
var pageHTML []byte

type catalogGame struct {
	Name     string      `json:"n"`
	Platform string      `json:"p"` // x360, xbox, xbla, xblig
	Files    [][3]string `json:"f"` // item, file, disc label
	Size     int64       `json:"s"`
}

type catalog struct {
	Games []catalogGame `json:"games"`
}

func loadCatalog(data []byte) *catalog {
	var c catalog
	if err := json.Unmarshal(data, &c); err != nil {
		log.Fatalf("couldn't read the helper's game catalog: %v", err)
	}
	return &c
}

var embeddedCatalog = loadCatalog(catalogJSON)

// archiveKeys are the user's archive.org IAS3 keys. Store items are private,
// so the PC needs them just as the console does. They are kept in
// archiveorg.json (owner-only permissions) in the data folder, never logged
// and never sent back to the page.
type archiveKeys struct {
	Access string `json:"access"`
	Secret string `json:"secret"`
}

func (k archiveKeys) ready() bool { return k.Access != "" && k.Secret != "" }

// header is the Authorization header value archive.org accepts for downloads
// (the console builds "Authorization: LOW <access>:<secret>" the same way).
func (k archiveKeys) header() string { return "LOW " + k.Access + ":" + k.Secret }

func validKeyPart(s string) bool {
	if s == "" || len(s) > 128 {
		return false
	}
	for _, r := range s {
		if r <= 0x20 || r >= 0x7f || r == ':' {
			return false
		}
	}
	return true
}

// checkAuthURL is a variable so tests can point it at their own server.
var checkAuthURL = "https://s3.us.archive.org/?check_auth=1"
var checkAuthClient = &http.Client{Timeout: 15 * time.Second}

// checkKeys asks archive.org's S3 service whether the keys are valid, as the
// console's CheckArchiveOrgKeys does. checked is false when archive.org gave
// no verdict (offline, timeout, unexpected reply).
func checkKeys(k archiveKeys) (accepted, checked bool, reason string) {
	req, err := http.NewRequest("GET", checkAuthURL, nil)
	if err != nil {
		return false, false, ""
	}
	req.Header.Set("Authorization", k.header())
	req.Header.Set("User-Agent", "Omni360Helper/1")
	resp, err := checkAuthClient.Do(req)
	if err != nil {
		return false, false, ""
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))
		return false, false, ""
	}
	var reply struct {
		Authorized *bool  `json:"authorized"`
		Error      string `json:"error"`
	}
	if err := json.NewDecoder(io.LimitReader(resp.Body, 4096)).Decode(&reply); err != nil || reply.Authorized == nil {
		return false, false, ""
	}
	return *reply.Authorized, true, reply.Error
}

type pcJob struct {
	Name string `json:"name"`
	Item string `json:"item"`
	File string `json:"file"`
	Size int64  `json:"size,omitempty"`
	Done bool   `json:"done,omitempty"`

	err       error
	attempted bool
}

type pcJobState struct {
	Name  string `json:"name"`
	Item  string `json:"item"`
	File  string `json:"file"`
	Size  int64  `json:"size"`
	Have  int64  `json:"have"`
	State string `json:"state"` // waiting, downloading, xbox, ready, missing, failed
	Error string `json:"error,omitempty"`
}

type pcState struct {
	KeysSaved bool         `json:"keysSaved"`
	Jobs      []pcJobState `json:"jobs"`
}

// pcXboxGame is one PC queue entry as the paired console sees it. Only what
// the installer needs: the name for the Queue page and the file it installs.
type pcXboxGame struct {
	Name string `json:"name"`
	Item string `json:"item"`
	File string `json:"file"`
	Size int64  `json:"size"`
}

type pcQueue struct {
	store     *store
	keysPath  string
	queuePath string

	keysSaveMu sync.Mutex
	mu         sync.Mutex
	keys       archiveKeys
	jobs       []*pcJob

	wake chan struct{}
}

func newPcQueue(s *store, dir string) *pcQueue {
	q := &pcQueue{
		store:     s,
		keysPath:  filepath.Join(dir, "archiveorg.json"),
		queuePath: filepath.Join(dir, "pc-queue.json"),
		wake:      make(chan struct{}, 1),
	}
	if b, err := os.ReadFile(q.keysPath); err == nil {
		if err := json.Unmarshal(b, &q.keys); err != nil {
			log.Printf("couldn't read %s: %v", q.keysPath, err)
		}
	}
	if b, err := os.ReadFile(q.queuePath); err == nil {
		var jobs []*pcJob
		if err := json.Unmarshal(b, &jobs); err != nil {
			log.Printf("couldn't read %s: %v", q.queuePath, err)
		}
		for _, j := range jobs {
			if j != nil && j.Item != "" && j.File != "" {
				j.err = nil
				j.attempted = false
				q.jobs = append(q.jobs, j)
			}
		}
	}
	return q
}

func (q *pcQueue) wakeUp() {
	select {
	case q.wake <- struct{}{}:
	default:
	}
}

// run resumes the saved queue and watches for downloads finishing. It is the
// only goroutine that starts jobs, so they are asked for in queue order.
func (q *pcQueue) run() {
	if len(q.snapshot().Jobs) > 0 {
		q.wakeUp()
	}
	ticker := time.NewTicker(500 * time.Millisecond)
	defer ticker.Stop()
	for {
		select {
		case <-q.wake:
			q.startPending()
		case <-ticker.C:
			q.checkDone()
		}
	}
}

func (q *pcQueue) containsLocked(job *pcJob) bool {
	for _, j := range q.jobs {
		if j == job {
			return true
		}
	}
	return false
}

func (q *pcQueue) saveQueueLocked() {
	b, _ := json.MarshalIndent(q.jobs, "", "  ")
	if err := os.WriteFile(q.queuePath, b, 0o644); err != nil {
		log.Printf("couldn't save %s: %v", q.queuePath, err)
	}
}

func (q *pcQueue) saveKeys(k archiveKeys) error {
	b, _ := json.MarshalIndent(k, "", "  ")
	tmp := q.keysPath + ".tmp"
	if err := os.WriteFile(tmp, b, 0o600); err != nil {
		return err
	}
	if err := os.Rename(tmp, q.keysPath); err != nil {
		_ = os.Remove(tmp)
		return os.WriteFile(q.keysPath, b, 0o600)
	}
	return nil
}

func (q *pcQueue) startPending() {
	for {
		q.mu.Lock()
		var job *pcJob
		for _, j := range q.jobs {
			if !j.Done && !j.attempted {
				j.attempted = true
				job = j
				break
			}
		}
		if job != nil {
			job.err = nil
		}
		q.mu.Unlock()
		if job == nil {
			return
		}
		q.startJob(job)
	}
}

func (q *pcQueue) setErr(job *pcJob, err error) {
	q.mu.Lock()
	if q.containsLocked(job) {
		job.err = err
	}
	q.mu.Unlock()
}

func (q *pcQueue) startJob(job *pcJob) {
	q.mu.Lock()
	k := q.keys
	present := q.containsLocked(job)
	q.mu.Unlock()
	if !present {
		return
	}
	if !k.ready() {
		q.setErr(job, errors.New("Save your Internet Archive keys first."))
		return
	}
	d, err := q.store.get(job.Item, job.File, k.header())
	if err != nil {
		q.setErr(job, err)
		log.Printf("couldn't start %s on this PC: %v", job.File, err)
		return
	}
	q.mu.Lock()
	still := q.containsLocked(job)
	q.mu.Unlock()
	if !still {
		// Removed while the size check was in flight.
		q.store.forget(job.Item, job.File)
		return
	}
	d.wantAll()
	log.Printf("downloading %s for the Xbox on this PC", job.File)
}

func (q *pcQueue) checkDone() {
	q.mu.Lock()
	type check struct {
		job        *pcJob
		item, file string
	}
	var todo []check
	for _, j := range q.jobs {
		if !j.Done {
			todo = append(todo, check{j, j.Item, j.File})
		}
	}
	q.mu.Unlock()
	for _, c := range todo {
		d := q.store.lookup(c.item, c.file)
		if d == nil {
			continue
		}
		size, have, failed, busy, _ := d.info()
		if failed != nil || size == 0 || have < size || busy {
			continue
		}
		q.mu.Lock()
		if q.containsLocked(c.job) && !c.job.Done {
			c.job.Done = true
			c.job.Size = size
			c.job.err = nil
			q.saveQueueLocked()
			q.mu.Unlock()
			log.Printf("%s is downloaded on this PC - ready for the Xbox", c.job.Name)
			continue
		}
		q.mu.Unlock()
	}
}

func (q *pcQueue) snapshot() pcState {
	q.mu.Lock()
	state := pcState{KeysSaved: q.keys.ready(), Jobs: make([]pcJobState, 0, len(q.jobs))}
	type copyJob struct {
		job        *pcJob
		name       string
		item, file string
		size       int64
		done       bool
		err        error
	}
	var jobs []copyJob
	for _, j := range q.jobs {
		jobs = append(jobs, copyJob{j, j.Name, j.Item, j.File, j.Size, j.Done, j.err})
	}
	q.mu.Unlock()

	for _, j := range jobs {
		st := pcJobState{Name: j.name, Item: j.item, File: j.file, Size: j.size}
		if j.done {
			info, err := os.Stat(q.store.cachePath(j.item, j.file))
			if err == nil && (j.size == 0 || info.Size() == j.size) {
				st.State = "ready"
				st.Size = info.Size()
				st.Have = info.Size()
			} else {
				st.State = "missing"
			}
			state.Jobs = append(state.Jobs, st)
			continue
		}
		if j.err != nil {
			st.State = "failed"
			st.Error = friendlyDownloadError(j.err)
			state.Jobs = append(state.Jobs, st)
			continue
		}
		d := q.store.lookup(j.item, j.file)
		if d == nil {
			st.State = "waiting"
			state.Jobs = append(state.Jobs, st)
			continue
		}
		size, have, failed, busy, foreground := d.info()
		st.Size, st.Have = size, have
		switch {
		case failed != nil:
			st.State = "failed"
			st.Error = friendlyDownloadError(failed)
		case size > 0 && have >= size && !busy:
			st.State = "ready"
		case size == 0:
			st.State = "waiting"
		case foreground:
			st.State = "xbox"
		default:
			st.State = "downloading"
		}
		state.Jobs = append(state.Jobs, st)
	}
	return state
}

// forXbox lists the PC queue entries a paired console can install by itself:
// the files already complete in this PC's cache, with a known size (the
// installer needs it for RAR folder games and zip headers). Anything still
// downloading, failed or missing waits until it's ready; the console asks
// again every few seconds.
func (q *pcQueue) forXbox() []pcXboxGame {
	st := q.snapshot()
	out := make([]pcXboxGame, 0, len(st.Jobs))
	for _, j := range st.Jobs {
		if j.State != "ready" || j.Size <= 0 {
			continue
		}
		out = append(out, pcXboxGame{Name: j.Name, Item: j.Item, File: j.File, Size: j.Size})
		if len(out) == 32 {
			break
		}
	}
	return out
}

// completeJob is the console saying a queued game has been installed on the
// Xbox. The page entry goes and the cached copy on this PC is freed; a no-op
// when the entry was already removed, so retries are harmless.
func (q *pcQueue) completeJob(item, file string) bool {
	q.mu.Lock()
	name := ""
	found := false
	for i, j := range q.jobs {
		if j.Item == item && j.File == file {
			name = j.Name
			q.jobs = append(q.jobs[:i], q.jobs[i+1:]...)
			q.saveQueueLocked()
			found = true
			break
		}
	}
	q.mu.Unlock()
	if !found {
		return false
	}
	q.store.forget(item, file)
	log.Printf("%s is installed on the Xbox - removed it from this PC", name)
	return true
}

func friendlyDownloadError(err error) string {
	var se *statusError
	if errors.As(err, &se) {
		switch se.code {
		case http.StatusUnauthorized, http.StatusForbidden:
			return "Internet Archive refused the keys (" + se.status + "). Check your access and secret key."
		case http.StatusNotFound:
			return "Internet Archive doesn't have that file (" + se.status + ")."
		}
	}
	return err.Error()
}

func (q *pcQueue) saveUserKeys(access, secret string) (string, error) {
	access, secret = strings.TrimSpace(access), strings.TrimSpace(secret)
	if !validKeyPart(access) || !validKeyPart(secret) {
		return "", errors.New("Enter both the access key and the secret key from archive.org/account/s3.php.")
	}
	k := archiveKeys{Access: access, Secret: secret}
	accepted, checked, reason := checkKeys(k)
	if checked && !accepted {
		if reason == "" {
			reason = "archive.org didn't accept those keys."
		}
		return "", errors.New(reason)
	}
	q.keysSaveMu.Lock()
	err := q.saveKeys(k)
	q.keysSaveMu.Unlock()
	if err != nil {
		return "", fmt.Errorf("couldn't save the keys: %w", err)
	}
	q.mu.Lock()
	q.keys = k
	// A saved key is also the user saying "try the failed ones again".
	for _, j := range q.jobs {
		if !j.Done {
			j.err = nil
			j.attempted = false
		}
	}
	q.mu.Unlock()
	q.wakeUp()
	log.Printf("Internet Archive keys saved on this PC")
	if !checked {
		return "Keys saved. archive.org couldn't be reached to check them yet.", nil
	}
	return "Keys saved.", nil
}

func (q *pcQueue) enqueueGame(id int) (string, int, error) {
	if id < 0 || id >= len(embeddedCatalog.Games) {
		return "", 0, errors.New("That game isn't in the catalog.")
	}
	g := embeddedCatalog.Games[id]
	q.mu.Lock()
	if !q.keys.ready() {
		q.mu.Unlock()
		return "", 0, errors.New("Save your Internet Archive keys first.")
	}
	added := 0
	for _, f := range g.Files {
		item, file, label := f[0], f[1], f[2]
		exists := false
		for _, j := range q.jobs {
			if j.Item == item && j.File == file {
				exists = true
				break
			}
		}
		if exists {
			continue
		}
		name := g.Name
		if label != "" {
			name += " - " + label
		}
		q.jobs = append(q.jobs, &pcJob{Name: name, Item: item, File: file})
		added++
	}
	if added > 0 {
		q.saveQueueLocked()
	}
	q.mu.Unlock()
	if added == 0 {
		return g.Name, 0, errors.New("That game is already in the queue.")
	}
	q.wakeUp()
	log.Printf("queued %s on this PC (%d file(s))", g.Name, added)
	return g.Name, added, nil
}

func (q *pcQueue) retryJob(item, file string) error {
	q.mu.Lock()
	var job *pcJob
	for _, j := range q.jobs {
		if j.Item == item && j.File == file {
			job = j
			break
		}
	}
	if job == nil {
		q.mu.Unlock()
		return errors.New("That download isn't in the queue any more.")
	}
	if !q.keys.ready() {
		q.mu.Unlock()
		return errors.New("Save your Internet Archive keys first.")
	}
	wasDone := job.Done
	job.Done = false
	job.Size = 0
	job.err = nil
	job.attempted = false
	q.saveQueueLocked()
	q.mu.Unlock()
	if wasDone {
		// The cache made room for something else: start from a clean file.
		q.store.forget(item, file)
	}
	q.wakeUp()
	return nil
}

func (q *pcQueue) removeJob(item, file string) error {
	d := q.store.lookup(item, file)
	if d != nil && d.foreground() {
		return errors.New("Your Xbox is reading this from the PC right now. Try again when it has finished.")
	}
	q.mu.Lock()
	var job *pcJob
	for i, j := range q.jobs {
		if j.Item == item && j.File == file {
			job = j
			q.jobs = append(q.jobs[:i], q.jobs[i+1:]...)
			break
		}
	}
	if job == nil {
		q.mu.Unlock()
		return errors.New("That download isn't in the queue any more.")
	}
	q.saveQueueLocked()
	q.mu.Unlock()
	q.store.forget(item, file)
	log.Printf("removed %s from this PC", job.Name)
	return nil
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

func writeAPIError(w http.ResponseWriter, status int, err error) {
	writeJSON(w, status, map[string]any{"ok": false, "message": err.Error()})
}

// pagePairing and pageStore are the running helper's, for the Console Status
// panel. Tests that only exercise the download page leave them nil.
var (
	pagePairing *pairing
	pageStore   *store
)

// newPcMux is the local page's server. k is a random per-run token: the page
// URL the tray opens carries it, and every API call needs it. Binding to
// 127.0.0.1 keeps the page off the LAN; the token keeps a random website open
// in the same browser from driving the API.
func newPcMux(q *pcQueue, local *localQueue, token string) *http.ServeMux {
	return newPcMuxWithDash(q, local, token, nil, 0)
}

// newPcMuxWithDash also serves the loopback-only OmniDash QR pairing page. Only
// this loopback mux ever hands the dash token back (to render the QR); the LAN
// mux never exposes it, and archive.org keys are never returned by any route.
func newPcMuxWithDash(q *pcQueue, local *localQueue, token string, access *dashAccess, port int) *http.ServeMux {
	mux := http.NewServeMux()
	allowed := func(w http.ResponseWriter, r *http.Request) bool {
		got := r.URL.Query().Get("k")
		if len(got) != len(token) || subtle.ConstantTimeCompare([]byte(got), []byte(token)) != 1 {
			http.Error(w, "forbidden", http.StatusForbidden)
			return false
		}
		return true
	}
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/" {
			http.NotFound(w, r)
			return
		}
		if !allowed(w, r) {
			return
		}
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("Referrer-Policy", "no-referrer")
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("Content-Security-Policy",
			"default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'")
		w.Write(pageHTML)
	})
	mux.HandleFunc("/api/catalog", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		w.Header().Set("Content-Type", "application/json; charset=utf-8")
		w.Header().Set("Cache-Control", "private, max-age=3600")
		w.Write(catalogJSON)
	})
	mux.HandleFunc("/api/state", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		writeJSON(w, http.StatusOK, q.snapshot())
	})
	mux.HandleFunc("/api/keys", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			Access string `json:"access"`
			Secret string `json:"secret"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&in); err != nil {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read those keys."))
			return
		}
		msg, err := q.saveUserKeys(in.Access, in.Secret)
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "message": msg})
	})
	mux.HandleFunc("/api/queue", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			ID int `json:"id"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1024)).Decode(&in); err != nil {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that game."))
			return
		}
		name, n, err := q.enqueueGame(in.ID)
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		msg := "Queued " + name + "."
		if n > 1 {
			msg = fmt.Sprintf("Queued %s (%d discs).", name, n)
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "message": msg})
	})
	mux.HandleFunc("/api/retry", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			Item string `json:"item"`
			File string `json:"file"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096)).Decode(&in); err != nil || in.Item == "" || in.File == "" {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that download."))
			return
		}
		if err := q.retryJob(in.Item, in.File); err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
	mux.HandleFunc("/api/remove", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			Item string `json:"item"`
			File string `json:"file"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096)).Decode(&in); err != nil || in.Item == "" || in.File == "" {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that download."))
			return
		}
		if err := q.removeJob(in.Item, in.File); err != nil {
			writeAPIError(w, http.StatusConflict, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
	mux.HandleFunc("/api/console/status", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		writeJSON(w, http.StatusOK, liveStatus.snapshot(pagePairing, pageStore))
	})
	mux.HandleFunc("/api/local/state", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		jobs := []localJob{}
		if local != nil {
			jobs = local.snapshot()
			for i := range jobs {
				jobs[i].Files = nil // thousands, for a folder; the page shows none
			}
		}
		writeJSON(w, http.StatusOK, map[string]any{"jobs": jobs})
	})
	mux.HandleFunc("/api/local/path", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			Path string `json:"path"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 16<<10)).Decode(&in); err != nil {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that path."))
			return
		}
		job, err := local.enqueuePath(in.Path)
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "id": job.ID, "name": job.Name, "message": "Queued " + job.Name + "."})
	})
	mux.HandleFunc("/api/local/file", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		name := r.URL.Query().Get("name")
		job, err := local.enqueueUpload(name, r.Body)
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "id": job.ID, "name": job.Name, "message": "Queued " + job.Name + "."})
	})
	mux.HandleFunc("/api/local/folder/begin", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			Name string `json:"name"`
		}
		_ = json.NewDecoder(http.MaxBytesReader(w, r.Body, 4096)).Decode(&in)
		name := in.Name
		if name == "" {
			name = r.URL.Query().Get("name")
		}
		id, err := local.beginFolderUpload(name)
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "id": id})
	})
	mux.HandleFunc("/api/local/folder/file", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		if err := local.addFolderFile(r.URL.Query().Get("id"), r.URL.Query().Get("rel"), r.Body); err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
	mux.HandleFunc("/api/local/folder/commit", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		job, err := local.commitFolderUpload(r.URL.Query().Get("id"), r.URL.Query().Get("name"))
		if err != nil {
			writeAPIError(w, http.StatusBadRequest, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true, "id": job.ID, "name": job.Name, "message": "Queued " + job.Name + "."})
	})
	mux.HandleFunc("/api/local/again", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			ID string `json:"id"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1024)).Decode(&in); err != nil || in.ID == "" {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that game."))
			return
		}
		if err := local.sendAgain(in.ID); err != nil {
			writeAPIError(w, http.StatusConflict, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
	mux.HandleFunc("/api/local/remove", func(w http.ResponseWriter, r *http.Request) {
		if !allowed(w, r) {
			return
		}
		if local == nil {
			writeAPIError(w, http.StatusServiceUnavailable, errors.New("Local games aren't available."))
			return
		}
		if r.Method != http.MethodPost {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		var in struct {
			ID string `json:"id"`
		}
		if err := json.NewDecoder(http.MaxBytesReader(w, r.Body, 1024)).Decode(&in); err != nil || in.ID == "" {
			writeAPIError(w, http.StatusBadRequest, errors.New("Couldn't read that game."))
			return
		}
		if err := local.removeJob(in.ID); err != nil {
			writeAPIError(w, http.StatusConflict, err)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
	registerDashPairRoutes(mux, allowed, q, access, port)
	return mux
}
