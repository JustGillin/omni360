package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"image/png"
	"net/http"
	"net/http/httptest"
	"net/url"
	"os"
	"strings"
	"testing"
	"time"
)

func TestPairedConsoleFetchDoesNotSaveArchiveKeys(t *testing.T) {
	const size = 4096
	body := bytes.Repeat([]byte("q"), size)
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if strings.HasPrefix(r.URL.Path, "/missing/") {
			http.NotFound(w, r)
			return
		}
		var from, to int64
		fmt.Sscanf(r.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		if to >= size || to == 0 {
			to = size - 1
		}
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, size))
		w.WriteHeader(http.StatusPartialContent)
		w.Write(body[from : to+1])
	}))
	defer srv.Close()

	oldArchive := archiveURL
	archiveURL = func(item, file string) string { return srv.URL + "/" + item + "/" + file }
	defer func() { archiveURL = oldArchive }()

	dir := t.TempDir()
	s := newStore(dir, 2, 1<<30)
	q := newPcQueue(s, dir)
	p := &pairing{ID: "abcd1234", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, s, p, q, nil, fixedDashAuth("dashtok"))

	doFetch := func(token, auth string) *httptest.ResponseRecorder {
		req := httptest.NewRequest(http.MethodPost, "/fetch?item=item1&file=f1.zip&t="+token, nil)
		if auth != "" {
			req.Header.Set("Authorization", auth)
		}
		rec := httptest.NewRecorder()
		mux.ServeHTTP(rec, req)
		return rec
	}

	// An unpaired caller must never be able to plant keys through /fetch.
	unauth := doFetch("wrong-token", "LOW attackerAcc:attackerSec")
	if unauth.Code == http.StatusOK || q.snapshot().KeysSaved {
		t.Fatalf("unpaired /fetch set keys: code=%d saved=%v", unauth.Code, q.snapshot().KeysSaved)
	}

	rec := doFetch("console-token", "LOW consoleAcc:consoleSec")
	if rec.Code != http.StatusOK {
		t.Fatalf("paired /fetch failed: %d %s", rec.Code, rec.Body.String())
	}
	if q.snapshot().KeysSaved {
		t.Fatal("paired /fetch saved the console's archive.org keys")
	}
	if newPcQueue(s, dir).snapshot().KeysSaved {
		t.Fatal("console keys were persisted to archiveorg.json")
	}
	if _, err := os.Stat(dir + "/archiveorg.json"); !os.IsNotExist(err) {
		t.Fatalf("archiveorg.json created by console fetch: %v", err)
	}

	// Status reports keys_saved=false and never leaks the header's keys.
	req := httptest.NewRequest(http.MethodGet, "/api/dash/status?k=dashtok", nil)
	sr := httptest.NewRecorder()
	mux.ServeHTTP(sr, req)
	bodyStr := sr.Body.String()
	if !strings.Contains(bodyStr, `"keys_saved":false`) {
		t.Fatalf("status should report keys_saved=false: %s", bodyStr)
	}
	if strings.Contains(bodyStr, "consoleAcc") || strings.Contains(bodyStr, "consoleSec") {
		t.Fatalf("status leaked archive keys: %s", bodyStr)
	}

	// Keys typed on the PC stay untouched when the console sends its own.
	const pcKeys = `{"access":"pcAcc","secret":"pcSec"}`
	if err := os.WriteFile(dir+"/archiveorg.json", []byte(pcKeys), 0o600); err != nil {
		t.Fatal(err)
	}
	q2 := newPcQueue(s, dir)
	mux2 := http.NewServeMux()
	registerHandlers(mux2, s, p, q2, nil, fixedDashAuth("dashtok"))
	req2 := httptest.NewRequest(http.MethodPost, "/fetch?item=missing&file=missing.zip&t=console-token", nil)
	req2.Header.Set("Authorization", "LOW consoleAcc2:consoleSec2")
	rec2 := httptest.NewRecorder()
	mux2.ServeHTTP(rec2, req2)
	if rec2.Code == http.StatusOK {
		t.Fatalf("missing archive item unexpectedly succeeded: %s", rec2.Body.String())
	}
	q2.mu.Lock()
	got := q2.keys
	q2.mu.Unlock()
	if got.Access != "pcAcc" || got.Secret != "pcSec" {
		t.Fatalf("console header replaced saved PC keys in memory: %+v", got)
	}
	if b, err := os.ReadFile(dir + "/archiveorg.json"); err != nil || string(b) != pcKeys {
		t.Fatalf("console header replaced saved PC keys on disk: %q, %v", b, err)
	}

	// Let the first fetch's workers close the cache file before TempDir cleans up.
	s.forget("item1", "f1.zip")
	deadline := time.Now().Add(3 * time.Second)
	for {
		if _, err := os.Stat(s.cachePath("item1", "f1.zip")); os.IsNotExist(err) {
			break
		}
		if time.Now().After(deadline) {
			t.Fatal("download cache file stayed locked")
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func TestDashPairQRRoutes(t *testing.T) {
	dir := t.TempDir()
	q := newPcQueue(newStore(dir, 2, 1<<30), dir)
	access := newDashAccess(dir, "dashtok123")
	mux := newPcMuxWithDash(q, nil, "loctok", access, 36061)

	req := httptest.NewRequest(http.MethodGet, "/api/pair-info?k=loctok", nil)
	rec := httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusNotFound || access.active() {
		t.Fatalf("pair info before QR connect: %d active=%v", rec.Code, access.active())
	}

	req = httptest.NewRequest(http.MethodGet, "/qr.png?k=wrong", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusForbidden {
		t.Fatalf("/qr.png without loopback token: %d", rec.Code)
	}

	req = httptest.NewRequest(http.MethodGet, "/qr?k=loctok", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK || !strings.Contains(rec.Body.String(), "Connect phone with QR") {
		t.Fatalf("/qr page failed: %d", rec.Code)
	}
	if strings.Contains(rec.Body.String(), "dashtok123") {
		t.Fatal("/qr HTML embedded the dash token directly")
	}
	if rec.Header().Get("Content-Security-Policy") == "" {
		t.Fatal("/qr missing CSP header")
	}
	if !access.active() || access.token() != "dashtok123" {
		t.Fatalf("opening /qr did not enable dash access: active=%v token=%q", access.active(), access.token())
	}

	req = httptest.NewRequest(http.MethodGet, "/qr.png?k=loctok&ip=127.0.0.1", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK || rec.Header().Get("Content-Type") != "image/png" {
		t.Fatalf("/qr.png failed: %d %s", rec.Code, rec.Header().Get("Content-Type"))
	}
	img, err := png.Decode(bytes.NewReader(rec.Body.Bytes()))
	if err != nil || img.Bounds().Dx() != 360 || img.Bounds().Dy() != 360 {
		t.Fatalf("/qr.png not a 360x360 PNG: %v %v", img, err)
	}

	req = httptest.NewRequest(http.MethodGet, "/api/pair-info?k=loctok&ip=127.0.0.1", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK {
		t.Fatalf("/api/pair-info failed: %d", rec.Code)
	}
	var info dashPairInfo
	if err := json.Unmarshal(rec.Body.Bytes(), &info); err != nil {
		t.Fatal(err)
	}
	u, err := url.Parse(info.URI)
	if err != nil || u.Scheme != "omnidash" || u.Host != "pair" {
		t.Fatalf("bad pair URI %q: %v", info.URI, err)
	}
	if u.Query().Get("h") != "127.0.0.1:36061" || u.Query().Get("k") != "dashtok123" {
		t.Fatalf("pair URI params wrong: %v", u.Query())
	}

	// Only local interface IPs may be chosen for the QR host.
	for _, ip := range info.IPs {
		if strings.HasPrefix(ip, "127.") || strings.HasPrefix(ip, "169.254.") {
			t.Fatalf("unexpected candidate IP %q", ip)
		}
	}
	chosen := pickDashPairIP("203.0.113.99", info.IPs)
	if chosen == "203.0.113.99" {
		t.Fatal("non-local attacker IP accepted for QR host")
	}

	// Disconnect turns the routes off and invalidates the old token.
	req = httptest.NewRequest(http.MethodPost, "/api/pair-disconnect?k=wrong", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusForbidden || !access.active() {
		t.Fatalf("disconnect with wrong token: %d active=%v", rec.Code, access.active())
	}
	req = httptest.NewRequest(http.MethodPost, "/api/pair-disconnect?k=loctok", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK || access.active() {
		t.Fatalf("disconnect: %d active=%v body=%s", rec.Code, access.active(), rec.Body.String())
	}
	oldReq := httptest.NewRequest(http.MethodGet, "/api/dash/status?k=dashtok123", nil)
	if dashAllowed(oldReq, access) {
		t.Fatal("old dash token accepted after disconnect")
	}
	req = httptest.NewRequest(http.MethodGet, "/api/pair-info?k=loctok", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusNotFound {
		t.Fatalf("pair info after disconnect: %d, want 404", rec.Code)
	}

	// Reconnecting issues a fresh token, not the disconnected one.
	req = httptest.NewRequest(http.MethodGet, "/qr?k=loctok", nil)
	rec = httptest.NewRecorder()
	mux.ServeHTTP(rec, req)
	if rec.Code != http.StatusOK || !access.active() || access.token() == "dashtok123" {
		t.Fatalf("reconnect after disconnect: code=%d active=%v token=%q", rec.Code, access.active(), access.token())
	}
}
