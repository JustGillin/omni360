package main

import (
	"errors"
	"fmt"
	"io"
	"net/http"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Library and queue diagnostics for OmniDash. Everything runs over the
// dashboard's FTP server with a hard LIST-call and time budget, and never
// downloads game packages to inspect them.

const (
	diagMaxListCalls   = 250
	diagWalkDeadline   = 40 * time.Second
	diagMaxWalkDepth   = 4
	diagMaxItems       = 150
	diagOutsideMaxDirs = 40
	settingsMaxBytes   = 512 << 10
	queueStateMaxBytes = 512 << 10
	queueLogTailBytes  = 256 << 10
)

// downloadTail reads the last maxBytes of p with FTP REST (FtpServer.cpp seeks
// to session.restAt for RETR). Falls back to a capped plain RETR when SIZE fails.
func (f *ftpClient) downloadTail(p string, maxBytes int64) ([]byte, error) {
	p, err := cleanFTPPath(p)
	if err != nil || p == "/" || isDriveRoot(p) || maxBytes <= 0 {
		return nil, errors.New("bad tail path or size")
	}
	size := f.sizeOf(p)
	if size < 0 {
		return f.download(p, 2<<20)
	}
	off := size - maxBytes
	if off < 0 {
		off = 0
	}
	dc, err := f.pasv()
	if err != nil {
		return nil, err
	}
	code, msg, err := f.cmd("REST %d", off)
	if err != nil || code != 350 {
		_ = dc.Close()
		return nil, fmt.Errorf("REST: %s", msg)
	}
	code, msg, err = f.cmd("RETR %s", p)
	if err != nil || code/100 != 1 {
		_ = dc.Close()
		return nil, fmt.Errorf("RETR: %s", msg)
	}
	freshDeadline(dc, 45*time.Second)
	data, rerr := io.ReadAll(io.LimitReader(dc, maxBytes))
	_ = dc.Close()
	rc, rmsg, rerr2 := f.readReply()
	if rerr != nil {
		return nil, rerr
	}
	if rerr2 != nil || !expect2xx(rc) {
		return nil, fmt.Errorf("RETR end: %s", rmsg)
	}
	return data, nil
}

type dashPathEntry struct {
	Path string `json:"path"`
}

type dashLibDiagItem struct {
	Name    string `json:"name"`
	FTPPath string `json:"ftp_path"`
	Kind    string `json:"kind"`
	TID     string `json:"tid"`
	InCache bool   `json:"in_cache"`
	Reason  string `json:"reason"`
	Detail  string `json:"detail"`
	Exes    string `json:"exes"`
}

type dashLibDiagReply struct {
	OK          bool              `json:"ok"`
	AutoscanOff bool              `json:"autoscan_off"`
	ScanPaths   []dashPathEntry   `json:"scan_paths"`
	ShelfPaths  []dashPathEntry   `json:"shelf_paths"`
	Items       []dashLibDiagItem `json:"items"`
}

type dashQueueDiagRecord struct {
	Name    string `json:"name"`
	Kind    string `json:"kind"`
	Outcome int    `json:"outcome"`
	Result  string `json:"result"`
	Detail  string `json:"detail"`
}

type dashQueueDiagReply struct {
	OK          bool                  `json:"ok"`
	Found       bool                  `json:"found"`
	Outcome     int                   `json:"outcome"`
	Hint        string                `json:"hint"`
	ResultText  string                `json:"result_text"`
	DetailText  string                `json:"detail_text"`
	XboxRecords []dashQueueDiagRecord `json:"xbox_records"`
	LogLines    []string              `json:"log_lines"`
}

// --- settings.txt parsing ---

type settingPathVal struct {
	console string
	depth   int
}

type diagSettings struct {
	games       []settingPathVal
	og          *settingPathVal
	xbla        *settingPathVal
	shelves     map[string][]settingPathVal
	installs    map[string]*settingPathVal
	autoscanOff bool
}

func splitSettingDepth(value string) (string, int) {
	value = strings.TrimRight(value, "\r\n")
	depth := 3
	if i := strings.LastIndexByte(value, '|'); i >= 0 {
		if n, err := strconv.Atoi(strings.TrimSpace(value[i+1:])); err == nil {
			depth = n
		} else {
			depth = 0
		}
		value = value[:i]
	}
	if depth < 0 {
		depth = 0
	}
	if depth > 6 {
		depth = 6
	}
	value = strings.TrimRight(strings.TrimSpace(value), `\`)
	return value, depth
}

func parseDiagSettings(data []byte) diagSettings {
	s := diagSettings{
		shelves:  map[string][]settingPathVal{},
		installs: map[string]*settingPathVal{},
	}
	keys := []string{
		"games-path: ", "og-install: ", "xbla-path: ",
		"ports-path: ", "apps-path: ", "homebrew-path: ", "emulators-path: ",
		"ports-install: ", "apps-install: ", "homebrew-install: ", "emulators-install: ",
		"library-autoscan: ",
	}
	for _, raw := range strings.Split(string(data), "\n") {
		line := raw
		if i := strings.IndexByte(line, '\r'); i >= 0 {
			line = line[:i]
		}
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		for _, key := range keys {
			if !strings.HasPrefix(line, key) {
				continue
			}
			val := strings.TrimRight(line[len(key):], "\r\n")
			if key == "library-autoscan: " {
				if strings.EqualFold(strings.TrimSpace(val), "off") {
					s.autoscanOff = true
				}
				break
			}
			clean, depth := splitSettingDepth(val)
			if len(clean) < 3 {
				break
			}
			pv := settingPathVal{console: clean, depth: depth}
			switch key {
			case "games-path: ":
				if len(s.games) < 8 { // first + MAX_MORE_GAMES_PATHS (7)
					s.games = append(s.games, pv)
				}
			case "og-install: ":
				if s.og == nil {
					v := pv
					s.og = &v
				}
			case "xbla-path: ":
				if s.xbla == nil {
					v := pv
					s.xbla = &v
				}
			default:
				kind := strings.TrimSuffix(strings.TrimSuffix(key, "-path: "), "-install: ")
				if strings.HasSuffix(key, "-path: ") {
					if len(s.shelves[kind]) < 8 {
						s.shelves[kind] = append(s.shelves[kind], pv)
					}
				} else if s.installs[kind] == nil {
					v := pv
					s.installs[kind] = &v
				}
			}
			break
		}
	}
	return s
}

// --- budgeted FTP walker ---

type diagWalker struct {
	f        *ftpClient
	calls    int
	maxCalls int
	deadline time.Time
	cache    map[string][]ftpEntry
	errs     map[string]error
}

func newDiagWalker(f *ftpClient) *diagWalker {
	return &diagWalker{
		f: f, maxCalls: diagMaxListCalls, deadline: time.Now().Add(diagWalkDeadline),
		cache: map[string][]ftpEntry{}, errs: map[string]error{},
	}
}

func (w *diagWalker) overBudget() bool {
	return w.calls >= w.maxCalls || time.Now().After(w.deadline)
}

func (w *diagWalker) list(p string) ([]ftpEntry, error) {
	p = cleanSlashPath(p)
	low := strings.ToLower(p)
	if entries, ok := w.cache[low]; ok {
		return entries, nil
	}
	if err, ok := w.errs[low]; ok {
		return nil, err
	}
	if w.overBudget() {
		return nil, errors.New("diagnostic budget reached")
	}
	w.calls++
	entries, err := w.f.list(p)
	if err != nil {
		w.errs[low] = err
		return nil, err
	}
	w.cache[low] = entries
	return entries, nil
}

func (w *diagWalker) dirExists(p string) bool {
	_, err := w.list(p)
	return err == nil
}

// --- roots and cache representation index ---

type diagRoot struct {
	path      string // FTP path
	depth     int
	isContent bool
	kinds     []string // shelf kinds for shelf roots
}

func isContentBaseFTP(p string) bool {
	low := strings.ToLower(cleanSlashPath(p))
	return strings.HasSuffix(low, "/content/0000000000000000")
}

func drivePrefixConsole(p string) string {
	p = strings.TrimSpace(p)
	if i := strings.IndexByte(p, ':'); i > 0 {
		d := p[:i]
		for _, canon := range []string{"Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU", "HddX"} {
			if strings.EqualFold(d, canon) {
				return canon + ":"
			}
		}
		return strings.ToUpper(d[:1]) + strings.ToLower(d[1:]) + ":"
	}
	return "Hdd1:"
}

func canonicalDriveName(d string) string {
	for _, c := range []string{"Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU", "HddX"} {
		if strings.EqualFold(d, c) {
			return c
		}
	}
	return d
}

func shelfKindLabel(r diagRoot) string {
	for _, k := range []string{"ports", "apps", "homebrew", "emulators"} {
		for _, rk := range r.kinds {
			if rk == k {
				return k
			}
		}
	}
	return ""
}

func isSameOrInsideFTP(p, root string) bool {
	p, root = cleanSlashPath(p), cleanSlashPath(root)
	return strings.EqualFold(p, root) || pathsInside(p, root)
}

func isDashboardFTPDir(p, name string) bool {
	lowP := strings.ToLower(cleanSlashPath(p))
	if lowP == "/game" || strings.HasPrefix(lowP, "/game/") {
		return true
	}
	if strings.HasSuffix(lowP, "/apps/omni360") || strings.Contains(lowP, "/apps/omni360/") {
		return true
	}
	if strings.Contains(strings.ToLower(name), "omni360") && strings.HasSuffix(strings.ToLower(ftpParent(lowP)), "/apps") {
		return true
	}
	return false
}

func entriesContainLibraryCache(entries []ftpEntry) bool {
	for _, e := range entries {
		if !e.Dir && strings.EqualFold(e.Name, "Library.cache") {
			return true
		}
	}
	return false
}

func computeDiagRoots(w *diagWalker, s diagSettings) ([]diagRoot, []diagRoot) {
	gameRoots := []diagRoot{}
	seenGame := map[string]bool{}
	addGame := func(console string, depth int, contentFlag bool) {
		ftpP := cleanSlashPath(consolePathToFTP(console))
		if ftpP == "/" || seenGame[strings.ToLower(ftpP)] {
			return
		}
		seenGame[strings.ToLower(ftpP)] = true
		if isContentBaseFTP(ftpP) {
			contentFlag = true
		}
		gameRoots = append(gameRoots, diagRoot{path: ftpP, depth: depth, isContent: contentFlag})
	}

	firstConsole := `Hdd1:\Content\0000000000000000`
	firstDepth := 3
	if len(s.games) > 0 {
		firstConsole = s.games[0].console
		firstDepth = s.games[0].depth
	}
	addGame(firstConsole, firstDepth, false)
	if s.og != nil {
		ogFTP := consolePathToFTP(s.og.console)
		if !strings.EqualFold(ogFTP, consolePathToFTP(firstConsole)) {
			addGame(s.og.console, s.og.depth, false)
		}
	}

	contentBaseConsole := drivePrefixConsole(firstConsole) + `\Content\0000000000000000`
	if s.xbla != nil {
		contentBaseConsole = s.xbla.console
	}
	addGame(contentBaseConsole, 3, true)

	driveRootFTP := map[string]string{} // "hdd1" etc -> listed FTP drive path
	if top, err := w.list("/"); err == nil {
		for _, e := range top {
			if !e.Dir {
				continue
			}
			for _, d := range []string{"Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU"} {
				if strings.EqualFold(e.Name, d) {
					driveRootFTP[strings.ToLower(d)] = e.Path
				}
			}
		}
	}
	for _, d := range []string{"Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU"} {
		if driveRootFTP[strings.ToLower(d)] == "" && !w.dirExists("/"+d) {
			continue
		}
		addGame(d+`:\Content\0000000000000000`, 3, true)
	}
	for i := 1; i < len(s.games) && i <= 7; i++ {
		addGame(s.games[i].console, s.games[i].depth, false)
	}

	shelfRoots := []diagRoot{}
	shelfIndex := map[string]int{}
	addShelf := func(ftpP string, depth int, kind string) {
		ftpP = cleanSlashPath(ftpP)
		if ftpP == "/" || ftpP == "" {
			return
		}
		low := strings.ToLower(ftpP)
		if idx, ok := shelfIndex[low]; ok {
			r := &shelfRoots[idx]
			has := false
			for _, k := range r.kinds {
				if k == kind {
					has = true
				}
			}
			if !has {
				r.kinds = append(r.kinds, kind)
			}
			return
		}
		shelfIndex[low] = len(shelfRoots)
		shelfRoots = append(shelfRoots, diagRoot{path: ftpP, depth: depth, kinds: []string{kind}})
	}

	gamesDriveName := strings.TrimSuffix(drivePrefixConsole(firstConsole), ":")
	gamesDrive := strings.ToLower(gamesDriveName)
	hdd1Exists := driveRootFTP["hdd1"] != "" || w.dirExists("/Hdd1")
	gamesDriveExists := gamesDrive != "hdd1" && driveRootFTP[gamesDrive] != ""

	kindsMeta := []struct{ kind, defName string }{
		{"ports", "Ports"}, {"apps", "Apps"}, {"homebrew", "Homebrew"}, {"emulators", "Emulators"},
	}
	for _, km := range kindsMeta {
		listed := s.shelves[km.kind]
		listedFTP := map[string]bool{}
		for _, lv := range listed {
			ftpP := cleanSlashPath(consolePathToFTP(lv.console))
			low := strings.ToLower(ftpP)
			if !listedFTP[low] {
				listedFTP[low] = true
				addShelf(ftpP, lv.depth, km.kind)
			}
		}
		installConsole := ""
		installDepth := 3
		if s.installs[km.kind] != nil {
			installConsole = s.installs[km.kind].console
			installDepth = s.installs[km.kind].depth
		} else if len(listed) > 0 {
			installConsole = listed[0].console
			installDepth = listed[0].depth
		} else if hdd1Exists || !gamesDriveExists {
			installConsole = `Hdd1:\` + km.defName
		} else {
			installConsole = canonicalDriveName(gamesDriveName) + `:\` + km.defName
		}
		installFTP := cleanSlashPath(consolePathToFTP(installConsole))
		if !listedFTP[strings.ToLower(installFTP)] && len(listed) < 8 && w.dirExists(installFTP) {
			addShelf(installFTP, installDepth, km.kind)
		}
	}

	if len(gameRoots) > 14 {
		gameRoots = gameRoots[:14]
	}
	return gameRoots, shelfRoots
}

type cacheCoverage struct {
	coveredDirs map[string]bool
	coveredPkgs map[string]bool
}

func buildCacheCoverage(raw []libGameRaw) cacheCoverage {
	c := cacheCoverage{coveredDirs: map[string]bool{}, coveredPkgs: map[string]bool{}}
	for _, r := range raw {
		if strings.TrimSpace(r.pkgPath) == "" {
			continue
		}
		pkgFTP := cleanSlashPath(consolePathToFTP(r.pkgPath))
		dir := pkgFTP
		if !r.folder {
			c.coveredPkgs[strings.ToLower(pkgFTP)] = true
			dir = ftpParent(pkgFTP)
		}
		for cur := cleanSlashPath(dir); cur != "/" && cur != "" && !isDriveRoot(cur); cur = ftpParent(cur) {
			c.coveredDirs[strings.ToLower(cur)] = true
			next := ftpParent(cur)
			if next == cur {
				break
			}
		}
	}
	return c
}

func (c cacheCoverage) dirRepresented(p string) bool {
	p = cleanSlashPath(p)
	return c.coveredDirs[strings.ToLower(p)] || c.coveredPkgs[strings.ToLower(p)]
}

// --- library diagnostics walker ---

func lowerExtName(name string, exts ...string) bool {
	low := strings.ToLower(name)
	for _, ext := range exts {
		if strings.HasSuffix(low, ext) {
			return true
		}
	}
	return false
}

func firstNamesJoin(names []string, capN int) string {
	if len(names) > capN {
		names = names[:capN]
	}
	return strings.Join(names, ",")
}

func hex8IfHex(s string) string {
	if !isHexN(s, 8) {
		return ""
	}
	v, err := strconv.ParseUint(s, 16, 32)
	if err != nil {
		return ""
	}
	return hex8(uint32(v))
}

func isGameContentTypeFolder(name, tidDirName string) bool {
	if contentTypeIsGame(name) {
		return true
	}
	return strings.EqualFold(name, "00000002") && strings.EqualFold(tidDirName, "584E07D2")
}

func skippedFolderDetail(name string) string {
	if strings.HasPrefix(name, "$") {
		return "dollar"
	}
	if len(name) > 5 && strings.EqualFold(name[len(name)-5:], ".data") {
		return "data"
	}
	if isHexN(name, 8) || isHexN(name, 16) {
		return "hex"
	}
	return ""
}

func packageFileLike(name string) bool {
	low := strings.ToLower(name)
	if lowerExtName(name, ".xex", ".xbe", ".zip", ".7z", ".rar", ".txt", ".ini", ".cfg", ".xml", ".json", ".png", ".jpg", ".jpeg", ".log", ".md", ".pdf") {
		return false
	}
	if strings.HasSuffix(low, ".live") || strings.HasSuffix(low, ".pkg") {
		return true
	}
	return !strings.Contains(name, ".") || isHexN(name, 32) || isHexN(name, 40)
}

type libDiagBuilder struct {
	w          *diagWalker
	cov        cacheCoverage
	gameRoots  []diagRoot
	shelfRoots []diagRoot
	items      []dashLibDiagItem
	seenItem   map[string]bool
}

func (b *libDiagBuilder) inGameRoot(p string) bool {
	for _, r := range b.gameRoots {
		if isSameOrInsideFTP(p, r.path) {
			return true
		}
	}
	return false
}

func (b *libDiagBuilder) inShelfRoot(p string) bool {
	for _, r := range b.shelfRoots {
		if isSameOrInsideFTP(p, r.path) {
			return true
		}
	}
	return false
}

func (b *libDiagBuilder) add(it dashLibDiagItem) {
	key := it.Reason + "|" + strings.ToLower(cleanSlashPath(it.FTPPath))
	if b.seenItem[key] || len(b.items) >= 500 {
		return
	}
	b.seenItem[key] = true
	b.items = append(b.items, it)
}

func (b *libDiagBuilder) walkScanRoot(r diagRoot) {
	entries, err := b.w.list(r.path)
	if err != nil || entriesContainLibraryCache(entries) {
		return
	}
	maxDepth := r.depth
	if maxDepth < 1 {
		maxDepth = 1
	}
	if maxDepth > diagMaxWalkDepth {
		maxDepth = diagMaxWalkDepth
	}
	for _, e := range entries {
		if !e.Dir && lowerExtName(e.Name, ".zip", ".7z", ".rar") && !b.cov.coveredPkgs[strings.ToLower(e.Path)] {
			b.add(dashLibDiagItem{
				Name: e.Name, FTPPath: e.Path, Kind: "archive", Reason: "unpacked_archive",
			})
		}
	}
	for _, ch := range entries {
		if !ch.Dir || b.w.overBudget() {
			continue
		}
		if strings.EqualFold(ch.Name, "$SystemUpdate") || isDashboardFTPDir(ch.Path, ch.Name) {
			continue
		}
		if r.isContent && (isHexN(ch.Name, 8) || isHexN(ch.Name, 16)) {
			b.walkContentTID(ch.Path, 1, maxDepth, ch.Name)
			continue
		}
		b.classifyNormalChild(ch, 1, maxDepth, "")
	}
}

// walkContentTID lists <Content base>/<TID> and classifies its content-type dirs.
func (b *libDiagBuilder) walkContentTID(p string, relDepth, maxDepth int, tidDirName string) {
	if b.w.overBudget() || relDepth > maxDepth {
		return
	}
	entries, err := b.w.list(p)
	if err != nil || entriesContainLibraryCache(entries) {
		return
	}
	tid := hex8IfHex(tidDirName)
	for _, ch := range entries {
		if !ch.Dir || b.w.overBudget() {
			continue
		}
		if strings.EqualFold(ch.Name, "$SystemUpdate") || isDashboardFTPDir(ch.Path, ch.Name) {
			continue
		}
		if isHexN(ch.Name, 8) && !isGameContentTypeFolder(ch.Name, tidDirName) {
			if !b.cov.dirRepresented(ch.Path) {
				b.add(dashLibDiagItem{
					Name: ch.Name, FTPPath: ch.Path, Kind: "folder", TID: tid,
					Reason: "content_type_folder", Detail: strings.ToUpper(ch.Name),
				})
			}
			continue
		}
		b.walkFolder(ch.Path, relDepth+1, maxDepth, tidDirName)
	}
}

func (b *libDiagBuilder) classifyNormalChild(ch ftpEntry, childRel, maxDepth int, contentTID string) {
	if b.w.overBudget() || childRel > maxDepth {
		return
	}
	if strings.EqualFold(ch.Name, "$SystemUpdate") || isDashboardFTPDir(ch.Path, ch.Name) {
		return
	}
	if skipDetail := skippedFolderDetail(ch.Name); skipDetail != "" {
		if skipDetail == "data" && len(ch.Name) >= 5 {
			// <pkg>.data next to its <pkg> file is normal FATX package layout;
			// only flag an orphaned .data folder left without its package file.
			base := ch.Name[:len(ch.Name)-5]
			if sibs, err := b.w.list(ftpParent(ch.Path)); err == nil {
				for _, s := range sibs {
					if !s.Dir && strings.EqualFold(s.Name, base) {
						return
					}
				}
			}
		}
		if !b.cov.dirRepresented(ch.Path) {
			b.add(dashLibDiagItem{
				Name: ch.Name, FTPPath: ch.Path, Kind: "folder",
				Reason: "skipped_name", Detail: skipDetail,
			})
		}
		return
	}
	b.walkFolder(ch.Path, childRel, maxDepth, contentTID)
}

func (b *libDiagBuilder) walkFolder(p string, relDepth, maxDepth int, contentTID string) {
	if b.w.overBudget() || relDepth > maxDepth {
		return
	}
	entries, err := b.w.list(p)
	if err != nil || entriesContainLibraryCache(entries) || isDashboardFTPDir(p, baseNameOf(p)) {
		return
	}

	exes := []string{}
	archives := []string{}
	pkgFiles := 0
	subDirs := []ftpEntry{}
	for _, e := range entries {
		if e.Dir {
			if e.Name != "." && e.Name != ".." {
				subDirs = append(subDirs, e)
			}
			continue
		}
		if lowerExtName(e.Name, ".xex", ".xbe") {
			exes = append(exes, e.Name)
		} else if lowerExtName(e.Name, ".zip", ".7z", ".rar") {
			archives = append(archives, e.Name)
		} else if packageFileLike(e.Name) {
			pkgFiles++
		}
	}

	represented := b.cov.dirRepresented(p)
	if represented {
		if len(exes) > 0 {
			return
		}
	} else {
		tid := ""
		if contentTID != "" {
			tid = hex8IfHex(contentTID)
		}
		reason := ""
		switch {
		case len(exes) > 0:
			reason = "not_picked"
		case len(archives) > 0:
			reason = "unpacked_archive"
		case pkgFiles > 0:
			reason = "not_picked"
		case relDepth == 1 || len(subDirs) == 0:
			reason = "no_executable"
		}
		if reason != "" {
			b.add(dashLibDiagItem{
				Name: baseNameOf(p), FTPPath: p, Kind: "folder", TID: tid,
				Reason: reason, Exes: firstNamesJoin(exes, 8),
			})
			if reason == "not_picked" {
				return
			}
		}
	}

	if relDepth >= maxDepth {
		return
	}
	for _, ch := range subDirs {
		if b.w.overBudget() {
			return
		}
		b.classifyNormalChild(ch, relDepth+1, maxDepth, contentTID)
	}
}

func (b *libDiagBuilder) walkShelfRoot(r diagRoot) {
	entries, err := b.w.list(r.path)
	if err != nil || entriesContainLibraryCache(entries) {
		return
	}
	kind := shelfKindLabel(r)
	for _, e := range entries {
		if !e.Dir && lowerExtName(e.Name, ".zip", ".7z", ".rar") {
			b.add(dashLibDiagItem{
				Name: e.Name, FTPPath: e.Path, Kind: "archive", Reason: "unpacked_archive", Detail: kind,
			})
		}
	}
	for _, ch := range entries {
		if !ch.Dir || b.w.overBudget() {
			continue
		}
		lowName := strings.ToLower(ch.Name)
		if lowName == "$systemupdate" || strings.HasPrefix(lowName, "$") || strings.HasSuffix(lowName, ".data") {
			continue
		}
		if isDashboardFTPDir(ch.Path, ch.Name) {
			continue
		}
		if b.inGameRoot(ch.Path) && b.cov.dirRepresented(ch.Path) {
			continue
		}
		sub, lerr := b.w.list(ch.Path)
		if lerr != nil || entriesContainLibraryCache(sub) {
			continue
		}
		exes := []string{}
		hasArchive := false
		for _, f := range sub {
			if f.Dir {
				continue
			}
			if lowerExtName(f.Name, ".xex", ".xbe") {
				exes = append(exes, f.Name)
			} else if lowerExtName(f.Name, ".zip", ".7z", ".rar") {
				hasArchive = true
			}
		}
		switch {
		case len(exes) > 0:
			b.add(dashLibDiagItem{
				Name: ch.Name, FTPPath: ch.Path, Kind: "folder", Reason: "shelf_folder",
				Detail: kind, Exes: firstNamesJoin(exes, 5),
			})
		case hasArchive:
			b.add(dashLibDiagItem{
				Name: ch.Name, FTPPath: ch.Path, Kind: "folder", Reason: "unpacked_archive", Detail: kind,
			})
		default:
			b.add(dashLibDiagItem{
				Name: ch.Name, FTPPath: ch.Path, Kind: "folder", Reason: "no_executable", Detail: kind,
			})
		}
	}
}

func (b *libDiagBuilder) scanOutsideRoots(topEntries []ftpEntry) {
	checked := 0
	for _, driveName := range []string{"Hdd1", "Usb0", "Usb1", "Usb2", "OnBoardMU"} {
		drivePath := ""
		for _, e := range topEntries {
			if e.Dir && strings.EqualFold(e.Name, driveName) {
				drivePath = e.Path
				break
			}
		}
		if drivePath == "" || b.w.overBudget() {
			continue
		}
		top, err := b.w.list(drivePath)
		if err != nil {
			continue
		}
		for _, ch := range top {
			if !ch.Dir {
				continue
			}
			lowName := strings.ToLower(ch.Name)
			if lowName == "content" || lowName == "$systemupdate" || strings.HasPrefix(lowName, "$") ||
				strings.HasSuffix(lowName, ".data") || strings.EqualFold(ch.Name, "Cache") {
				continue
			}
			if isDashboardFTPDir(ch.Path, ch.Name) || b.inGameRoot(ch.Path) || b.inShelfRoot(ch.Path) {
				continue
			}
			if checked >= diagOutsideMaxDirs || b.w.overBudget() {
				return
			}
			checked++
			sub, lerr := b.w.list(ch.Path)
			if lerr != nil || entriesContainLibraryCache(sub) {
				continue
			}
			exes := []string{}
			for _, f := range sub {
				if !f.Dir && strings.HasSuffix(strings.ToLower(f.Name), ".xex") {
					exes = append(exes, f.Name)
				}
			}
			if len(exes) > 0 {
				b.add(dashLibDiagItem{
					Name: ch.Name, FTPPath: ch.Path, Kind: "folder", Reason: "outside_scan_paths",
					Exes: firstNamesJoin(exes, 8),
				})
			}
		}
	}
}

var diagReasonRank = map[string]int{
	"not_picked":          0,
	"outside_scan_paths":  1,
	"unpacked_archive":    2,
	"no_executable":       3,
	"content_type_folder": 4,
	"skipped_name":        5,
	"shelf_folder":        6,
	"marked_hidden":       7,
}

func computeLibraryDiagnosis(f *ftpClient, gs *dashGamesStore) dashLibDiagReply {
	w := newDiagWalker(f)
	reply := dashLibDiagReply{
		OK:         true,
		ScanPaths:  []dashPathEntry{},
		ShelfPaths: []dashPathEntry{},
		Items:      []dashLibDiagItem{},
	}

	var settingsData []byte
	if data, err := f.download("/Game/settings.txt", settingsMaxBytes); err == nil {
		settingsData = data
	}
	st := parseDiagSettings(settingsData)
	reply.AutoscanOff = st.autoscanOff

	gameRoots, shelfRoots := computeDiagRoots(w, st)
	for _, r := range gameRoots {
		reply.ScanPaths = append(reply.ScanPaths, dashPathEntry{Path: r.path})
	}
	for _, r := range shelfRoots {
		reply.ShelfPaths = append(reply.ShelfPaths, dashPathEntry{Path: r.path})
	}

	var rawCache []libGameRaw
	if data, err := f.download("/Game/Library.cache", 64<<20); err == nil {
		if parsed, perr := parseLibraryCacheRaw(data); perr == nil {
			rawCache = parsed
		}
	}
	if rawCache == nil && gs != nil {
		gs.mu.Lock()
		if gs.source == "library" {
			rawCache = append([]libGameRaw(nil), gs.raws...)
		}
		gs.mu.Unlock()
	}
	if rawCache == nil {
		rawCache = []libGameRaw{}
	}

	marksDoc := newGameMarksDoc()
	if data, err := f.download(gameMarksFTPPath, gameMarksMaxBytes); err == nil {
		marksDoc = parseGameMarks(data)
	} else if gs != nil {
		gs.mu.Lock()
		if gs.marksLoaded {
			marksDoc = gs.marks
		}
		gs.mu.Unlock()
	}

	b := &libDiagBuilder{
		w: w, cov: buildCacheCoverage(rawCache), gameRoots: gameRoots, shelfRoots: shelfRoots,
		seenItem: map[string]bool{},
	}
	for _, r := range rawCache {
		if !marksDoc.hasFlag("hide", r.titleID, copyName(rawNameOf(r))) {
			continue
		}
		pkgFTP := cleanSlashPath(consolePathToFTP(r.pkgPath))
		openDir := pkgFTP
		kind := "package"
		if r.folder {
			kind = "folder"
		} else {
			openDir = ftpParent(pkgFTP)
		}
		name := r.name
		if strings.TrimSpace(name) == "" {
			name = baseNameOf(pkgFTP)
		}
		b.add(dashLibDiagItem{
			Name: name, FTPPath: openDir, Kind: kind, TID: hex8(r.titleID), InCache: true, Reason: "marked_hidden",
		})
	}

	for _, r := range gameRoots {
		if w.overBudget() {
			break
		}
		b.walkScanRoot(r)
	}
	for _, r := range shelfRoots {
		if w.overBudget() {
			break
		}
		b.walkShelfRoot(r)
	}
	if top, err := w.list("/"); err == nil && !w.overBudget() {
		b.scanOutsideRoots(top)
	}

	items := b.items
	sort.SliceStable(items, func(i, j int) bool {
		ri, rj := diagReasonRank[items[i].Reason], diagReasonRank[items[j].Reason]
		if ri != rj {
			return ri < rj
		}
		li, lj := strings.ToLower(items[i].Name), strings.ToLower(items[j].Name)
		if li != lj {
			return li < lj
		}
		return items[i].Name < items[j].Name
	})
	if len(items) > diagMaxItems {
		items = items[:diagMaxItems]
	}
	if items == nil {
		items = []dashLibDiagItem{}
	}
	reply.Items = items
	return reply
}

// --- queue failure state and DebugInfo.txt ---

type queueStateRec map[string]string

func parseQueueStateRecords(data []byte) []queueStateRec {
	out := []queueStateRec{}
	text := decodeLibraryText(string(data))
	var cur queueStateRec
	inDone := false
	flush := func() {
		if inDone && cur != nil {
			out = append(out, cur)
		}
		cur = nil
		inDone = false
	}
	for _, raw := range strings.Split(text, "\n") {
		line := strings.TrimRight(raw, "\r")
		if strings.HasPrefix(line, "done=") || strings.HasPrefix(line, "job=") {
			flush()
			cur = queueStateRec{}
			inDone = strings.HasPrefix(line, "done=")
		}
		if cur == nil {
			continue
		}
		eq := strings.IndexByte(line, '=')
		if eq <= 0 {
			continue
		}
		cur[line[:eq]] = line[eq+1:]
	}
	flush()
	return out
}

func queueRecOutcome(rec queueStateRec) int {
	n, err := strconv.Atoi(strings.TrimSpace(rec["outcome"]))
	if err != nil {
		return 0
	}
	return n
}

func isQueueFailureOutcome(o int) bool {
	return o == 3 || o == 4 || o == 5 || o == 6
}

func queueRecBestName(rec queueStateRec) string {
	for _, k := range []string{"name", "game", "title"} {
		if v := strings.TrimSpace(rec[k]); v != "" {
			return rec[k]
		}
	}
	return ""
}

func queueRecMatches(rec queueStateRec, item, file, name string) bool {
	if item != "" && rec["item"] != "" && rec["item"] == item {
		return true
	}
	if file != "" {
		if rec["file"] != "" && rec["file"] == file {
			return true
		}
		// DownloadQueue/DiscWorker records store the archive/pack filename in title.
		if rec["title"] != "" && (strings.EqualFold(rec["title"], file) || strings.EqualFold(baseNameOf(rec["title"]), baseNameOf(file))) {
			return true
		}
	}
	if name != "" {
		lowName := strings.ToLower(name)
		if strings.EqualFold(rec["name"], name) || strings.EqualFold(rec["game"], name) ||
			strings.EqualFold(rec["title"], name) || strings.Contains(strings.ToLower(rec["title"]), lowName) {
			return true
		}
	}
	return false
}

func containsAnySub(s string, subs ...string) bool {
	for _, sub := range subs {
		if strings.Contains(s, sub) {
			return true
		}
	}
	return false
}

func specificQueueTextHint(low string) string {
	switch {
	case containsAnySub(low, "refused the keys", "keys rejected", "access key", "401", "403"):
		return "keys"
	case containsAnySub(low, "not enough space", "drive filled", "drive may be full", "filled up"):
		return "no_space"
	case containsAnySub(low, "not a zip", "damaged", "crc", "can't unpack", "cannot unpack",
		"version of the game", "no default.xex", "too long for the drive", "name too long") ||
		(strings.Contains(low, "method") && strings.Contains(low, "unpack")):
		return "archive"
	case containsAnySub(low, "429", "too many requests", "rate limited"):
		return "rate_limit"
	case containsAnySub(low, "404", "page not found"):
		return "http404"
	case containsAnySub(low, "timed out", "timeout", "failed to resolve", "network", "didn't come back", "cut off", "carry on"):
		return "network"
	default:
		return ""
	}
}

func computeQueueHint(outcome int, resultText, detailText string, logLines []string) string {
	recText := strings.ToLower(resultText + " " + detailText)
	// The primary record's own outcome and verdict win over unrelated errors from
	// other jobs in the global DebugInfo tail; otherwise combine with log_lines.
	if outcome == 5 {
		return "keys"
	}
	if outcome == 6 && specificQueueTextHint(recText) != "keys" {
		return "no_space"
	}
	if p := specificQueueTextHint(recText); p != "" {
		return p
	}
	full := recText + " " + strings.ToLower(strings.Join(logLines, "\n"))
	if p := specificQueueTextHint(full); p != "" {
		return p
	}
	switch outcome {
	case 2:
		return "already_installed"
	case 3:
		return "partial"
	case 4:
		return "failed_generic"
	default:
		return "none"
	}
}

func isQueueLogRelevant(low string) bool {
	if strings.Contains(low, "[zip]") && strings.Contains(low, "unpacked") {
		return false
	}
	if containsAnySub(low, "error", "failed", "fail", "couldn't", "could not",
		"not enough space", "filled up", "too many requests", "page not found", "status 4", "status 5",
		"[7z]", "can't unpack") {
		return true
	}
	if strings.Contains(low, "[zip]") {
		return true
	}
	if strings.Contains(low, "[queue]") && strings.Contains(low, "finished") {
		return true
	}
	return strings.Contains(low, "unpacking") && (strings.Contains(low, "result") || strings.Contains(low, "stopped"))
}

func sanitizeLogLine(s string) string {
	s = strings.ReplaceAll(s, "\r", "")
	s = strings.TrimSpace(s)
	r := []rune(s)
	if len(r) > 240 {
		s = string(r[:240])
	}
	return s
}

func selectQueueLogLines(tail []byte, fromOffset bool, name, file string) []string {
	out := []string{}
	text := decodeLibraryText(string(tail))
	rawLines := strings.Split(text, "\n")
	if fromOffset && len(rawLines) > 0 {
		rawLines = rawLines[1:] // first line may be cut mid-line by REST
	}

	type lineRec struct {
		clean     string
		low       string
		relevant  bool
		jobHit    bool
		skipNoise bool
	}
	needles := []string{}
	for _, n := range []string{name, file, baseNameOf(file)} {
		n = strings.ToLower(strings.TrimSpace(n))
		if len(n) >= 3 {
			dup := false
			for _, ex := range needles {
				if ex == n {
					dup = true
				}
			}
			if !dup {
				needles = append(needles, n)
			}
		}
	}

	lines := []lineRec{}
	for _, raw := range rawLines {
		clean := sanitizeLogLine(raw)
		if clean == "" {
			continue
		}
		low := strings.ToLower(clean)
		lr := lineRec{clean: clean, low: low, relevant: isQueueLogRelevant(low)}
		lr.skipNoise = strings.Contains(low, "[zip]") && strings.Contains(low, "unpacked") && !strings.Contains(low, "error") && !strings.Contains(low, "fail")
		if len(needles) > 0 && !lr.skipNoise {
			for _, n := range needles {
				if strings.Contains(low, n) {
					lr.jobHit = true
					break
				}
			}
		}
		lines = append(lines, lr)
	}

	picked := make([]bool, len(lines))
	// Up to 10 newest job-mentioning lines, kept in chronological order.
	jobIdx := []int{}
	for i, lr := range lines {
		if lr.jobHit {
			jobIdx = append(jobIdx, i)
		}
	}
	if len(jobIdx) > 10 {
		jobIdx = jobIdx[len(jobIdx)-10:]
	}
	for _, i := range jobIdx {
		picked[i] = true
		out = append(out, lines[i].clean)
	}

	// Fill remaining slots with the newest relevant lines (chronological tail).
	rest := []string{}
	for i := len(lines) - 1; i >= 0 && len(out)+len(rest) < 30; i-- {
		if picked[i] || !lines[i].relevant {
			continue
		}
		rest = append(rest, lines[i].clean)
	}
	for i := len(rest) - 1; i >= 0; i-- {
		out = append(out, rest[i])
	}
	if len(out) > 30 {
		out = out[:30]
	}
	return out
}

func computeQueueDiagnosis(f *ftpClient, item, file, name string) dashQueueDiagReply {
	reply := dashQueueDiagReply{
		OK:          true,
		XboxRecords: []dashQueueDiagRecord{},
		LogLines:    []string{},
	}
	fails := []queueStateRec{}
	for _, p := range []string{"/Game/QueuedInstalls.txt", "/Game/QueuedDownloads.txt", "/Game/FinishedDiscInstalls.txt"} {
		data, err := f.download(p, queueStateMaxBytes)
		if err != nil {
			continue // 550 missing or unreadable file: other sources still reported
		}
		for _, rec := range parseQueueStateRecords(data) {
			if isQueueFailureOutcome(queueRecOutcome(rec)) {
				fails = append(fails, rec)
			}
		}
	}

	primaryIdx := -1
	matchedIdx := []int{}
	for i, rec := range fails {
		if queueRecMatches(rec, item, file, name) {
			matchedIdx = append(matchedIdx, i)
			if primaryIdx < 0 {
				primaryIdx = i
			}
		}
	}

	// Primary failure first, then other matches, then newest other failures (end of file).
	orderIdx := []int{}
	if primaryIdx >= 0 {
		orderIdx = append(orderIdx, primaryIdx)
	}
	for _, i := range matchedIdx {
		if i != primaryIdx {
			orderIdx = append(orderIdx, i)
		}
	}
	for i := len(fails) - 1; i >= 0; i-- {
		orderIdx = append(orderIdx, i)
	}
	usedIdx := map[int]bool{}
	seenSig := map[string]bool{}
	for _, i := range orderIdx {
		if len(reply.XboxRecords) >= 8 {
			break
		}
		if usedIdx[i] {
			continue
		}
		usedIdx[i] = true
		rec := fails[i]
		outcome := queueRecOutcome(rec)
		dispName := queueRecBestName(rec)
		result, detail := rec["result"], rec["detail"]
		sig := fmt.Sprintf("%s\x00%s\x00%d\x00%s\x00%s", rec["done"], dispName, outcome, result, detail)
		if seenSig[sig] {
			continue
		}
		seenSig[sig] = true
		reply.XboxRecords = append(reply.XboxRecords, dashQueueDiagRecord{
			Name: dispName, Kind: rec["done"], Outcome: outcome, Result: result, Detail: detail,
		})
	}
	if primaryIdx >= 0 {
		pr := fails[primaryIdx]
		reply.Outcome = queueRecOutcome(pr)
		reply.ResultText = pr["result"]
		reply.DetailText = pr["detail"]
	}

	logSize := f.sizeOf("/Game/DebugInfo.txt")
	if tail, err := f.downloadTail("/Game/DebugInfo.txt", queueLogTailBytes); err == nil {
		fromOffset := logSize > queueLogTailBytes
		reply.LogLines = selectQueueLogLines(tail, fromOffset, name, file)
	}
	reply.Hint = computeQueueHint(reply.Outcome, reply.ResultText, reply.DetailText, reply.LogLines)
	reply.Found = reply.Hint != "none"
	return reply
}

// --- route registration ---

type dashDiagService struct {
	mu       sync.Mutex
	cachedAt time.Time
	cached   dashLibDiagReply
}

func registerDashDiagRoutes(mux *http.ServeMux, auth dashAuth, fb *ftpBridge, gs *dashGamesStore) {
	svc := &dashDiagService{}
	mux.HandleFunc("/api/dash/library/diagnose", dashGuard(auth, http.MethodGet, func(w http.ResponseWriter, r *http.Request) {
		refresh := r.URL.Query().Get("refresh") == "1"
		if !refresh {
			svc.mu.Lock()
			fresh := time.Since(svc.cachedAt) < 20*time.Second && svc.cached.OK
			cached := svc.cached
			svc.mu.Unlock()
			if fresh {
				writeDashJSON(w, http.StatusOK, cached)
				return
			}
		}
		f, err := fb.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		rep := computeLibraryDiagnosis(f, gs)
		f.close()
		svc.mu.Lock()
		svc.cachedAt = time.Now()
		svc.cached = rep
		svc.mu.Unlock()
		writeDashJSON(w, http.StatusOK, rep)
	}))

	mux.HandleFunc("/api/dash/queue/diagnose", dashGuard(auth, http.MethodGet, func(w http.ResponseWriter, r *http.Request) {
		vals := r.URL.Query()
		f, err := fb.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		rep := computeQueueDiagnosis(f, vals.Get("item"), vals.Get("file"), vals.Get("name"))
		writeDashJSON(w, http.StatusOK, rep)
	}))
}
