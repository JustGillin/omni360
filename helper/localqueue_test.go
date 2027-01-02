package main

import (
	"bytes"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"testing"
	"time"
)

func waitReady(t *testing.T, q *localQueue, id string) localJob {
	t.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		q.preparePending()
		for _, j := range q.snapshot() {
			if j.ID == id {
				if j.State == localStateReady {
					return j
				}
				if j.State == localStateFailed {
					t.Fatalf("job failed: %s", j.Error)
				}
			}
		}
		time.Sleep(20 * time.Millisecond)
	}
	t.Fatal("job never became ready")
	return localJob{}
}

func writeFakeStfs(t *testing.T, path string, contentType, titleID uint32, name string) {
	t.Helper()
	h := make([]byte, 0xA000)
	copy(h, "LIVE")
	putBE32(h[0x344:], contentType)
	putBE32(h[0x360:], titleID)
	for i, r := range name {
		if i >= 63 {
			break
		}
		h[0x411+i*2] = 0
		h[0x411+i*2+1] = byte(r)
	}
	if err := os.WriteFile(path, h, 0o644); err != nil {
		t.Fatal(err)
	}
}

func TestLocalQueueConvertsIsoAndServesRanges(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	iso := filepath.Join(dir, "Test Game.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x4D5307D5, 0x11111111))

	job, err := q.enqueuePath(iso)
	if err != nil {
		t.Fatal(err)
	}
	ready := waitReady(t, q, job.ID)
	if ready.Kind != localKindGod360 || ready.TitleID != "4D5307D5" || ready.MediaID != "11111111" {
		t.Fatalf("ready job = %+v", ready)
	}
	if len(ready.Files) < 2 {
		t.Fatalf("files = %+v", ready.Files)
	}
	if !ready.Files[len(ready.Files)-1].Header {
		t.Fatalf("header should be last: %+v", ready.Files)
	}

	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, newStore(dir, 1, 1<<20), p, newPcQueue(newStore(dir, 1, 1<<20), dir), q, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()

	unauth, err := http.Get(srv.URL + "/pc/local/queue")
	if err != nil {
		t.Fatal(err)
	}
	unauth.Body.Close()
	if unauth.StatusCode != http.StatusUnauthorized {
		t.Fatalf("queue without token: %d", unauth.StatusCode)
	}

	resp, err := http.Get(srv.URL + "/pc/local/queue?t=console-token")
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 {
		t.Fatalf("queue: %d %s", resp.StatusCode, body)
	}
	var listing struct {
		Jobs []localXboxJob `json:"jobs"`
	}
	if err := json.Unmarshal(body, &listing); err != nil {
		t.Fatal(err)
	}
	if len(listing.Jobs) != 1 || listing.Jobs[0].ID != job.ID || listing.Jobs[0].FileCount != len(ready.Files) {
		t.Fatalf("listing %+v", listing.Jobs)
	}

	filesResp, err := http.Get(srv.URL + "/pc/local/files?t=console-token&id=" + job.ID + "&offset=0&limit=50")
	if err != nil {
		t.Fatal(err)
	}
	filesBody, _ := io.ReadAll(filesResp.Body)
	filesResp.Body.Close()
	if filesResp.StatusCode != 200 {
		t.Fatalf("files: %d %s", filesResp.StatusCode, filesBody)
	}
	var page localFilesPage
	if err := json.Unmarshal(filesBody, &page); err != nil {
		t.Fatal(err)
	}
	if page.Total != len(ready.Files) || len(page.Files) != len(ready.Files) {
		t.Fatalf("files page %+v", page)
	}
	header := page.Files[len(page.Files)-1]
	req, _ := http.NewRequest(http.MethodGet, srv.URL+"/pc/local/file/"+job.ID+"/"+header.Path+"?t=console-token", nil)
	req.Header.Set("Range", "bytes=0-3")
	ranged, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	got, _ := io.ReadAll(ranged.Body)
	ranged.Body.Close()
	if ranged.StatusCode != http.StatusPartialContent || string(got) != "LIVE" {
		t.Fatalf("range: %d %q", ranged.StatusCode, got)
	}

	done, err := http.Get(srv.URL + "/pc/local/done?t=console-token&id=" + job.ID)
	if err != nil {
		t.Fatal(err)
	}
	doneBody, _ := io.ReadAll(done.Body)
	done.Body.Close()
	if done.StatusCode != 200 || string(doneBody) != "removed" {
		t.Fatalf("done: %d %q", done.StatusCode, doneBody)
	}
	again, err := http.Get(srv.URL + "/pc/local/done?t=console-token&id=" + job.ID)
	if err != nil {
		t.Fatal(err)
	}
	againBody, _ := io.ReadAll(again.Body)
	again.Body.Close()
	if string(againBody) != "none" {
		t.Fatalf("done again: %q", againBody)
	}
	if len(q.forXbox()) != 0 {
		t.Fatal("job still listed after done")
	}
}

func TestLocalQueueOriginalXboxIso(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	iso := filepath.Join(dir, "halo.xiso")
	writeXiso(t, iso, "default.xbe", makeXbe(0x4D530004, "Halo"))
	job, err := q.enqueuePath(iso)
	if err != nil {
		t.Fatal(err)
	}
	ready := waitReady(t, q, job.ID)
	if ready.Kind != localKindGodOG || ready.TitleID != "4D530004" || ready.Name != "Halo" {
		t.Fatalf("%+v", ready)
	}
}

func TestLocalQueueStagesGodFolderXexAndXbla(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)

	godRoot := filepath.Join(dir, "god")
	iso := filepath.Join(dir, "src.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x41560817, 0x22222222))
	if _, _, err := godConvertFile(iso, godRoot, "Halo 3", nil); err != nil {
		t.Fatal(err)
	}
	godJob, err := q.enqueuePath(godRoot)
	if err != nil {
		t.Fatal(err)
	}
	godReady := waitReady(t, q, godJob.ID)
	if godReady.Kind != localKindGod360 || godReady.TitleID != "41560817" {
		t.Fatalf("god %+v", godReady)
	}

	folder := filepath.Join(dir, "Extracted")
	if err := os.MkdirAll(filepath.Join(folder, "media"), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(folder, "default.xex"), makeXex(1, 2), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(folder, "media", "a.bin"), []byte("abc"), 0o644); err != nil {
		t.Fatal(err)
	}
	folderJob, err := q.enqueuePath(folder)
	if err != nil {
		t.Fatal(err)
	}
	folderReady := waitReady(t, q, folderJob.ID)
	if folderReady.Kind != localKindFolder || len(folderReady.Files) < 2 {
		t.Fatalf("folder %+v", folderReady)
	}

	xbla := filepath.Join(dir, "Castle.xbla")
	writeFakeStfs(t, xbla, 0x000D0000, 0x584108AA, "Castle")
	xblaJob, err := q.enqueuePath(xbla)
	if err != nil {
		t.Fatal(err)
	}
	xblaReady := waitReady(t, q, xblaJob.ID)
	if xblaReady.Kind != localKindXBLA || xblaReady.TitleID != "584108AA" {
		t.Fatalf("xbla %+v", xblaReady)
	}
}

func TestLocalPageAPIRequiresTokenAndUploads(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	api := httptest.NewServer(newPcMux(newPcQueue(newStore(dir, 1, 1<<20), dir), q, "tok"))
	defer api.Close()

	denied, err := http.Get(api.URL + "/api/local/state")
	if err != nil {
		t.Fatal(err)
	}
	denied.Body.Close()
	if denied.StatusCode != http.StatusForbidden {
		t.Fatalf("state without k: %d", denied.StatusCode)
	}

	iso := filepath.Join(dir, "game.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x11111111, 0x33333333))
	raw, err := os.ReadFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	resp, err := http.Post(api.URL+"/api/local/file?name=game.iso&k=tok", "application/octet-stream", bytes.NewReader(raw))
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 {
		t.Fatalf("upload: %d %s", resp.StatusCode, body)
	}
	var queued struct {
		ID string `json:"id"`
	}
	json.Unmarshal(body, &queued)
	if queued.ID == "" {
		t.Fatalf("upload reply %s", body)
	}
	ready := waitReady(t, q, queued.ID)
	if ready.TitleID != "11111111" {
		t.Fatalf("%+v", ready)
	}

	pathResp, err := http.Post(api.URL+"/api/local/path?k=tok", "application/json", strings.NewReader(`{"path":"`+strings.ReplaceAll(iso, `\`, `\\`)+`"}`))
	if err != nil {
		t.Fatal(err)
	}
	pathResp.Body.Close()
	if pathResp.StatusCode != 200 {
		t.Fatalf("path queue: %d", pathResp.StatusCode)
	}
}

func TestOlderPcQueueUnchanged(t *testing.T) {
	dir := t.TempDir()
	s := newStore(dir, 1, 1<<20)
	pc := newPcQueue(s, dir)
	local := newLocalQueue(dir)
	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, s, p, pc, local, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()

	resp, err := http.Get(srv.URL + "/pc/queue?t=console-token")
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 || !strings.Contains(string(body), `"games"`) {
		t.Fatalf("/pc/queue changed: %d %s", resp.StatusCode, body)
	}
	if strings.Contains(string(body), `"jobs"`) {
		t.Fatalf("/pc/queue grew a local jobs field: %s", body)
	}
}

func TestFolderUploadPreservesNameCleansUpAndSurvivesRestart(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	api := httptest.NewServer(newPcMux(newPcQueue(newStore(dir, 1, 1<<20), dir), q, "tok"))
	defer api.Close()

	// Begin folder upload with a real game name containing a FATX-unsafe colon and trailing dot.
	beginResp, err := http.Post(api.URL+"/api/local/folder/begin?k=tok", "application/json",
		strings.NewReader(`{"name":"Halo: Combat Evolved."}`))
	if err != nil {
		t.Fatal(err)
	}
	var begin struct {
		OK bool   `json:"ok"`
		ID string `json:"id"`
	}
	json.NewDecoder(beginResp.Body).Decode(&begin)
	beginResp.Body.Close()
	if !begin.OK || begin.ID == "" {
		t.Fatalf("begin failed: %+v", begin)
	}

	// Upload default.xex and a nested asset.
	up1, err := http.Post(api.URL+"/api/local/folder/file?id="+begin.ID+"&rel=default.xex&k=tok",
		"application/octet-stream", bytes.NewReader(makeXex(0x4D5307D5, 1)))
	if err != nil {
		t.Fatal(err)
	}
	up1.Body.Close()
	up2, err := http.Post(api.URL+"/api/local/folder/file?id="+begin.ID+"&rel=maps/01.map&k=tok",
		"application/octet-stream", strings.NewReader("mapdata"))
	if err != nil {
		t.Fatal(err)
	}
	up2.Body.Close()

	commitResp, err := http.Post(api.URL+"/api/local/folder/commit?id="+begin.ID+"&k=tok", "application/json", nil)
	if err != nil {
		t.Fatal(err)
	}
	var committed struct {
		OK   bool   `json:"ok"`
		ID   string `json:"id"`
		Name string `json:"name"`
	}
	json.NewDecoder(commitResp.Body).Decode(&committed)
	commitResp.Body.Close()
	if !committed.OK || committed.Name != "Halo_ Combat Evolved" {
		t.Fatalf("commit = %+v, want sanitized real name", committed)
	}
	if strings.HasPrefix(committed.Name, "folder-") {
		t.Fatalf("folder name lost: %q", committed.Name)
	}

	ready := waitReady(t, q, committed.ID)
	if ready.StageDir == "" {
		t.Fatal("StageDir not set")
	}
	// Temporary upload/ copy should already be gone (moved into game/).
	if _, err := os.Stat(filepath.Join(ready.StageDir, "upload")); !os.IsNotExist(err) {
		t.Fatalf("temporary upload dir still exists: %v", err)
	}

	// Simulate helper restart: fresh localQueue from the same directory.
	q2 := newLocalQueue(dir)
	snap := q2.snapshot()
	if len(snap) != 1 || snap[0].State != localStateReady || snap[0].Name != "Halo_ Combat Evolved" {
		t.Fatalf("after restart: %+v", snap)
	}
	if _, err := q2.filePath(committed.ID, "game/default.xex"); err != nil {
		t.Fatalf("file missing after restart: %v", err)
	}

	// Completing the job must delete every file of the uploaded folder from the PC.
	if !q2.completeJob(committed.ID) {
		t.Fatal("completeJob returned false")
	}
	entries, err := os.ReadDir(filepath.Join(dir, "local-jobs"))
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 0 {
		t.Fatalf("leftover files in local-jobs after install: %v", entries)
	}
}

func TestUploadedFileSurvivesRestartAndCleansUp(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	iso := filepath.Join(dir, "src.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x12345678, 0xAABBCCDD))
	raw, err := os.ReadFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	job, err := q.enqueueUpload("src.iso", bytes.NewReader(raw))
	if err != nil {
		t.Fatal(err)
	}
	ready := waitReady(t, q, job.ID)
	// Raw upload-src.iso should be deleted once GOD conversion finishes.
	if _, err := os.Stat(filepath.Join(ready.StageDir, "upload-src.iso")); !os.IsNotExist(err) {
		t.Fatalf("raw uploaded ISO was not cleaned up: %v", err)
	}

	// Simulate restart.
	q2 := newLocalQueue(dir)
	snap := q2.snapshot()
	if len(snap) != 1 || snap[0].State != localStateReady {
		t.Fatalf("uploaded ISO lost across restart: %+v", snap)
	}
	if !q2.completeJob(job.ID) {
		t.Fatal("completeJob returned false")
	}
	if _, err := os.Stat(ready.StageDir); !os.IsNotExist(err) {
		t.Fatalf("stage dir not removed after completeJob: %v", err)
	}
}

func TestLargeFolderDoesNotOverflowQueueAndPaginates(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)

	// Create an extracted game folder with 5,000 files (past the old 4,600-file / 256 KB cliff).
	big := filepath.Join(dir, "Huge Game")
	if err := os.MkdirAll(big, 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(big, "default.xex"), makeXex(0x4541080F, 1), 0o644); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 50; i++ {
		sub := filepath.Join(big, "dir"+strings.Repeat("0", 2-len(strconv.Itoa(i)))+strconv.Itoa(i))
		if err := os.MkdirAll(sub, 0o755); err != nil {
			t.Fatal(err)
		}
		for j := 0; j < 100; j++ {
			name := filepath.Join(sub, "asset_"+strconv.Itoa(i)+"_"+strconv.Itoa(j)+".dat")
			if err := os.WriteFile(name, []byte("x"), 0o644); err != nil {
				t.Fatal(err)
			}
		}
	}

	bigJob, err := q.enqueuePath(big)
	if err != nil {
		t.Fatal(err)
	}
	// Also queue a small XBLA package behind it to prove it isn't blocked.
	xbla := filepath.Join(dir, "Small.xbla")
	writeFakeStfs(t, xbla, 0x000D0000, 0x584108AA, "Small")
	smallJob, err := q.enqueuePath(xbla)
	if err != nil {
		t.Fatal(err)
	}

	bigReady := waitReady(t, q, bigJob.ID)
	_ = waitReady(t, q, smallJob.ID)
	if len(bigReady.Files) != 5001 {
		t.Fatalf("expected 5001 files, got %d", len(bigReady.Files))
	}

	p := &pairing{ID: "pc", Tokens: map[string]string{"tok": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, newStore(dir, 1, 1<<20), p, newPcQueue(newStore(dir, 1, 1<<20), dir), q, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()

	// /pc/local/queue must stay tiny and include both jobs.
	resp, err := http.Get(srv.URL + "/pc/local/queue?t=tok")
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 {
		t.Fatalf("queue status %d", resp.StatusCode)
	}
	if len(body) > 4096 {
		t.Fatalf("/pc/local/queue too large (%d bytes) for 5,001-file folder", len(body))
	}
	var listing struct {
		Jobs []localXboxJob `json:"jobs"`
	}
	if err := json.Unmarshal(body, &listing); err != nil {
		t.Fatal(err)
	}
	if len(listing.Jobs) != 2 || listing.Jobs[0].FileCount != 5001 || listing.Jobs[1].ID != smallJob.ID {
		t.Fatalf("unexpected listing: %+v", listing.Jobs)
	}

	// Paginate through all 5,001 files via /pc/local/files; every page must stay well under 64 KB.
	seen := 0
	for offset := 0; ; {
		u := srv.URL + "/pc/local/files?t=tok&id=" + bigJob.ID + "&offset=" + strconv.Itoa(offset) + "&limit=200"
		r, err := http.Get(u)
		if err != nil {
			t.Fatal(err)
		}
		pb, _ := io.ReadAll(r.Body)
		r.Body.Close()
		if r.StatusCode != 200 {
			t.Fatalf("files page at %d: status %d", offset, r.StatusCode)
		}
		if len(pb) > 64*1024 {
			t.Fatalf("files page at %d too large: %d bytes", offset, len(pb))
		}
		var page localFilesPage
		if err := json.Unmarshal(pb, &page); err != nil {
			t.Fatal(err)
		}
		if page.Total != 5001 {
			t.Fatalf("page.Total = %d, want 5001", page.Total)
		}
		if len(page.Files) == 0 {
			break
		}
		seen += len(page.Files)
		offset += len(page.Files)
	}
	if seen != 5001 {
		t.Fatalf("paginated %d files, want 5001", seen)
	}

	// Add-path source directory must NOT be deleted when the job completes.
	if !q.completeJob(bigJob.ID) {
		t.Fatal("completeJob failed")
	}
	if _, err := os.Stat(filepath.Join(big, "default.xex")); err != nil {
		t.Fatalf("user's original folder was deleted: %v", err)
	}
}

// Stopped on the Xbox: kept on the PC, not offered again until the page asks,
// and still that way after the helper restarts.
func TestStoppedJobWaitsToBeSentAgain(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	pkg := filepath.Join(dir, "Castle")
	writeFakeStfs(t, pkg, 0x000D0000, 0x584108AA, "Castle")
	job, err := q.enqueuePath(pkg)
	if err != nil {
		t.Fatal(err)
	}
	waitReady(t, q, job.ID)
	if n := len(q.forXbox()); n != 1 {
		t.Fatalf("offered %d before, want 1", n)
	}

	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, newStore(dir, 1, 1<<20), p, nil, q, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()
	get := func(path string) (int, string) {
		r, err := http.Get(srv.URL + path)
		if err != nil {
			t.Fatal(err)
		}
		defer r.Body.Close()
		b, _ := io.ReadAll(r.Body)
		return r.StatusCode, string(b)
	}
	if code, _ := get("/pc/local/stopped?id=" + job.ID + "&why=space"); code == http.StatusOK {
		t.Fatal("a stop with no token was taken")
	}
	if code, body := get("/pc/local/stopped?id=" + job.ID + "&why=space&t=console-token"); code != 200 || body != "stopped" {
		t.Fatalf("stopped = %d %q", code, body)
	}
	if code, _ := get("/pc/local/file/" + job.ID + "/Castle?t=console-token"); code != http.StatusNotFound {
		t.Fatalf("a stopped game's file answered %d", code)
	}

	q = newLocalQueue(dir)
	got := q.snapshot()
	if len(got) != 1 || got[0].State != localStateStopped || got[0].Error != localStopped["space"] {
		t.Fatalf("after a restart: %+v", got)
	}
	if n := len(q.forXbox()); n != 0 {
		t.Fatalf("a stopped game is still offered")
	}
	if err := q.sendAgain(job.ID); err != nil {
		t.Fatal(err)
	}
	if n := len(q.forXbox()); n != 1 {
		t.Fatalf("offered %d after Send again, want 1", n)
	}
	if err := q.sendAgain(job.ID); err == nil {
		t.Fatal("Send again on one already waiting said yes")
	}
}

// Nothing in a folder is skipped for its name, and what starts it goes last.
func TestFolderSendsEverythingAndItsExecutableLast(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	src := filepath.Join(dir, "My Game")
	for name, data := range map[string]string{
		"default.xex": "xex", "uploads/a.txt": "a", "upload-list.txt": "b", "music/01...intro.wma": "c", "zz.bin": "d",
		"zz.bin.data/x": "e",
	} {
		full := filepath.Join(src, filepath.FromSlash(name))
		if err := os.MkdirAll(filepath.Dir(full), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(full, []byte(data), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	job, err := q.enqueuePath(src)
	if err != nil {
		t.Fatal(err)
	}
	ready := waitReady(t, q, job.ID)
	if len(ready.Files) != 6 {
		t.Fatalf("%d files, want 6: %+v", len(ready.Files), ready.Files)
	}
	if last := ready.Files[5].Path; last != "game/default.xex" {
		t.Fatalf("last is %s", last)
	}
	for _, f := range ready.Files {
		if _, err := q.filePath(job.ID, f.Path); err != nil {
			t.Fatalf("%s can't be fetched: %v", f.Path, err)
		}
	}
	if _, err := os.Stat(src); err != nil {
		t.Fatal("the user's own folder is gone")
	}
}

func TestSavesAndProfilesAreRefused(t *testing.T) {
	dir := t.TempDir()
	q := newLocalQueue(dir)
	for _, kind := range []uint32{stfsSavedGame, stfsProfile, stfsInstalledDisc} {
		pkg := filepath.Join(dir, hex8(kind))
		writeFakeStfs(t, pkg, kind, 0x4D5307E6, "Save")
		if _, err := q.enqueuePath(pkg); err == nil {
			t.Fatalf("type %08X was taken", kind)
		}
	}
}

func TestSafeRelPath(t *testing.T) {
	for _, bad := range []string{"", "/", "..", "../a", "a/../b", "a//b", "a/./b", "C:/a", "a.txt:hidden", "..\\a"} {
		if _, err := safeRelPath(bad); err == nil {
			t.Errorf("%q was taken", bad)
		}
	}
	for _, ok := range []string{"a", "a/b.c", "a/01...intro.wma", "a\\b"} {
		if _, err := safeRelPath(ok); err != nil {
			t.Errorf("%q was refused", ok)
		}
	}
}

// A list that can't be read mustn't take the games it was about with it.
func TestUnreadableQueueKeepsItsFiles(t *testing.T) {
	dir := t.TempDir()
	kept := filepath.Join(dir, "local-jobs", "abc", "file")
	if err := os.MkdirAll(filepath.Dir(kept), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(kept, []byte("x"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "local-queue.json"), []byte("[{\"id\":"), 0o644); err != nil {
		t.Fatal(err)
	}
	newLocalQueue(dir)
	if _, err := os.Stat(kept); err != nil {
		t.Fatal("the staged files were deleted")
	}
}

func TestDiscName(t *testing.T) {
	for file, want := range map[string]string{
		"Culdcept Saga (USA)":                      "Culdcept Saga",
		"Blue Dragon (Europe) (En,Ja,Fr) (Disc 2)": "Blue Dragon (Disc 2)",
		"Halo 3 [Region Free]":                     "Halo 3",
		"(USA)":                                    "(USA)",
		"Plain":                                    "Plain",
	} {
		if got := discName(file); got != want {
			t.Errorf("%q came out as %q, want %q", file, got, want)
		}
	}
}
