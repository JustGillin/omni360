package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path"
	"path/filepath"
	"strings"
	"testing"
	"unicode/utf8"
)

func testFTPMkdir(fake *fakeFTPServer, dir string) {
	dir = cleanFakePath(dir)
	fake.mu.Lock()
	defer fake.mu.Unlock()
	for cur := dir; cur != "" && cur != "/" && cur != "."; cur = ftpParent(cur) {
		fake.dirs[cur] = true
	}
	fake.dirs["/"] = true
}

func testFTPPut(fake *fakeFTPServer, p string, data []byte) {
	p = cleanFakePath(p)
	testFTPMkdir(fake, path.Dir(p))
	fake.mu.Lock()
	fake.files[p] = append([]byte(nil), data...)
	fake.mu.Unlock()
}

func testFTPGet(fake *fakeFTPServer, p string) ([]byte, bool) {
	fake.mu.Lock()
	defer fake.mu.Unlock()
	b, ok := fake.files[cleanFakePath(p)]
	return append([]byte(nil), b...), ok
}

func testDoDash(mux http.Handler, method, target, body string) (int, []byte) {
	sep := "?"
	if strings.Contains(target, "?") {
		sep = "&"
	}
	var rd *strings.Reader
	if body == "" {
		rd = strings.NewReader("")
	} else {
		rd = strings.NewReader(body)
	}
	req := httptest.NewRequest(method, target+sep+"k=dtok", rd)
	if body != "" {
		req.Header.Set("Content-Type", "application/json")
	}
	rec := httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	return rec.Code, rec.Body.Bytes()
}

func testDecodeJSON(t *testing.T, b []byte, v any) {
	t.Helper()
	if err := json.Unmarshal(b, v); err != nil {
		t.Fatalf("decode %s: %v", string(b), err)
	}
}

func testDashErrCode(t *testing.T, b []byte) string {
	t.Helper()
	var m map[string]any
	testDecodeJSON(t, b, &m)
	s, _ := m["code"].(string)
	return s
}

func testFTPBridgeFor(fake *fakeFTPServer) *ftpBridge {
	return &ftpBridge{cfg: dashFTPConfig{Host: "127.0.0.1", Port: fake.port(), User: "xboxftp", Pass: "xboxftp"}}
}

func marksTestStack(t *testing.T, fake *fakeFTPServer, dataDir string, titleFn func() string) (*http.ServeMux, *ftpBridge, *dashGamesStore) {
	t.Helper()
	mux := http.NewServeMux()
	fb := testFTPBridgeFor(fake)
	gs := newDashGamesStore()
	gs.setDataDir(dataDir)
	registerDashGames(mux, fixedDashAuth("dtok"), fb, gs)
	registerDashMarksRoutes(mux, fixedDashAuth("dtok"), fb, gs, dataDir, titleFn)
	return mux, fb, gs
}

func testGamesList(t *testing.T, mux http.Handler, refresh bool) ([]dashGame, []byte) {
	t.Helper()
	target := "/api/dash/games"
	if refresh {
		target += "?refresh=1"
	}
	code, body := testDoDash(mux, http.MethodGet, target, "")
	if code != http.StatusOK {
		t.Fatalf("games status %d body %s", code, body)
	}
	var rep struct {
		OK    bool       `json:"ok"`
		Games []dashGame `json:"games"`
	}
	testDecodeJSON(t, body, &rep)
	return rep.Games, body
}

func testMarksUpdate(t *testing.T, mux http.Handler, payload string) (int, []byte) {
	t.Helper()
	return testDoDash(mux, http.MethodPost, "/api/dash/marks/update", payload)
}

