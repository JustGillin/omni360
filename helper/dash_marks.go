package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"net/http"
	"os"
	"path"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"
)

// GameMarks.txt editor for OmniDash. Format matches src/GameMarks.cpp:
// tab-separated lines, CRLF, UTF-8 without BOM, %08X hex IDs, `lists` first
// when nextCollection > 1. Untouched and unknown lines keep their raw bytes.

const (
	gameMarksFTPPath   = "/Game/GameMarks.txt"
	gameMarksBakFTP    = "/Game/GameMarks.txt.bak"
	gameMarksMaxBytes  = 16 << 20
	maxGameCollections = 32
)

type gameMarkLine struct {
	raw    string
	tag    string
	n      int
	fields [4]string
	tid    uint32
	name   string // CopyName(fields[2])
	shown  string // CopyName(fields[3]) for name/exe
	cid    uint32 // strtoul(fields[3]) for in
	valid  bool   // recognised by LoadGameMarks
}

type gameMarksDoc struct {
	lines          []gameMarkLine // excludes lists metadata lines
	nextCollection uint32
}

type dashMarkCollection struct {
	ID   string `json:"id"`
	Name string `json:"name"`
}

type dashMarkMember struct {
	CID  string `json:"cid"`
	TID  string `json:"tid"`
	Orig string `json:"orig"`
}

func isHexByte(c byte) bool {
	return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')
}

// strtoulHex mirrors strtoul(s, NULL, 16) for an Xbox 32-bit unsigned long.
func strtoulHex(s string) uint32 {
	s = strings.TrimLeft(s, " \t\r\n\v\f")
	neg := false
	if len(s) > 0 && (s[0] == '+' || s[0] == '-') {
		neg = s[0] == '-'
		s = s[1:]
	}
	if len(s) >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') {
		s = s[2:]
	}
	n := 0
	for n < len(s) && isHexByte(s[n]) {
		n++
	}
	if n == 0 {
		return 0
	}
	v, err := strconv.ParseUint(s[:n], 16, 32)
	if err != nil {
		v = 0xFFFFFFFF
	}
	u := uint32(v)
	if neg {
		u = -u
	}
	return u
}

func parseStrictHex32(s string) (uint32, bool) {
	s = strings.TrimSpace(s)
	if strings.HasPrefix(s, "0x") || strings.HasPrefix(s, "0X") {
		s = s[2:]
	}
	if s == "" {
		return 0, false
	}
	for i := 0; i < len(s); i++ {
		if !isHexByte(s[i]) {
			return 0, false
		}
	}
	v, err := strconv.ParseUint(s, 16, 32)
	return uint32(v), err == nil
}

// copyName is GameMarks.cpp CopyName: stop at NUL, 255 bytes, tabs/CR/LF to space.
func copyName(s string) string {
	if i := strings.IndexByte(s, 0); i >= 0 {
		s = s[:i]
	}
	if len(s) > 255 {
		s = s[:255]
	}
	if !strings.ContainsAny(s, "\t\r\n") {
		return s
	}
	b := []byte(s)
	for i, c := range b {
		if c == '\t' || c == '\r' || c == '\n' {
			b[i] = ' '
		}
	}
	return string(b)
}

func truncateUTF8Bytes(s string, maxBytes int) string {
	if maxBytes <= 0 {
		return ""
	}
	s = strings.ToValidUTF8(s, "")
	if len(s) <= maxBytes {
		return s
	}
	s = s[:maxBytes]
	for len(s) > 0 && !utf8.ValidString(s) {
		s = s[:len(s)-1]
	}
	return s
}

func sanitizeRenameText(s string) string {
	s = strings.ToValidUTF8(s, "")
	s = copyName(s)
	s = strings.Trim(s, " ")
	s = truncateUTF8Bytes(s, 255)
	return strings.Trim(s, " ")
}

func sanitizeCollectionName(s string) string {
	s = strings.ToValidUTF8(s, "")
	s = copyName(s)
	s = strings.TrimSpace(s)
	s = truncateUTF8Bytes(s, 40)
	return strings.TrimSpace(s)
}

