package main

import (
	"bytes"
	"fmt"
	"net/http"
	"net/url"
	"strings"
	"testing"
	"time"
	"unicode/utf8"
)

func TestDownloadTailAndFakeREST(t *testing.T) {
	fake := newFakeFTPServer(t)
	full := make([]byte, 200000)
	for i := range full {
		full[i] = byte('A' + (i % 23))
	}
	testFTPPut(fake, "/Game/DebugInfo.txt", full)
	testFTPPut(fake, "/Hdd1/x.bin", []byte("0123456789"))

	f, err := dialFTP("127.0.0.1", fake.port(), "xboxftp", "xboxftp", 5*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer f.close()

	// Fake SITE HELP multiline reply parses cleanly through readReply.
	code, msg, err := f.cmd("SITE HELP")
	if err != nil || code != 214 || !strings.Contains(msg, "214 End") {
		t.Fatalf("SITE HELP = %d %q %v", code, msg, err)
	}

	got, err := f.downloadTail("/Game/DebugInfo.txt", 4096)
	if err != nil {
		t.Fatalf("downloadTail: %v", err)
	}
	if !bytes.Equal(got, full[len(full)-4096:]) {
		t.Fatalf("downloadTail did not return exact last bytes (len %d)", len(got))
	}

	// Tail larger than file -> whole file.
	small, err := f.downloadTail("/Game/DebugInfo.txt", 1<<20)
	if err != nil || !bytes.Equal(small, full) {
		t.Fatalf("downloadTail full file: len %d err %v", len(small), err)
	}

	// REST also honoured for STOR (truncate at restAt, then write), and reset after STOR.
	if err := f.simpleCmd("REST", "5"); err != nil {
		t.Fatalf("REST cmd: %v", err)
	}
	if err := f.upload("/Hdd1/x.bin", []byte("XY")); err != nil {
		t.Fatalf("STOR after REST: %v", err)
	}
	b, _ := testFTPGet(fake, "/Hdd1/x.bin")
	if string(b) != "01234XY" {
		t.Fatalf("STOR REST content = %q, want 01234XY", b)
	}
	if err := f.upload("/Hdd1/x.bin", []byte("Z")); err != nil {
		t.Fatal(err)
	}
	b, _ = testFTPGet(fake, "/Hdd1/x.bin")
	if string(b) != "Z" {
		t.Fatalf("restAt not reset after STOR: %q", b)
	}
}

func TestLibraryDiagnoseReasonsAndRepresentation(t *testing.T) {
	fake := newFakeFTPServer(t)

	// settings.txt: games-path, ports-path with |depth, autoscan off, plus a
	// comment line that must be ignored.
	settings := "# games-path: Hdd1:\\Wrong\r\n" +
		"games-path: Hdd1:\\Games|3\r\n" +
		"ports-path: Hdd1:\\Ports|4\r\n" +
		"library-autoscan: off\r\n"
	testFTPPut(fake, "/Game/settings.txt", []byte(settings))

	cached := []libGameRaw{
		// Hidden-marked cached game.
		{titleID: 0x22223333, contentType: 0x000D0000, name: "Hidden Cached", pkgPath: `Hdd1:\Games\HiddenCached`, folder: true},
		// Normal cached folder game that must NOT be reported.
		{titleID: 0x33334444, contentType: 0x000D0000, name: "Normal Cached", pkgPath: `Hdd1:\Games\NormalCached`, folder: true},
		// Content package game and its <TID> parent folder: neither should be flagged.
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Cached Package", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg.live`},
		// Indie game under 584E07D2\00000002: valid indie ctype, not content_type_folder.
		{titleID: 0x584E07D2, contentType: 0x00000002, name: "Indie One", pkgPath: `Hdd1:\Content\0000000000000000\584E07D2\00000002\abc123hash`},
	}
	testFTPPut(fake, "/Game/Library.cache", buildTestLibraryCache(cached))
	testFTPPut(fake, "/Game/GameMarks.txt", []byte("hide\t22223333\tHidden Cached\r\n"))

	testFTPPut(fake, "/Hdd1/Games/HiddenCached/default.xex", []byte("XEX2"))
	testFTPPut(fake, "/Hdd1/Games/NormalCached/default.xex", []byte("XEX2"))
	testFTPPut(fake, `/Hdd1/Content/0000000000000000/4D5307E6/000D0000/pkg.live`, []byte("stfs"))
	testFTPPut(fake, `/Hdd1/Content/0000000000000000/584E07D2/00000002/abc123hash`, []byte("stfs"))

	// Required diagnostic categories.
	testFTPPut(fake, "/Hdd1/Ports/MyPort/default.xex", []byte("XEX2"))                        // shelf_folder ports
	testFTPPut(fake, "/Hdd1/Games/PortZip/Game.zip", []byte("PK\x03\x04"))                    // unpacked_archive in folder
	testFTPPut(fake, "/Hdd1/Games/Loose.7z", []byte("7z"))                                    // direct archive file kind archive
	testFTPPut(fake, "/Hdd1/Content/0000000000000000/4D5307E6/000B0000/TUfile", []byte("tu")) // content_type_folder 000B0000
	testFTPPut(fake, "/Hdd1/Content/0000000000000000/4D5307E6/00000002/DLCfile", []byte("dlc"))
	testFTPPut(fake, "/Hdd1/OutSideGame/Custom.xex", []byte("XEX2")) // outside_scan_paths (depth 1 under drive)
	testFTPPut(fake, "/Hdd1/Games/UnlistedPort/SM64.xex", []byte("XEX2"))
	testFTPMkdir(fake, "/Hdd1/Games/EmptyDir")
	testFTPPut(fake, "/Hdd1/Games/DEADBEEF/readme.txt", []byte("x"))
	testFTPPut(fake, "/Hdd1/Games/$Odd/a.txt", []byte("x"))
	testFTPPut(fake, "/Hdd1/Games/Game.data/a.bin", []byte("x"))
	// Dashboard's own folder must never be flagged.
	testFTPPut(fake, "/Hdd1/Apps/Omni360/Omni360.xex", []byte("XEX2"))

	mux := http.NewServeMux()
	registerDashDiagRoutes(mux, fixedDashAuth("dtok"), testFTPBridgeFor(fake), nil)

	code, body := testDoDash(mux, http.MethodGet, "/api/dash/library/diagnose", "")
	if code != http.StatusOK {
		t.Fatalf("library diagnose status %d body %s", code, body)
	}
	var rep dashLibDiagReply
	testDecodeJSON(t, body, &rep)
	if !rep.OK || !rep.AutoscanOff || rep.ScanPaths == nil || rep.ShelfPaths == nil || rep.Items == nil {
		t.Fatalf("base fields = %+v", rep)
	}
	if !strings.Contains(string(body), `"items":[`) {
		t.Fatalf("items not array: %s", body)
	}

	hasScanPath := func(p string) bool {
		for _, sp := range rep.ScanPaths {
			if strings.EqualFold(sp.Path, p) {
				return true
			}
		}
		return false
	}
	hasShelfPath := func(p string) bool {
		for _, sp := range rep.ShelfPaths {
			if strings.EqualFold(sp.Path, p) {
				return true
			}
		}
		return false
	}
	if !hasScanPath("/Hdd1/Games") || !hasShelfPath("/Hdd1/Ports") {
		t.Fatalf("scan/shelf paths missing: %+v %+v", rep.ScanPaths, rep.ShelfPaths)
	}

	findByReasonName := func(reason, name string) *dashLibDiagItem {
		for i := range rep.Items {
			if rep.Items[i].Reason == reason && rep.Items[i].Name == name {
				return &rep.Items[i]
			}
		}
		return nil
	}

	if it := findByReasonName("shelf_folder", "MyPort"); it == nil || it.Detail != "ports" || it.Kind != "folder" || !strings.Contains(it.Exes, "default.xex") || it.InCache {
		t.Fatalf("shelf_folder MyPort = %+v", it)
	}
	if it := findByReasonName("unpacked_archive", "PortZip"); it == nil || it.Kind != "folder" {
		t.Fatalf("unpacked_archive PortZip = %+v", it)
	}
	if it := findByReasonName("unpacked_archive", "Loose.7z"); it == nil || it.Kind != "archive" {
		t.Fatalf("unpacked_archive Loose.7z = %+v", it)
	}
	if it := findByReasonName("content_type_folder", "000B0000"); it == nil || it.Detail != "000B0000" || it.TID != "4D5307E6" || it.Kind != "folder" {
		t.Fatalf("content_type_folder 000B0000 = %+v", it)
	}
	if it := findByReasonName("content_type_folder", "00000002"); it == nil || it.TID != "4D5307E6" {
		t.Fatalf("DLC 00000002 content_type_folder = %+v", it)
	}
	for _, it := range rep.Items {
		if it.Reason == "content_type_folder" && it.TID == "584E07D2" {
			t.Fatalf("indie 00000002 flagged as content_type_folder: %+v", it)
		}
	}
	if it := findByReasonName("outside_scan_paths", "OutSideGame"); it == nil || !strings.Contains(it.Exes, "Custom.xex") {
		t.Fatalf("outside_scan_paths = %+v", it)
	}
	if it := findByReasonName("not_picked", "UnlistedPort"); it == nil || it.Exes != "SM64.xex" || it.Kind != "folder" {
		t.Fatalf("not_picked UnlistedPort = %+v", it)
	}
	if it := findByReasonName("no_executable", "EmptyDir"); it == nil || it.Kind != "folder" {
		t.Fatalf("no_executable EmptyDir = %+v", it)
	}
	if it := findByReasonName("skipped_name", "DEADBEEF"); it == nil || it.Detail != "hex" {
		t.Fatalf("skipped_name hex = %+v", it)
	}
	if it := findByReasonName("skipped_name", "$Odd"); it == nil || it.Detail != "dollar" {
		t.Fatalf("skipped_name dollar = %+v", it)
	}
	if it := findByReasonName("skipped_name", "Game.data"); it == nil || it.Detail != "data" {
		t.Fatalf("skipped_name data = %+v", it)
	}

	// marked_hidden present once, with in_cache true, and no duplicate reason on its folder.
	hiddenCount := 0
	for _, it := range rep.Items {
		if strings.EqualFold(it.FTPPath, "/Hdd1/Games/HiddenCached") {
			hiddenCount++
			if it.Reason != "marked_hidden" || !it.InCache || it.Kind != "folder" || it.TID != "22223333" {
				t.Fatalf("hidden item wrong: %+v", it)
			}
		}
		if strings.Contains(strings.ToLower(it.FTPPath), "omni360") {
			t.Fatalf("dashboard folder flagged: %+v", it)
		}
		if strings.EqualFold(it.FTPPath, "/Hdd1/Games/NormalCached") ||
			strings.EqualFold(it.FTPPath, "/Hdd1/Content/0000000000000000/4D5307E6/000D0000") ||
			strings.EqualFold(it.FTPPath, "/Hdd1/Content/0000000000000000/4D5307E6") {
			t.Fatalf("cached game falsely reported: %+v", it)
		}
	}
	if hiddenCount != 1 {
		t.Fatalf("marked_hidden count = %d, want 1: %+v", hiddenCount, rep.Items)
	}

	// Reason priority order respected.
	prevRank := -1
	for _, it := range rep.Items {
		rk := diagReasonRank[it.Reason]
		if rk < prevRank {
			t.Fatalf("items not sorted by reason priority: %+v", rep.Items)
		}
		prevRank = rk
	}

	// 20s in-memory cache serves old result until refresh=1.
	testFTPPut(fake, "/Game/settings.txt", []byte("games-path: Hdd1:\\Games\r\nlibrary-autoscan: yes\r\n"))
	_, bodyCached := testDoDash(mux, http.MethodGet, "/api/dash/library/diagnose", "")
	testDecodeJSON(t, bodyCached, &rep)
	if !rep.AutoscanOff {
		t.Fatal("expected cached diagnosis within 20s")
	}
	_, bodyFresh := testDoDash(mux, http.MethodGet, "/api/dash/library/diagnose?refresh=1", "")
	testDecodeJSON(t, bodyFresh, &rep)
	if rep.AutoscanOff {
		t.Fatal("refresh=1 did not recompute diagnosis")
	}
}

func TestLibraryDiagnoseFTPFailureAndDefaults(t *testing.T) {
	mux := http.NewServeMux()
	fb := &ftpBridge{cfg: dashFTPConfig{Host: "127.0.0.1", Port: 1, User: "xboxftp", Pass: "xboxftp"}}
	registerDashDiagRoutes(mux, fixedDashAuth("dtok"), fb, nil)
	code, body := testDoDash(mux, http.MethodGet, "/api/dash/library/diagnose?refresh=1", "")
	if code == http.StatusOK {
		t.Fatalf("expected FTP error, got 200: %s", body)
	}
	c := testDashErrCode(t, body)
	if c != "ftp_unreachable" && c != "console_offline" && c != "ftp_error" {
		t.Fatalf("FTP failure code = %s body %s", c, body)
	}

	// Missing settings.txt uses default games path Hdd1:\Content\0000000000000000.
	fake := newFakeFTPServer(t)
	mux2 := http.NewServeMux()
	registerDashDiagRoutes(mux2, fixedDashAuth("dtok"), testFTPBridgeFor(fake), nil)
	code, body = testDoDash(mux2, http.MethodGet, "/api/dash/library/diagnose", "")
	if code != http.StatusOK {
		t.Fatalf("default diagnose status %d body %s", code, body)
	}
	var rep dashLibDiagReply
	testDecodeJSON(t, body, &rep)
	foundDef := false
	for _, p := range rep.ScanPaths {
		if strings.EqualFold(p.Path, "/Hdd1/Content/0000000000000000") {
			foundDef = true
		}
	}
	if !foundDef || rep.AutoscanOff || rep.Items == nil {
		t.Fatalf("default settings roots = %+v", rep)
	}
}

func buildQueueLogTailFixture(jobNeedle string) (string, string) {
	var b strings.Builder
	b.WriteString("EARLY_OLD_ERROR marker before REST offset should not be in tail\n")
	filler := strings.Repeat("normal progress line without error keywords 0123456789 abcdefghijklmnop\n", 1)
	for b.Len() < queueLogTailBytes+64*1024 {
		b.WriteString(filler)
	}
	// Insert more filler AFTER an early-in-tail error and put job lines at the very end.
	b.WriteString("ERROR: old error inside first half of tail\n")
	b.WriteString(strings.Repeat(filler, 1200))
	b.WriteString("ERROR: write failed - not enough space on drive\n")
	b.WriteString("[zip] Unpacked SomeFile.bin\r\n") // success Unpacked line must be filtered out
	for i := 0; i < 45; i++ {
		fmt.Fprintf(&b, "[7z] failed to write block %d\n", i)
	}
	b.WriteString("ERROR: unpacking " + jobNeedle + " result: not enough space\n")
	b.WriteString("[queue] job finished outcome=6 " + jobNeedle + "\r\n")
	return b.String(), b.String()
}

func TestQueueDiagnoseHintsRecordsAndLogTail(t *testing.T) {
	fake := newFakeFTPServer(t)
	installs := "# Omni360 - queue state\r\n" +
		"format=1\r\n" +
		"job=game\r\nitem=activeitem\r\nfile=active.zip\r\nname=Active Job\r\n" +
		"done=game\r\nitem=spaceitem\r\nfile=space.zip\r\nsize=123\r\nname=Space Game\r\ntitleid=11111111\r\ntitle=Space Game Pack\r\noutcome=6\r\nresult=Not enough space\r\ndetail=The drive may be full\r\ntold=1\r\n" +
		"done=game\r\nitem=keyitem\r\nfile=key.zip\r\nname=Key Game\r\ntitleid=22222222\r\ntitle=Key Pack\r\noutcome=5\r\nresult=Internet Archive refused the keys\r\ndetail=Check access key\r\ntold=1\r\n"
	testFTPPut(fake, "/Game/QueuedInstalls.txt", []byte(installs))

	downloads := "done=dlc\r\ngame=DLC Game\r\ntitleid=33333333\r\ntitle=Pack.rar\r\noutcome=4\r\nresult=Unpack failed\r\ndetail=packed in a way the console can't unpack\r\ntold=1\r\n" +
		"done=dlc\r\ngame=Rate Game\r\ntitleid=44444444\r\ntitle=rate.zip\r\noutcome=4\r\nresult=Download failed\r\ndetail=HTTP 429 too many requests\r\ntold=1\r\n"
	testFTPPut(fake, "/Game/QueuedDownloads.txt", []byte(downloads))
	// FinishedDiscInstalls.txt intentionally missing (550): must not error.

	logText, _ := buildQueueLogTailFixture("Space Game")
	testFTPPut(fake, "/Game/DebugInfo.txt", []byte(logText))

	mux := http.NewServeMux()
	registerDashDiagRoutes(mux, fixedDashAuth("dtok"), testFTPBridgeFor(fake), nil)

	getDiag := func(query string) (int, dashQueueDiagReply, []byte) {
		t.Helper()
		code, body := testDoDash(mux, http.MethodGet, "/api/dash/queue/diagnose?"+query, "")
		var rep dashQueueDiagReply
		if code == http.StatusOK {
			testDecodeJSON(t, body, &rep)
		}
		return code, rep, body
	}

	// 1. outcome 6 -> no_space, matching name/result and tail log lines via REST.
	code, rep, rawBody := getDiag("item=spaceitem&file=space.zip&name=" + url.QueryEscape("Space Game"))
	if code != http.StatusOK || !rep.OK || !rep.Found || rep.Outcome != 6 || rep.Hint != "no_space" {
		t.Fatalf("no_space case status %d rep %+v body %s", code, rep, rawBody)
	}
	if rep.ResultText != "Not enough space" || rep.DetailText == "" {
		t.Fatalf("result/detail text = %q / %q", rep.ResultText, rep.DetailText)
	}
	if len(rep.XboxRecords) == 0 || rep.XboxRecords[0].Outcome != 6 || rep.XboxRecords[0].Kind != "game" || rep.XboxRecords[0].Name != "Space Game" {
		t.Fatalf("xbox_records = %+v", rep.XboxRecords)
	}
	if len(rep.LogLines) == 0 || len(rep.LogLines) > 30 {
		t.Fatalf("log_lines len = %d: %v", len(rep.LogLines), rep.LogLines)
	}
	joined := strings.Join(rep.LogLines, "\n")
	if strings.Contains(joined, "EARLY_OLD_ERROR") {
		t.Fatalf("early pre-tail line present (REST not applied?): %s", joined)
	}
	if strings.Contains(joined, "Unpacked") {
		t.Fatalf("success Unpacked line not skipped: %s", joined)
	}
	if !strings.Contains(joined, "Space Game") {
		t.Fatalf("job-mentioning lines not prioritized in log_lines: %v", rep.LogLines)
	}
	for _, ln := range rep.LogLines {
		if strings.Contains(ln, "\r") || utf8.RuneCountInString(ln) > 240 {
			t.Fatalf("log line unsanitized: %q", ln)
		}
	}
	// Active `job=` record must not appear as a finished failure record.
	for _, r := range rep.XboxRecords {
		if r.Name == "Active Job" {
			t.Fatalf("active job reported as failure: %+v", r)
		}
	}

	// 2. Keys outcome 5 -> keys.
	code, rep, _ = getDiag("item=keyitem")
	if code != http.StatusOK || !rep.Found || rep.Outcome != 5 || rep.Hint != "keys" {
		t.Fatalf("keys case: %+v", rep)
	}

	// 3. Archive text on outcome 4 -> archive.
	code, rep, _ = getDiag("name=" + url.QueryEscape("DLC Game"))
	if code != http.StatusOK || !rep.Found || rep.Outcome != 4 || rep.Hint != "archive" {
		t.Fatalf("archive case: %+v", rep)
	}

	// 4. Rate limit text -> rate_limit.
	code, rep, _ = getDiag("file=rate.zip")
	if code != http.StatusOK || !rep.Found || rep.Hint != "rate_limit" {
		t.Fatalf("rate_limit case: %+v", rep)
	}

	// 5. Non-JSON `[]` guarantee on empty files/log: separate server with none of the files.
	fakeEmpty := newFakeFTPServer(t)
	muxEmpty := http.NewServeMux()
	registerDashDiagRoutes(muxEmpty, fixedDashAuth("dtok"), testFTPBridgeFor(fakeEmpty), nil)
	code, raw := testDoDash(muxEmpty, http.MethodGet, "/api/dash/queue/diagnose?name=nothing", "")
	if code != http.StatusOK {
		t.Fatalf("empty queue diagnose status %d body %s", code, raw)
	}
	var emptyRep dashQueueDiagReply
	testDecodeJSON(t, raw, &emptyRep)
	if !emptyRep.OK || emptyRep.Found || emptyRep.Hint != "none" || emptyRep.Outcome != 0 ||
		emptyRep.XboxRecords == nil || emptyRep.LogLines == nil || len(emptyRep.XboxRecords) != 0 || len(emptyRep.LogLines) != 0 {
		t.Fatalf("empty queue rep = %+v", emptyRep)
	}
	if !strings.Contains(string(raw), `"xbox_records":[]`) || !strings.Contains(string(raw), `"log_lines":[]`) {
		t.Fatalf("nil slices serialized as null: %s", raw)
	}

	// 6. More than 8 failure records -> capped at 8 unique records.
	var many strings.Builder
	for i := 0; i < 14; i++ {
		fmt.Fprintf(&many, "done=game\nitem=it%d\nname=Game %d\noutcome=4\nresult=Failed %d\ndetail=detail\n", i, i, i)
	}
	testFTPPut(fake, "/Game/QueuedInstalls.txt", []byte(many.String()))
	testFTPPut(fake, "/Game/DebugInfo.txt", []byte(""))
	_, repMany, _ := getDiag("name=no-match-here")
	if len(repMany.XboxRecords) != 8 {
		t.Fatalf("xbox_records len = %d, want cap 8", len(repMany.XboxRecords))
	}
}

func TestQueueHintUnits(t *testing.T) {
	cases := []struct {
		outcome int
		text    string
		want    string
	}{
		{5, "", "keys"},
		{4, "HTTP 403 forbidden", "keys"},
		{6, "", "no_space"},
		{4, "The drive filled up", "no_space"},
		{4, "not a zip archive", "archive"},
		{4, "packed with method 14 can't unpack", "archive"},
		{4, "too long for the drive", "archive"},
		{4, "429 Too Many Requests", "rate_limit"},
		{4, "404 page not found", "http404"},
		{3, "some files installed", "partial"},
		{4, "network timed out", "network"},
		{4, "mystery", "failed_generic"},
		{0, "all good", "none"},
	}
	for _, tc := range cases {
		got := computeQueueHint(tc.outcome, tc.text, "", nil)
		if got != tc.want {
			t.Errorf("computeQueueHint(%d, %q) = %q, want %q", tc.outcome, tc.text, got, tc.want)
		}
	}

	// settings depth suffix clamps to 0..6 and defaults to 3.
	p, d := splitSettingDepth(`Hdd1:\Games\|9`)
	if p != `Hdd1:\Games` || d != 6 {
		t.Fatalf("depth clamp max: %q %d", p, d)
	}
	p, d = splitSettingDepth(`Hdd1:\Games|-2`)
	if d != 0 {
		t.Fatalf("depth clamp min: %q %d", p, d)
	}
	p, d = splitSettingDepth(`Hdd1:\Games`)
	if d != 3 {
		t.Fatalf("depth default: %q %d", p, d)
	}
}