func TestGameMarksFormatCopyNameAndLists(t *testing.T) {
	raw := []byte("\xEF\xBB\xBF" +
		"lists\t00000005\t-\n" +
		"lists\t00000009\t-\r\n" +
		"fav\t4d5307e6\tHalo 3\n" +
		"fav\t4D5307E6\tHalo 3\r\n" +
		"net\t00000001\tHdd1:\\Apps\\NetApp\r\n" +
		"futureTag\t00ABCDEF\tKeep\tEverything\tHere\n" +
		"name\t00000001\tOnlyThree\n" +
		"badline\n")
	doc := parseGameMarks(raw)
	if doc.nextCollection != 9 {
		t.Fatalf("nextCollection = %d, want last lists line 9", doc.nextCollection)
	}
	out := doc.serialize()
	if !bytes.HasPrefix(out, []byte("lists\t00000009\t-\r\n")) {
		t.Fatalf("serialized head = %q", out[:min(len(out), 40)])
	}
	if bytes.HasPrefix(out, []byte{0xEF, 0xBB, 0xBF}) {
		t.Fatal("BOM written")
	}
	if bytes.Count(out, []byte("\n")) != bytes.Count(out, []byte("\r\n")) {
		t.Fatalf("non-CRLF newline in output: %q", out)
	}
	if bytes.Count(out, []byte("lists\t")) != 1 {
		t.Fatalf("lists line count wrong: %q", out)
	}
	for _, want := range []string{
		"fav\t4d5307e6\tHalo 3\r\n",
		"net\t00000001\tHdd1:\\Apps\\NetApp\r\n",
		"futureTag\t00ABCDEF\tKeep\tEverything\tHere\r\n",
		"name\t00000001\tOnlyThree\r\n",
	} {
		if !bytes.Contains(out, []byte(want)) {
			t.Errorf("missing preserved line %q in %q", want, out)
		}
	}

	// nextCollection == 1 (and lists 0 normalized to 1) omits lists line like SaveGameMarks.
	d1 := parseGameMarks([]byte("lists\t00000000\t-\r\nlist\t00000003\tCo-op\r\nin\t0000000A\tGame\t00000003\r\n"))
	if d1.nextCollection != 1 {
		t.Fatalf("lists 0 next = %d, want 1", d1.nextCollection)
	}
	if strings.Contains(string(d1.serialize()), "lists\t") {
		t.Fatal("lists emitted for nextCollection 1")
	}

	// Shown field with extra tab: CopyName turns it into a space (SplitN at 3 tabs).
	d2 := parseGameMarks([]byte("name\t0000000A\tOrig\tNew\tPart\r\n"))
	if got, ok := d2.findText("name", 0xA, "Orig"); !ok || got != "New Part" {
		t.Fatalf("name field[3] CopyName = %q %v, want New Part", got, ok)
	}

	long := strings.Repeat("a", 300) + "\t\r\n"
	cn := copyName(long)
	if len(cn) != 255 || strings.ContainsAny(cn, "\t\r\n") {
		t.Fatalf("copyName len %d or controls left", len(cn))
	}
	tabs := copyName("a\tb\rc\nd")
	if tabs != "a b c d" {
		t.Fatalf("copyName tabs = %q", tabs)
	}
	if got := copyName("abc\x00def"); got != "abc" {
		t.Fatalf("copyName NUL = %q", got)
	}
	// Multi-byte cut to <=255 on rune boundary for user text.
	sr := sanitizeRenameText(strings.Repeat("é", 200))
	if len(sr) > 255 || len(sr) == 0 || !utf8.ValidString(sr) {
		t.Fatalf("sanitizeRenameText len %d valid %v", len(sr), utf8.ValidString(sr))
	}
	sc := sanitizeCollectionName(strings.Repeat("é", 50))
	if len(sc) > 40 || len(sc) == 0 || !utf8.ValidString(sc) {
		t.Fatalf("sanitizeCollectionName len %d valid %v", len(sc), utf8.ValidString(sc))
	}
	if strtoulHex("0000000aZZ") != 10 || strtoulHex("0x10") != 16 || strtoulHex("junk") != 0 {
		t.Fatal("strtoulHex parsing mismatch")
	}
}