func parseMarkLine(raw string) gameMarkLine {
	l := gameMarkLine{raw: raw}
	parts := strings.SplitN(raw, "\t", 4)
	l.n = len(parts)
	for i := 0; i < len(parts) && i < 4; i++ {
		l.fields[i] = parts[i]
	}
	if l.n < 3 {
		return l
	}
	l.tag = l.fields[0]
	switch l.tag {
	case "lists":
		l.tid = strtoulHex(l.fields[1])
		l.valid = true
	case "fav", "hide", "net":
		l.valid = true
		l.tid = strtoulHex(l.fields[1])
		l.name = copyName(l.fields[2])
	case "name", "exe":
		if l.n >= 4 && l.fields[3] != "" {
			l.valid = true
			l.tid = strtoulHex(l.fields[1])
			l.name = copyName(l.fields[2])
			l.shown = copyName(l.fields[3])
		}
	case "list":
		l.valid = true
		l.tid = strtoulHex(l.fields[1])
		l.name = copyName(l.fields[2])
	case "in":
		if l.n >= 4 && l.fields[3] != "" {
			l.valid = true
			l.tid = strtoulHex(l.fields[1])
			l.name = copyName(l.fields[2])
			l.cid = strtoulHex(l.fields[3])
		}
	}
	return l
}

func newGameMarksDoc() gameMarksDoc {
	return gameMarksDoc{lines: []gameMarkLine{}, nextCollection: 1}
}

func parseGameMarks(data []byte) gameMarksDoc {
	doc := newGameMarksDoc()
	data = bytes.TrimPrefix(data, []byte{0xEF, 0xBB, 0xBF})
	parts := strings.Split(string(data), "\n")
	for i, line := range parts {
		if i == len(parts)-1 && line == "" {
			break
		}
		if r := strings.IndexByte(line, '\r'); r >= 0 {
			line = line[:r]
		}
		l := parseMarkLine(line)
		if l.tag == "lists" && l.n >= 3 {
			next := strtoulHex(l.fields[1])
			if next == 0 {
				next = 1
			}
			doc.nextCollection = next
			continue
		}
		doc.lines = append(doc.lines, l)
	}
	if doc.lines == nil {
		doc.lines = []gameMarkLine{}
	}
	return doc
}

func (d gameMarksDoc) serialize() []byte {
	var b strings.Builder
	if d.nextCollection > 1 {
		fmt.Fprintf(&b, "lists\t%08X\t-\r\n", d.nextCollection)
	}
	for _, l := range d.lines {
		b.WriteString(l.raw)
		b.WriteString("\r\n")
	}
	return []byte(b.String())
}

func (d gameMarksDoc) collections() []dashMarkCollection {
	out := []dashMarkCollection{}
	for _, l := range d.lines {
		if l.valid && l.tag == "list" {
			out = append(out, dashMarkCollection{ID: hex8(l.tid), Name: l.name})
		}
	}
	return out
}

func (d gameMarksDoc) collectionCount() int {
	n := 0
	for _, l := range d.lines {
		if l.valid && l.tag == "list" {
			n++
		}
	}
	return n
}

func (d gameMarksDoc) findCollectionByID(id uint32) (gameMarkLine, bool) {
	for _, l := range d.lines {
		if l.valid && l.tag == "list" && l.tid == id {
			return l, true
		}
	}
	return gameMarkLine{}, false
}

func (d gameMarksDoc) findCollectionByName(name string) (gameMarkLine, bool) {
	for _, l := range d.lines {
		if l.valid && l.tag == "list" && strings.EqualFold(l.name, name) {
			return l, true
		}
	}
	return gameMarkLine{}, false
}

func (d gameMarksDoc) members() []dashMarkMember {
	out := []dashMarkMember{}
	for _, l := range d.lines {
		if l.valid && l.tag == "in" {
			out = append(out, dashMarkMember{CID: hex8(l.cid), TID: hex8(l.tid), Orig: l.fields[2]})
		}
	}
	return out
}

func (d gameMarksDoc) hasFlag(tag string, tid uint32, keyName string) bool {
	for _, l := range d.lines {
		if l.valid && l.tag == tag && l.tid == tid && l.name == keyName {
			return true
		}
	}
	return false
}

func (d gameMarksDoc) findText(tag string, tid uint32, keyName string) (string, bool) {
	for _, l := range d.lines {
		if l.valid && l.tag == tag && l.tid == tid && l.name == keyName {
			return l.shown, true
		}
	}
	return "", false
}

