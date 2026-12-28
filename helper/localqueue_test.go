package main

import (
	"bytes"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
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
	registerHandlers(mux, newStore(dir, 1, 1<<20), p, newPcQueue(newStore(dir, 1, 1<<20), dir), q)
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
	if len(listing.Jobs) != 1 || listing.Jobs[0].ID != job.ID {
		t.Fatalf("listing %+v", listing.Jobs)
	}

	header := listing.Jobs[0].Files[len(listing.Jobs[0].Files)-1]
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
	registerHandlers(mux, s, p, pc, local)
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