func TestDashMarksFavHideRenameGamesAndRawKeys(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Halo 3", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg.live`},
		// Synthetic IndieGameKey titleID differs from folder TID: marks must use r.titleID.
		{titleID: 0xED0D53E1, contentType: 0x00000002, name: "Indie Gem", pkgPath: `Hdd1:\Content\0000000000000000\584E07D2\00000002\indiepkg`, folder: false},
		// Latin-1 raw display name: key uses raw bytes, orig_name uses decoded text.
		{titleID: 0x11223344, contentType: 0x00007000, name: "Caf\xe9 Game", pkgPath: `Hdd1:\Games\CafeGame`, folder: true},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)

	dir := t.TempDir()
	mux, _, _ := marksTestStack(t, fake, dir, nil)

	// Missing GameMarks.txt is normal: zero marks, no error.
	games, _ := testGamesList(t, mux, true)
	if len(games) != 3 {
		t.Fatalf("games count %d", len(games))
	}
	for _, g := range games {
		if g.Fav || g.Hidden || g.LaunchFile != "" || g.OrigName == "" {
			t.Fatalf("unexpected initial marks fields: %+v", g)
		}
	}
	idxOf := func(name string) int {
		for _, g := range games {
			if g.Name == name || g.OrigName == name {
				return g.Idx
			}
		}
		t.Fatalf("game %q not found in %+v", name, games)
		return -1
	}

	haloIdx := idxOf("Halo 3")
	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, haloIdx))
	if code != http.StatusOK || !strings.Contains(string(body), `"ok":true`) || !strings.Contains(string(body), `"dirty":true`) || !strings.Contains(string(body), `"cid":""`) {
		t.Fatalf("fav update status %d body %s", code, body)
	}
	// Immediate /api/dash/games without Library.cache re-download and without refresh.
	fake.mu.Lock()
	delete(fake.files, "/Game/Library.cache")
	fake.mu.Unlock()
	gamesNow, _ := testGamesList(t, mux, false)
	foundFav := false
	for _, g := range gamesNow {
		if g.TitleID == "4D5307E6" && g.Fav && !g.Hidden && g.OrigName == "Halo 3" {
			foundFav = true
		}
	}
	if !foundFav {
		t.Fatalf("fav not reflected immediately: %+v", gamesNow)
	}

	// Duplicate pre-existing fav lines on console are collapsed to one canonical line.
	dupMarks := "fav\t4d5307e6\tHalo 3\r\nfav\t4D5307E6\tHalo 3\r\nfav\t4D5307E6\tHalo 3\r\n"
	testFTPPut(fake, "/Game/GameMarks.txt", []byte(dupMarks))
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, haloIdx))
	if code != http.StatusOK {
		t.Fatalf("dedup fav status %d body %s", code, body)
	}
	onDisk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if strings.Count(string(onDisk), "fav\t") != 1 {
		t.Fatalf("fav count = %d in %q", strings.Count(string(onDisk), "fav\t"), onDisk)
	}

	// Hide keeps game in /api/dash/games and sets hidden=true.
	code, _ = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"hide","on":true}`, haloIdx))
	if code != http.StatusOK {
		t.Fatalf("hide status %d", code)
	}
	gamesAfterHide, _ := testGamesList(t, mux, false)
	sawHidden := false
	for _, g := range gamesAfterHide {
		if g.TitleID == "4D5307E6" {
			sawHidden = g.Hidden && g.Fav
		}
	}
	if !sawHidden || len(gamesAfterHide) != 3 {
		t.Fatalf("hidden game missing or flags wrong: %+v", gamesAfterHide)
	}

	// Rename set, sanitize and clear (empty and equal to original).
	code, _ = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"rename","text":"  Halo\tCustom Edition  ","on":true}`, haloIdx))
	if code != http.StatusOK {
		t.Fatalf("rename status %d", code)
	}
	gamesRen, _ := testGamesList(t, mux, false)
	for _, g := range gamesRen {
		if g.TitleID == "4D5307E6" {
			if g.Name != "Halo Custom Edition" || g.OrigName != "Halo 3" {
				t.Fatalf("renamed game fields = %+v", g)
			}
		}
	}
	code, _ = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"rename","text":"Halo 3"}`, haloIdx))
	if code != http.StatusOK {
		t.Fatalf("rename clear status %d", code)
	}
	gamesCleared, _ := testGamesList(t, mux, false)
	for _, g := range gamesCleared {
		if g.TitleID == "4D5307E6" && (g.Name != "Halo 3" || g.OrigName != "Halo 3") {
			t.Fatalf("rename not cleared: %+v", g)
		}
	}

	// Indie synthetic TitleID is used, never folder name 584E07D2.
	indieIdx := idxOf("Indie Gem")
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, indieIdx))
	if code != http.StatusOK {
		t.Fatalf("indie fav status %d body %s", code, body)
	}
	onDisk, _ = testFTPGet(fake, "/Game/GameMarks.txt")
	if !bytes.Contains(onDisk, []byte("fav\tED0D53E1\tIndie Gem\r\n")) || bytes.Contains(onDisk, []byte("fav\t584E07D2")) {
		t.Fatalf("indie key wrong: %q", onDisk)
	}

	// Latin-1 raw key bytes written raw into GameMarks and matched back on games.
	cafeIdx := idxOf("Café Game")
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, cafeIdx))
	if code != http.StatusOK {
		t.Fatalf("latin1 fav status %d body %s", code, body)
	}
	onDisk, _ = testFTPGet(fake, "/Game/GameMarks.txt")
	wantRawLine := []byte("fav\t11223344\tCaf\xe9 Game\r\n")
	if !bytes.Contains(onDisk, wantRawLine) {
		t.Fatalf("latin1 raw key bytes missing: %q", onDisk)
	}
	testFTPPut(fake, "/Game/Library.cache", cache)
	gamesL, _ := testGamesList(t, mux, true)
	cafeFav := false
	for _, g := range gamesL {
		if g.TitleID == "11223344" && g.Fav {
			cafeFav = true
		}
	}
	if !cafeFav {
		t.Fatalf("latin1 raw key fav not matched on reload: %+v", gamesL)
	}

	// GET /api/dash/marks contract: non-null arrays, dirty true.
	mrCode, mrBody := testDoDash(mux, http.MethodGet, "/api/dash/marks", "")
	if mrCode != http.StatusOK || !strings.Contains(string(mrBody), `"ok":true`) || !strings.Contains(string(mrBody), `"dirty":true`) {
		t.Fatalf("marks get status %d body %s", mrCode, mrBody)
	}
	var mr struct {
		OK          bool                 `json:"ok"`
		Dirty       bool                 `json:"dirty"`
		Collections []dashMarkCollection `json:"collections"`
		Members     []dashMarkMember     `json:"members"`
	}
	testDecodeJSON(t, mrBody, &mr)
	if mr.Collections == nil || mr.Members == nil || !mr.Dirty {
		t.Fatalf("marks reply slices/dirty = %+v", mr)
	}
	if !strings.Contains(string(mrBody), `"collections":[]`) {
		t.Fatalf("collections encoded null: %s", mrBody)
	}

	// dirty survives helper/store restart via marks_dirty.json.
	gs2 := newDashGamesStore()
	gs2.setDataDir(dir)
	gs2.mu.Lock()
	dirtyPersisted := gs2.marksDirty
	gs2.mu.Unlock()
	if !dirtyPersisted {
		t.Fatal("dirty flag not persisted in dataDir")
	}

	// Auth and method guards.
	rec := httptest.NewRecorder()
	mux.ServeHTTP(rec, httptest.NewRequest(http.MethodGet, "/api/dash/marks", nil))
	if rec.Code != http.StatusUnauthorized {
		t.Fatalf("unauth marks status %d", rec.Code)
	}
	if code, b := testDoDash(mux, http.MethodGet, "/api/dash/marks/update", ""); code != http.StatusMethodNotAllowed {
		t.Fatalf("GET update status %d body %s", code, b)
	}
	if code, b := testDoDash(mux, http.MethodPost, "/api/dash/marks", "{}"); code != http.StatusMethodNotAllowed {
		t.Fatalf("POST marks status %d body %s", code, b)
	}
}

func TestDashMarksLaunchAndErrors(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x55530837, contentType: 0x000D0000, name: "Port Game", pkgPath: `Hdd1:\Games\PortName`, folder: true},
		{titleID: 0x4D5307E6, contentType: 0x00007000, name: "Package Game", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\00007000\pkg`},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)
	testFTPPut(fake, `/Hdd1/Games/PortName/Game.XEX`, []byte("MZxex"))
	testFTPPut(fake, `/Hdd1/Games/PortName/default.xex`, []byte("MZdef"))
	testFTPMkdir(fake, `/Hdd1/Games/PortName/Sub.xex`)

	mux, _, _ := marksTestStack(t, fake, t.TempDir(), nil)
	games, _ := testGamesList(t, mux, true)
	folderIdx, pkgIdx := -1, -1
	for _, g := range games {
		if g.Folder {
			folderIdx = g.Idx
		} else {
			pkgIdx = g.Idx
		}
	}
	if folderIdx < 0 || pkgIdx < 0 {
		t.Fatalf("indices folder %d pkg %d", folderIdx, pkgIdx)
	}

	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"launch","text":"game.xex","on":true}`, folderIdx))
	if code != http.StatusOK {
		t.Fatalf("launch set status %d body %s", code, body)
	}
	disk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	wantExe := "exe\t55530837\tHdd1:\\Games\\PortName\tGame.XEX\r\n"
	if !strings.Contains(string(disk), wantExe) {
		t.Fatalf("exe line = %q, want substring %q", disk, wantExe)
	}
	gamesNow, _ := testGamesList(t, mux, false)
	for _, g := range gamesNow {
		if g.Idx == folderIdx && g.LaunchFile != "Game.XEX" {
			t.Fatalf("launch_file in games = %+v", g)
		}
	}

	beforeBad, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	for _, bad := range []string{
		`{"idx":%d,"kind":"launch","text":"missing.xex"}`,
		`{"idx":%d,"kind":"launch","text":"Sub.xex"}`,
		`{"idx":%d,"kind":"launch","text":"a/b.xex"}`,
		`{"idx":%d,"kind":"launch","text":"a\\b.xex"}`,
		`{"idx":%d,"kind":"launch","text":"notes.txt"}`,
		`{"idx":%d,"kind":"launch","text":"bad\nname.xex"}`,
	} {
		payload := fmt.Sprintf(bad, folderIdx)
		code, body = testMarksUpdate(t, mux, payload)
		if code != http.StatusBadRequest || testDashErrCode(t, body) != "bad_file" {
			t.Fatalf("launch bad payload %s -> status %d code %s", payload, code, testDashErrCode(t, body))
		}
	}
	afterBad, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if !bytes.Equal(beforeBad, afterBad) {
		t.Fatal("bad launch attempt modified GameMarks.txt")
	}

	// Launch on non-folder game -> not_folder_game.
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"launch","text":"default.xex"}`, pkgIdx))
	if code != http.StatusBadRequest || testDashErrCode(t, body) != "not_folder_game" {
		t.Fatalf("non-folder launch status %d code %s", code, testDashErrCode(t, body))
	}

	// Clear via default.xex and via empty string.
	for _, clearText := range []string{"default.xex", ""} {
		testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"launch","text":%q}`, folderIdx, "game.xex"))
		code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"launch","text":%q}`, folderIdx, clearText))
		if code != http.StatusOK {
			t.Fatalf("launch clear status %d body %s", code, body)
		}
		disk, _ = testFTPGet(fake, "/Game/GameMarks.txt")
		if strings.Contains(string(disk), "exe\t55530837") {
			t.Fatalf("exe mark not cleared: %q", disk)
		}
	}

	// bad_idx.
	for _, badIdx := range []int{-1, 999} {
		code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, badIdx))
		if code != http.StatusBadRequest || testDashErrCode(t, body) != "bad_idx" {
			t.Fatalf("bad idx %d status %d code %s", badIdx, code, testDashErrCode(t, body))
		}
	}
}