// removeMatching returns a fresh slice so shallow struct copies stay immutable.
func (d *gameMarksDoc) removeMatching(match func(gameMarkLine) bool) {
	out := make([]gameMarkLine, 0, len(d.lines))
	for _, l := range d.lines {
		if !match(l) {
			out = append(out, l)
		}
	}
	d.lines = out
}

func (d *gameMarksDoc) appendRaw(raw string) {
	l := parseMarkLine(raw)
	d.lines = append(append([]gameMarkLine(nil), d.lines...), l)
}

func rawNameOf(r libGameRaw) string {
	if r.rawName != "" {
		return r.rawName
	}
	return r.name
}

func (s *dashGamesStore) applyMarksLocked() {
	if len(s.baseGames) != len(s.raws) {
		if s.raws != nil && len(s.games) == len(s.raws) {
			s.baseGames = append([]dashGame{}, s.games...)
		} else {
			s.games = append([]dashGame{}, s.baseGames...)
			return
		}
	}
	if len(s.baseGames) == 0 {
		s.games = []dashGame{}
		return
	}
	out := make([]dashGame, len(s.baseGames))
	copy(out, s.baseGames)
	for i := range out {
		r := s.raws[i]
		keyName := copyName(rawNameOf(r))
		out[i].OrigName = r.name
		out[i].Fav = s.marks.hasFlag("fav", r.titleID, keyName)
		out[i].Hidden = s.marks.hasFlag("hide", r.titleID, keyName)
		out[i].LaunchFile = ""
		if renamed, ok := s.marks.findText("name", r.titleID, keyName); ok && renamed != "" {
			out[i].Name = decodeLibraryText(renamed)
		}
		if r.pkgPath != "" {
			if exe, ok := s.marks.findText("exe", r.titleID, copyName(r.pkgPath)); ok {
				out[i].LaunchFile = decodeLibraryText(exe)
			}
		}
	}
	s.games = out
}

func (s *dashGamesStore) loadMarksFromConnLocked(f *ftpClient) {
	data, err := f.download(gameMarksFTPPath, gameMarksMaxBytes)
	if err != nil {
		if isFTPNotFoundErr(err) {
			s.marks = newGameMarksDoc()
			s.marksLoaded = true
		}
		return
	}
	s.marks = parseGameMarks(data)
	s.marksLoaded = true
}

func isFTPNotFoundErr(err error) bool {
	if err == nil {
		return false
	}
	msg := err.Error()
	low := strings.ToLower(msg)
	return strings.Contains(msg, "550") || strings.Contains(low, "no such file") || strings.Contains(low, "no such folder")
}

func (s *dashGamesStore) setDataDir(dir string) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if strings.TrimSpace(dir) == "" {
		return
	}
	s.marksDirtyPath = filepath.Join(dir, "marks_dirty.json")
	if b, err := os.ReadFile(s.marksDirtyPath); err == nil {
		var st struct {
			Dirty bool `json:"dirty"`
		}
		if json.Unmarshal(b, &st) == nil {
			s.marksDirty = st.Dirty
		}
	}
}

// setDirtyLocked persists dirty so a helper restart keeps the pending state.
func (s *dashGamesStore) setDirtyLocked(dirty bool) {
	s.marksDirty = dirty
	if s.marksDirtyPath == "" {
		return
	}
	b, err := json.Marshal(struct {
		Dirty bool `json:"dirty"`
	}{Dirty: dirty})
	if err != nil {
		return
	}
	_ = os.MkdirAll(filepath.Dir(s.marksDirtyPath), 0o755)
	tmp := s.marksDirtyPath + ".tmp"
	if os.WriteFile(tmp, b, 0o600) == nil {
		_ = os.Rename(tmp, s.marksDirtyPath)
	}
}

func (s *dashGamesStore) marksState(fb *ftpBridge) (gameMarksDoc, bool) {
	f, err := fb.connect()
	if err == nil {
		data, derr := f.download(gameMarksFTPPath, gameMarksMaxBytes)
		s.mu.Lock()
		if derr == nil {
			s.marks = parseGameMarks(data)
			s.marksLoaded = true
			s.applyMarksLocked()
		} else if isFTPNotFoundErr(derr) {
			s.marks = newGameMarksDoc()
			s.marksLoaded = true
			s.applyMarksLocked()
		}
		doc, dirty := s.marks, s.marksDirty
		s.mu.Unlock()
		f.close()
		if doc.lines == nil {
			doc.lines = []gameMarkLine{}
		}
		return doc, dirty
	}
	s.mu.Lock()
	doc, dirty := s.marks, s.marksDirty
	s.mu.Unlock()
	if doc.lines == nil {
		doc.lines = []gameMarkLine{}
	}
	return doc, dirty
}

func writePCMarksBackup(dataDir string, data []byte) error {
	if strings.TrimSpace(dataDir) == "" {
		return nil
	}
	dir := filepath.Join(dataDir, "game_marks_backups")
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	stamp := time.Now().Format("20060102-150405")
	name := filepath.Join(dir, "GameMarks-"+stamp+".txt")
	for n := 1; ; n++ {
		if _, err := os.Stat(name); os.IsNotExist(err) {
			break
		}
		name = filepath.Join(dir, fmt.Sprintf("GameMarks-%s-%d.txt", stamp, n))
	}
	if err := os.WriteFile(name, data, 0o600); err != nil {
		return err
	}
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil
	}
	names := []string{}
	for _, e := range entries {
		if !e.IsDir() && strings.HasPrefix(e.Name(), "GameMarks-") && strings.HasSuffix(e.Name(), ".txt") {
			names = append(names, e.Name())
		}
	}
	sort.Sort(sort.Reverse(sort.StringSlice(names)))
	for i := 20; i < len(names); i++ {
		_ = os.Remove(filepath.Join(dir, names[i]))
	}
	return nil
}

func (s *dashGamesStore) resolveGameForMarks(fb *ftpBridge, idx int) (dashGame, libGameRaw, bool, error) {
	lookup := func() (dashGame, libGameRaw, bool) {
		s.mu.Lock()
		defer s.mu.Unlock()
		if s.games != nil && idx >= 0 && idx < len(s.games) && len(s.raws) == len(s.games) {
			return s.games[idx], s.raws[idx], true
		}
		return dashGame{}, libGameRaw{}, false
	}
	if g, r, ok := lookup(); ok {
		return g, r, true, nil
	}
	if _, _, err := s.get(fb, false); err != nil {
		return dashGame{}, libGameRaw{}, false, err
	}
	g, r, ok := lookup()
	return g, r, ok, nil
}