func TestDashMarksCollectionsLifecycle(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Alpha", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\a`},
		{titleID: 0x4D5307E7, contentType: 0x000D0000, name: "Beta", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E7\000D0000\b`},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)
	initial := "lists\t00000006\t-\r\nlist\t00000005\tExisting\r\n"
	testFTPPut(fake, "/Game/GameMarks.txt", []byte(initial))

	mux, _, _ := marksTestStack(t, fake, t.TempDir(), nil)
	games, _ := testGamesList(t, mux, true)
	idxA, idxB := games[0].Idx, games[1].Idx

	// Create "Racing" -> ID 6, nextCollection becomes 7.
	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","text":"Racing","on":true,"cid":""}`, idxA))
	if code != http.StatusOK {
		t.Fatalf("create col status %d body %s", code, body)
	}
	var upRep struct {
		OK    bool   `json:"ok"`
		Dirty bool   `json:"dirty"`
		CID   string `json:"cid"`
	}
	testDecodeJSON(t, body, &upRep)
	if upRep.CID != "00000006" {
		t.Fatalf("new cid = %q, want 00000006", upRep.CID)
	}
	disk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if !strings.HasPrefix(string(disk), "lists\t00000007\t-\r\n") {
		t.Fatalf("lists header not first/next id wrong: %q", disk)
	}

	// Same name case-insensitively reuses ID 6 on second game without new list line.
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","text":"racing","on":true,"cid":""}`, idxB))
	testDecodeJSON(t, body, &upRep)
	if code != http.StatusOK || upRep.CID != "00000006" {
		t.Fatalf("reuse col status %d body %s", code, body)
	}
	disk, _ = testFTPGet(fake, "/Game/GameMarks.txt")
	// 2 total list lines: Existing + Racing (no third).
	if strings.Count(string(disk), "list\t") != 2 {
		t.Fatalf("list count = %d, want 2: %q", strings.Count(string(disk), "list\t"), disk)
	}

	// GET marks returns collection and member rows with hex8 uppercase IDs.
	mrCode, mrBody := testDoDash(mux, http.MethodGet, "/api/dash/marks", "")
	if mrCode != http.StatusOK {
		t.Fatalf("marks get %d", mrCode)
	}
	var marksRep struct {
		Collections []dashMarkCollection `json:"collections"`
		Members     []dashMarkMember     `json:"members"`
	}
	testDecodeJSON(t, mrBody, &marksRep)
	if len(marksRep.Collections) != 2 || len(marksRep.Members) != 2 {
		t.Fatalf("collections/members = %+v", marksRep)
	}

	// Toggle off by cid and back on; repeated on is idempotent (no dup in lines).
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","cid":"00000006","on":false}`, idxA))
	testDecodeJSON(t, body, &upRep)
	if code != http.StatusOK || upRep.CID != "00000006" {
		t.Fatalf("col off status %d body %s", code, body)
	}
	for i := 0; i < 2; i++ {
		testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","cid":"00000006","on":true}`, idxA))
	}
	disk, _ = testFTPGet(fake, "/Game/GameMarks.txt")
	var inCount int
	for _, ln := range strings.Split(string(disk), "\r\n") {
		if strings.HasPrefix(ln, "in\t") && strings.HasSuffix(ln, "\t00000006") {
			inCount++
		}
	}
	if inCount != 2 {
		t.Fatalf("in lines for 00000006 = %d, want 2 (one per game): %q", inCount, disk)
	}

	// Errors: bad_collection, bad_name.
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","cid":"00000099","on":true}`, idxA))
	if code != http.StatusBadRequest || testDashErrCode(t, body) != "bad_collection" {
		t.Fatalf("unknown cid status %d code %s", code, testDashErrCode(t, body))
	}
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","cid":"nothex","on":true}`, idxA))
	if code != http.StatusBadRequest || testDashErrCode(t, body) != "bad_collection" {
		t.Fatalf("nonhex cid status %d code %s", code, testDashErrCode(t, body))
	}
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","text":"   ","on":true}`, idxA))
	if code != http.StatusBadRequest || testDashErrCode(t, body) != "bad_name" {
		t.Fatalf("empty name status %d code %s", code, testDashErrCode(t, body))
	}

	// Fill to 32 collections -> collections_full; same-name reuse still allowed.
	var b strings.Builder
	b.WriteString("lists\t00000021\t-\r\n")
	for i := 1; i <= 32; i++ {
		fmt.Fprintf(&b, "list\t%08X\tCol %d\r\n", i, i)
	}
	testFTPPut(fake, "/Game/GameMarks.txt", []byte(b.String()))
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","text":"Overflow","on":true}`, idxA))
	if code != http.StatusBadRequest || testDashErrCode(t, body) != "collections_full" {
		t.Fatalf("32 full status %d code %s", code, testDashErrCode(t, body))
	}
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"collection","text":"col 1","on":true}`, idxA))
	if code != http.StatusOK {
		t.Fatalf("reuse at 32 status %d body %s", code, body)
	}
}

func TestDashMarksBackupsFreshDownloadAndAbort(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Halo", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg`},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)
	orig := []byte("fav\t00000001\tFirst\nnet\t00000001\tHdd1:\\Apps\\Tool\r\n")
	testFTPPut(fake, "/Game/GameMarks.txt", orig)

	dataDir := t.TempDir()
	// Pre-populate 25 old PC backups to exercise pruning past 20.
	bdir := filepath.Join(dataDir, "game_marks_backups")
	_ = os.MkdirAll(bdir, 0o755)
	for i := 0; i < 25; i++ {
		_ = os.WriteFile(filepath.Join(bdir, fmt.Sprintf("GameMarks-20000101-0000%02d.txt", i)), []byte("old"), 0o600)
	}

	mux, _, _ := marksTestStack(t, fake, dataDir, nil)
	games, _ := testGamesList(t, mux, true)
	idx := games[0].Idx

	// Simulate a TV edit made after helper cached games/marks: fresh update must keep it.
	tvEdited := append([]byte(nil), orig...)
	tvEdited = append(tvEdited, []byte("fav\t0000000B\tAdded On TV\r\n")...)
	testFTPPut(fake, "/Game/GameMarks.txt", tvEdited)

	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, idx))
	if code != http.StatusOK {
		t.Fatalf("update status %d body %s", code, body)
	}
	bak, ok := testFTPGet(fake, "/Game/GameMarks.txt.bak")
	if !ok || !bytes.Equal(bak, tvEdited) {
		t.Fatalf("console .bak mismatch: %q (exists %v)", bak, ok)
	}
	newDisk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if !bytes.Contains(newDisk, []byte("fav\t0000000B\tAdded On TV\r\n")) || !bytes.Contains(newDisk, []byte("fav\t4D5307E6\tHalo\r\n")) {
		t.Fatalf("fresh download edit lost: %q", newDisk)
	}
	entries, err := os.ReadDir(bdir)
	if err != nil {
		t.Fatal(err)
	}
	var newestContent [][]byte
	countTxt := 0
	for _, e := range entries {
		if strings.HasPrefix(e.Name(), "GameMarks-") && strings.HasSuffix(e.Name(), ".txt") {
			countTxt++
			b, _ := os.ReadFile(filepath.Join(bdir, e.Name()))
			if bytes.Equal(b, tvEdited) {
				newestContent = append(newestContent, b)
			}
		}
	}
	if countTxt != 20 {
		t.Fatalf("PC backups after prune = %d, want 20", countTxt)
	}
	if len(newestContent) != 1 {
		t.Fatalf("expected 1 PC backup of latest pre-write bytes, got %d", len(newestContent))
	}

	// Non-550 download error must abort without overwriting GameMarks.txt.
	beforeFail := newDisk
	fake.mu.Lock()
	fake.retrFail = map[string]int{"/Game/GameMarks.txt": 451}
	fake.mu.Unlock()
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":false}`, idx))
	if code == http.StatusOK {
		t.Fatalf("expected update failure on RETR 451, got 200: %s", body)
	}
	afterFail, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if !bytes.Equal(beforeFail, afterFail) {
		t.Fatal("GameMarks.txt overwritten after failed download")
	}
	bakAfterFail, _ := testFTPGet(fake, "/Game/GameMarks.txt.bak")
	if !bytes.Equal(bakAfterFail, tvEdited) {
		t.Fatal("console .bak overwritten on aborted download")
	}
	fake.mu.Lock()
	delete(fake.retrFail, "/Game/GameMarks.txt")
	fake.mu.Unlock()

	// Missing initial GameMarks.txt works without .bak and without error.
	fake.mu.Lock()
	delete(fake.files, "/Game/GameMarks.txt")
	delete(fake.files, "/Game/GameMarks.txt.bak")
	fake.mu.Unlock()
	code, body = testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"hide","on":true}`, idx))
	if code != http.StatusOK {
		t.Fatalf("missing initial GameMarks update status %d body %s", code, body)
	}
	if _, hasBak := testFTPGet(fake, "/Game/GameMarks.txt.bak"); hasBak {
		t.Fatal(".bak created when previous file did not exist")
	}
	fresh, ok := testFTPGet(fake, "/Game/GameMarks.txt")
	if !ok || !strings.Contains(string(fresh), "hide\t4D5307E6\tHalo\r\n") || !utf8.Valid(fresh) || bytes.HasPrefix(fresh, []byte{0xEF, 0xBB, 0xBF}) {
		t.Fatalf("fresh GameMarks content = %q", fresh)
	}
}

func TestDashMarksReloadSiteExecAndSafety(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Halo", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg`},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)
	testFTPPut(fake, `/Hdd1/Apps/Omni360/omni360.xex`, []byte("XEX2dashboard"))
	testFTPPut(fake, `/Hdd1/Games/minecraft.xex`, []byte("XEX2game"))
	testFTPPut(fake, "/Game/GameMarks.txt", []byte(""))

	// Dirty set first so reload can clear it.
	dataDir := t.TempDir()
	titleState := `\Device\Harddisk0\Partition1\apps\omni360\omni360.xex`
	mux, _, gs := marksTestStack(t, fake, dataDir, func() string { return titleState })

	games, _ := testGamesList(t, mux, true)
	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, games[0].Idx))
	if code != http.StatusOK {
		t.Fatalf("seed dirty update failed: %d %s", code, body)
	}

	// 1. Dashboard running -> SITE EXEC real /Hdd1 path, never /Game, reloaded true, dirty false.
	code, body = testDoDash(mux, http.MethodPost, "/api/dash/marks/reload", "{}")
	if code != http.StatusOK || !strings.Contains(string(body), `"reloaded":true`) || !strings.Contains(string(body), `"dirty":false`) {
		t.Fatalf("reload status %d body %s", code, body)
	}
	fake.mu.Lock()
	cmds := append([]string(nil), fake.siteCmds...)
	fake.mu.Unlock()
	if len(cmds) != 1 || !strings.HasPrefix(cmds[0], "SITE EXEC /Hdd1/") || !strings.HasSuffix(strings.ToLower(cmds[0]), ".xex") || strings.Contains(strings.ToLower(cmds[0]), "/game/") {
		t.Fatalf("siteCmds = %q", cmds)
	}
	gs.mu.Lock()
	dirtyAfter := gs.marksDirty
	gs.mu.Unlock()
	if dirtyAfter {
		t.Fatal("dirty still true after successful reload")
	}
	// Persisted dirty false too.
	b, _ := os.ReadFile(filepath.Join(dataDir, "marks_dirty.json"))
	if !strings.Contains(string(b), `"dirty":false`) {
		t.Fatalf("persisted dirty = %s", b)
	}

	// 2. Game running -> 409 reload_not_dashboard, ZERO SITE commands sent, dirty stays.
	titleState = `\Device\Harddisk0\Partition1\Games\minecraft.xex`
	testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":false}`, games[0].Idx))
	fake.mu.Lock()
	fake.siteCmds = nil
	fake.mu.Unlock()
	code, body = testDoDash(mux, http.MethodPost, "/api/dash/marks/reload", "{}")
	if code != http.StatusConflict || testDashErrCode(t, body) != "reload_not_dashboard" {
		t.Fatalf("game reload status %d body %s", code, body)
	}
	fake.mu.Lock()
	nCmds := len(fake.siteCmds)
	fake.mu.Unlock()
	if nCmds != 0 {
		t.Fatalf("SITE commands sent while game running: %d", nCmds)
	}
	gs.mu.Lock()
	dirtyStill := gs.marksDirty
	gs.mu.Unlock()
	if !dirtyStill {
		t.Fatal("dirty cleared on refused reload")
	}

	// 3. Non-200 SITE EXEC reply -> reload_failed and dirty stays true.
	titleState = `\Device\Harddisk0\Partition1\Apps\Omni360\Omni360.xex`
	fake.mu.Lock()
	fake.siteCode = 550
	fake.siteCmds = nil
	fake.mu.Unlock()
	code, body = testDoDash(mux, http.MethodPost, "/api/dash/marks/reload", "{}")
	if code != http.StatusBadGateway && code != http.StatusConflict {
		t.Fatalf("SITE 550 status %d body %s", code, body)
	}
	if testDashErrCode(t, body) != "reload_failed" {
		t.Fatalf("SITE 550 code = %s body %s", testDashErrCode(t, body), body)
	}
	fake.mu.Lock()
	fake.siteCode = 0
	fake.mu.Unlock()

	// 4. No XBDM to say which is running: a copy whose files aren't /Game's is
	// an old one, and isn't started.
	titleState = ""
	fake.mu.Lock()
	fake.siteCmds = nil
	fake.mu.Unlock()
	testFTPPut(fake, "/Hdd1/Apps/Omni360/GameMarks.txt", []byte("fav\t00000001\tAn older copy's\r\n"))
	code, body = testDoDash(mux, http.MethodPost, "/api/dash/marks/reload", "{}")
	if code != http.StatusNotFound {
		t.Fatalf("another copy's reload status %d body %s", code, body)
	}
	fake.mu.Lock()
	nCmds = len(fake.siteCmds)
	fake.mu.Unlock()
	if nCmds != 0 {
		t.Fatalf("SITE commands sent for another copy: %d", nCmds)
	}

	// 5. The same files as /Game: that's the one running, wherever it is.
	for _, name := range []string{"GameMarks.txt", "Library.cache"} {
		b, _ := testFTPGet(fake, "/Game/"+name)
		testFTPPut(fake, "/Usb0/Omni360/"+name, b)
	}
	testFTPPut(fake, "/Usb0/Omni360/Omni360.xex", []byte("XEX2dashboard"))
	code, body = testDoDash(mux, http.MethodPost, "/api/dash/marks/reload", "{}")
	if code != http.StatusOK || !strings.Contains(string(body), `"reloaded":true`) {
		t.Fatalf("empty title reload status %d body %s", code, body)
	}
	fake.mu.Lock()
	cmds = append([]string(nil), fake.siteCmds...)
	fake.mu.Unlock()
	if len(cmds) != 1 || cmds[0] != "SITE EXEC /Usb0/Omni360/Omni360.xex" {
		t.Fatalf("siteCmds = %q", cmds)
	}

	// 6. A phone that says which game it means can't change another one.
	code, body = testMarksUpdate(t, mux, `{"idx":0,"tid":"4D5307E6","kind":"fav","on":true}`)
	if code != http.StatusOK {
		t.Fatalf("matching title ID refused: %d %s", code, body)
	}
	code, body = testMarksUpdate(t, mux, `{"idx":0,"tid":"00000001","kind":"hide","on":true}`)
	if code != http.StatusConflict || testDashErrCode(t, body) != "list_changed" {
		t.Fatalf("another game's title ID: %d %s", code, body)
	}
}