func validLaunchText(text string) (string, bool) {
	text = strings.TrimSpace(text)
	if text == "" || strings.EqualFold(text, "default.xex") {
		return "", true
	}
	if len(text) > 255 || !strings.HasSuffix(strings.ToLower(text), ".xex") {
		return "", false
	}
	for _, r := range text {
		if r < 0x20 || r == 0x7f {
			return "", false
		}
	}
	if strings.ContainsAny(text, `/\`) {
		return "", false
	}
	return text, true
}

// allocateCollectionID mirrors GameMarks.cpp AddCollection: never reuse an ID
// already used by a collection or an `in` membership.
func allocateCollectionID(d *gameMarksDoc) uint32 {
	id := d.nextCollection
	if id == 0 {
		id = 1
	}
	for {
		collision := false
		for _, l := range d.lines {
			if !l.valid {
				continue
			}
			var used uint32
			if l.tag == "list" {
				used = l.tid
			} else if l.tag == "in" {
				used = l.cid
			} else {
				continue
			}
			if used >= id && used != 0xFFFFFFFF {
				id = used + 1
				collision = true
			}
		}
		if !collision && id != 0 {
			break
		}
		if id == 0 {
			id = 1
		}
	}
	next := id + 1
	if next == 0 {
		next = 1
	}
	d.nextCollection = next
	return id
}

func handleDashMarksUpdate(fb *ftpBridge, gs *dashGamesStore, dataDir string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Idx  int    `json:"idx"`
			TID  string `json:"tid"` // optional: the title ID the phone shows at idx
			Kind string `json:"kind"`
			On   bool   `json:"on"`
			Text string `json:"text"`
			CID  string `json:"cid"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		switch in.Kind {
		case "fav", "hide", "rename", "launch", "collection":
		default:
			writeDashErr(w, http.StatusBadRequest, "bad_kind", "Unknown mark kind.")
			return
		}
		if in.Idx < 0 {
			writeDashErr(w, http.StatusBadRequest, "bad_idx", "Bad game index.")
			return
		}

		g, gr, ok, resolveErr := gs.resolveGameForMarks(fb, in.Idx)
		if resolveErr != nil {
			writeFTPErr(w, resolveErr)
			return
		}
		if !ok {
			writeDashErr(w, http.StatusBadRequest, "bad_idx", "No installed game at that index.")
			return
		}
		// The list moves when a game is installed or removed, so a phone that
		// says which game it means can't change the one that took its place.
		if in.TID != "" && !strings.EqualFold(in.TID, g.TitleID) {
			writeDashErr(w, http.StatusConflict, "list_changed", "The game list has changed. Refresh it and try again.")
			return
		}

		var launchName string
		if in.Kind == "launch" {
			if !gr.folder {
				writeDashErr(w, http.StatusBadRequest, "not_folder_game", "Launch file applies only to folder games.")
				return
			}
			var okText bool
			launchName, okText = validLaunchText(in.Text)
			if !okText {
				writeDashErr(w, http.StatusBadRequest, "bad_file", "Pick an .xex file inside the game folder.")
				return
			}
		}
		var newColName string
		if in.Kind == "collection" && strings.TrimSpace(in.CID) == "" {
			newColName = sanitizeCollectionName(in.Text)
			if newColName == "" {
				writeDashErr(w, http.StatusBadRequest, "bad_name", "Collection name is empty.")
				return
			}
		}

		gs.marksWriteMu.Lock()
		defer gs.marksWriteMu.Unlock()

		f, err := fb.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()

		prevData, derr := f.download(gameMarksFTPPath, gameMarksMaxBytes)
		prevExisted := derr == nil
		if derr != nil && !isFTPNotFoundErr(derr) {
			writeFTPErr(w, derr)
			return
		}
		doc := newGameMarksDoc()
		if prevExisted {
			doc = parseGameMarks(prevData)
		}

		tid := gr.titleID
		keyName := copyName(rawNameOf(gr))
		retCID := ""
		badCode := ""
		badMsg := ""

		switch in.Kind {
		case "fav":
			doc.removeMatching(func(l gameMarkLine) bool {
				return l.valid && l.tag == "fav" && l.tid == tid && l.name == keyName
			})
			if in.On {
				doc.appendRaw(fmt.Sprintf("fav\t%s\t%s", hex8(tid), keyName))
			}
		case "hide":
			doc.removeMatching(func(l gameMarkLine) bool {
				return l.valid && l.tag == "hide" && l.tid == tid && l.name == keyName
			})
			if in.On {
				doc.appendRaw(fmt.Sprintf("hide\t%s\t%s", hex8(tid), keyName))
			}
		case "rename":
			clean := sanitizeRenameText(in.Text)
			doc.removeMatching(func(l gameMarkLine) bool {
				return l.valid && l.tag == "name" && l.tid == tid && l.name == keyName
			})
			if clean != "" && clean != gr.name {
				doc.appendRaw(fmt.Sprintf("name\t%s\t%s\t%s", hex8(tid), keyName, clean))
			}
		case "launch":
			folderKey := copyName(gr.pkgPath)
			if launchName != "" {
				entry, found, serr := f.statEntry(ftpJoin(cleanSlashPath(g.Path), launchName))
				if serr != nil {
					if isFTPNotFoundErr(serr) {
						badCode, badMsg = "bad_file", "No such file in the game folder."
					} else {
						writeFTPErr(w, serr)
						return
					}
				} else if !found || entry.Dir || !strings.HasSuffix(strings.ToLower(entry.Name), ".xex") {
					badCode, badMsg = "bad_file", "No such .xex file in the game folder."
				} else {
					launchName = entry.Name // canonical FATX casing
				}
			}
			if badCode == "" {
				doc.removeMatching(func(l gameMarkLine) bool {
					return l.valid && l.tag == "exe" && l.tid == tid && l.name == folderKey
				})
				if launchName != "" {
					doc.appendRaw(fmt.Sprintf("exe\t%s\t%s\t%s", hex8(tid), folderKey, launchName))
				}
			}
		case "collection":
			cidRaw := strings.TrimSpace(in.CID)
			if cidRaw != "" {
				id, okID := parseStrictHex32(cidRaw)
				var colLine gameMarkLine
				foundCol := false
				if okID {
					colLine, foundCol = doc.findCollectionByID(id)
				}
				if !foundCol {
					badCode, badMsg = "bad_collection", "Unknown collection ID."
					break
				}
				retCID = hex8(colLine.tid)
				doc.removeMatching(func(l gameMarkLine) bool {
					return l.valid && l.tag == "in" && l.tid == tid && l.name == keyName && l.cid == id
				})
				if in.On {
					doc.appendRaw(fmt.Sprintf("in\t%s\t%s\t%s", hex8(tid), keyName, hex8(id)))
				}
			} else {
				id := uint32(0)
				if existing, found := doc.findCollectionByName(newColName); found {
					id = existing.tid
				} else {
					if doc.collectionCount() >= maxGameCollections {
						badCode, badMsg = "collections_full", "Collections are full (32)."
						break
					}
					id = allocateCollectionID(&doc)
					doc.appendRaw(fmt.Sprintf("list\t%s\t%s", hex8(id), newColName))
				}
				retCID = hex8(id)
				doc.removeMatching(func(l gameMarkLine) bool {
					return l.valid && l.tag == "in" && l.tid == tid && l.name == keyName && l.cid == id
				})
				doc.appendRaw(fmt.Sprintf("in\t%s\t%s\t%s", hex8(tid), keyName, hex8(id)))
			}
		}

		if badCode != "" {
			writeDashErr(w, http.StatusBadRequest, badCode, badMsg)
			return
		}

		newData := doc.serialize()
		if prevExisted && len(prevData) > 0 {
			if err := f.upload(gameMarksBakFTP, prevData); err != nil {
				writeFTPErr(w, err)
				return
			}
			if err := writePCMarksBackup(dataDir, prevData); err != nil {
				writeDashErr(w, http.StatusInternalServerError, "backup_failed", "Couldn't write the PC backup of GameMarks.txt.")
				return
			}
		}
		if err := f.upload(gameMarksFTPPath, newData); err != nil {
			writeFTPErr(w, err)
			return
		}
		if sz := f.sizeOf(gameMarksFTPPath); sz >= 0 && sz != int64(len(newData)) {
			writeDashErr(w, http.StatusBadGateway, "ftp_error", "GameMarks.txt size check failed after upload.")
			return
		}

		gs.mu.Lock()
		gs.marks = doc
		gs.marksLoaded = true
		gs.applyMarksLocked()
		gs.marksGen++
		gs.setDirtyLocked(true)
		gs.mu.Unlock()

		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "dirty": true, "cid": retCID})
	}
}

func validExecFTPPath(p string) bool {
	low := strings.ToLower(p)
	allowed := strings.HasPrefix(low, "/hdd1/") || strings.HasPrefix(low, "/usb0/") ||
		strings.HasPrefix(low, "/usb1/") || strings.HasPrefix(low, "/usb2/")
	if !allowed || !strings.HasSuffix(low, ".xex") || path.Clean(p) != p {
		return false
	}
	for _, r := range p {
		if r < 0x20 || r == 0x7f {
			return false
		}
	}
	return true
}

// isRunningFolder reports whether dir is the folder of the Omni360 that's
// answering, /Game, going by the files it keeps beside itself. Someone can have
// an older copy elsewhere, and starting that one would be worse than none.
func isRunningFolder(f *ftpClient, dir string) bool {
	sizes := func(p string) map[string]int64 {
		out := map[string]int64{}
		entries, err := f.list(p)
		if err != nil {
			return out
		}
		for _, e := range entries {
			name := strings.ToLower(e.Name)
			if !e.Dir && (name == "gamemarks.txt" || name == "settings.txt" || name == "library.cache") {
				out[name] = e.Size
			}
		}
		return out
	}
	running, other := sizes("/Game"), sizes(dir)
	if len(running) == 0 || len(running) != len(other) {
		return false
	}
	for name, size := range running {
		if got, ok := other[name]; !ok || got != size {
			return false
		}
	}
	return true
}