func TestMarksPreservedNetAndUnknownAcrossHTTPUpdates(t *testing.T) {
	fake := newFakeFTPServer(t)
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Halo", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg`},
	})
	testFTPPut(fake, "/Game/Library.cache", cache)
	initMarks := "net\t00000000\tHdd1:\\Apps\\Browser\n" +
		"customTag\t00000002\tRaw Value\tkeep-me\n" +
		"list\t00000007\tFavourites\n" +
		"in\t0000004D\tOther Game\t00000007\n" +
		"fav\t00000099\tOther Game\r\n"
	testFTPPut(fake, "/Game/GameMarks.txt", []byte(initMarks))
	mux, _, _ := marksTestStack(t, fake, t.TempDir(), nil)
	games, _ := testGamesList(t, mux, true)

	testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"rename","text":"My Halo"}`, games[0].Idx))
	disk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	s := string(disk)
	for _, want := range []string{
		"net\t00000000\tHdd1:\\Apps\\Browser\r\n",
		"customTag\t00000002\tRaw Value\tkeep-me\r\n",
		"list\t00000007\tFavourites\r\n",
		"in\t0000004D\tOther Game\t00000007\r\n",
		"fav\t00000099\tOther Game\r\n",
	} {
		if !strings.Contains(s, want) {
			t.Fatalf("untouched line lost (%q):\n%s", want, s)
		}
	}
}

func TestRealCacheMarksKeySmoke(t *testing.T) {
	p := os.Getenv("REAL_CACHE_FILE")
	if p == "" {
		t.Skip("REAL_CACHE_FILE not set")
	}
	data, err := os.ReadFile(p)
	if err != nil {
		if os.IsNotExist(err) {
			t.Skipf("REAL_CACHE_FILE %s missing", p)
		}
		t.Fatal(err)
	}
	raw, err := parseLibraryCacheRaw(data)
	if err != nil || len(raw) == 0 {
		t.Skipf("cache not parseable/nonempty: %v", err)
	}
	// Never touch a real console: all FTP traffic goes to loopback fake server.
	fake := newFakeFTPServer(t)
	testFTPPut(fake, "/Game/Library.cache", data)
	mux, _, _ := marksTestStack(t, fake, t.TempDir(), nil)
	games, _ := testGamesList(t, mux, true)
	if len(games) == 0 {
		t.Fatal("expected parsed cache games")
	}
	g0 := games[0]
	code, body := testMarksUpdate(t, mux, fmt.Sprintf(`{"idx":%d,"kind":"fav","on":true}`, g0.Idx))
	if code != http.StatusOK {
		t.Fatalf("real cache fav update failed: %d %s", code, body)
	}
	disk, _ := testFTPGet(fake, "/Game/GameMarks.txt")
	if !bytes.Contains(disk, []byte("fav\t"+g0.TitleID+"\t")) {
		t.Fatalf("fav line not using Library.cache titleId %s: %q", g0.TitleID, disk)
	}
}