func dashboardXCandidates(title string) []string {
	title = strings.TrimSpace(title)
	titleNorm := strings.ReplaceAll(title, "/", `\`)
	low := strings.ToLower(titleNorm)
	mounts := []struct{ prefix, mount string }{
		{`\device\harddisk0\partition1\`, "/Hdd1/"},
		{`\device\mass0\`, "/Usb0/"},
		{`\device\mass1\`, "/Usb1/"},
		{`\device\mass2\`, "/Usb2/"},
	}
	out := []string{}
	for _, m := range mounts {
		if strings.HasPrefix(low, m.prefix) {
			rest := strings.ReplaceAll(titleNorm[len(m.prefix):], `\`, "/")
			cand := path.Clean(m.mount + rest)
			if validExecFTPPath(cand) {
				out = append(out, cand)
			}
			break
		}
	}
	for _, drive := range []string{"Hdd1", "Usb0", "Usb1", "Usb2"} {
		for _, folder := range []string{"Apps/Omni360", "Omni360"} {
			out = append(out, "/"+drive+"/"+folder+"/Omni360.xex", "/"+drive+"/"+folder+"/default.xex")
		}
	}
	return out
}

func handleDashMarksReload(fb *ftpBridge, gs *dashGamesStore, consoleTitle func() string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		f, err := fb.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		title := ""
		if consoleTitle != nil {
			title = consoleTitle()
		}
		if title != "" && !strings.Contains(strings.ToLower(title), "omni360.xex") {
			f.close()
			writeDashErr(w, http.StatusConflict, "reload_not_dashboard", "Omni360 is not the running title; marks reload refused.")
			return
		}
		if _, err := f.list("/Game"); err != nil {
			f.close()
			writeFTPErr(w, err)
			return
		}

		execPath := ""
		for _, cand := range dashboardXCandidates(title) {
			e, ok, serr := f.statEntry(cand)
			if serr != nil || !ok || e.Dir {
				continue
			}
			ep := cleanSlashPath(e.Path)
			// XBDM says which one is running; without it, the files do.
			if title == "" && !isRunningFolder(f, path.Dir(ep)) {
				continue
			}
			if validExecFTPPath(ep) && strings.HasSuffix(strings.ToLower(e.Name), ".xex") {
				execPath = ep
				break
			}
		}
		if execPath == "" {
			f.close()
			writeDashErr(w, http.StatusNotFound, "not_found", "Couldn't find where Omni360 is on the console. Restart it there to see the changes.")
			return
		}

		code, msg, err := f.cmd("SITE EXEC %s", execPath)
		if err != nil || code != http.StatusOK {
			f.close()
			writeDashErr(w, http.StatusBadGateway, "reload_failed", "SITE EXEC failed: "+msg)
			return
		}
		f.close()

		deadline := time.Now().Add(75 * time.Second)
		reloaded := false
		for {
			pf, cerr := fb.connect()
			if cerr == nil {
				_, lerr := pf.list("/Game")
				pf.close()
				if lerr == nil {
					reloaded = true
					break
				}
			}
			rem := time.Until(deadline)
			if rem <= 0 {
				break
			}
			sleep := 2 * time.Second
			if rem < sleep {
				sleep = rem
			}
			time.Sleep(sleep)
		}

		gs.mu.Lock()
		gs.setDirtyLocked(false)
		gs.mu.Unlock()
		if reloaded {
			_, _, _ = gs.get(fb, true) // best effort; library scan may still be running
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "reloaded": reloaded, "dirty": false})
	}
}

func registerDashMarksRoutes(mux *http.ServeMux, auth dashAuth, fb *ftpBridge, gs *dashGamesStore, dataDir string, consoleTitle func() string) {
	mux.HandleFunc("/api/dash/marks", dashGuard(auth, http.MethodGet, func(w http.ResponseWriter, r *http.Request) {
		doc, dirty := gs.marksState(fb)
		writeDashJSON(w, http.StatusOK, map[string]any{
			"ok": true, "dirty": dirty,
			"collections": doc.collections(),
			"members":     doc.members(),
		})
	}))
	mux.HandleFunc("/api/dash/marks/update", dashGuard(auth, http.MethodPost, handleDashMarksUpdate(fb, gs, dataDir)))
	mux.HandleFunc("/api/dash/marks/reload", dashGuard(auth, http.MethodPost, handleDashMarksReload(fb, gs, consoleTitle)))
}
