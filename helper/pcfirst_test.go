package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestCatalogHasStoreGames(t *testing.T) {
	if len(embeddedCatalog.Games) < 6000 {
		t.Fatalf("catalog has %d games, expected the Store's whole list", len(embeddedCatalog.Games))
	}
	found := false
	for _, g := range embeddedCatalog.Games {
		if g.Name == "Blue Dragon" {
			found = true
			if g.Platform != "x360" || len(g.Files) != 3 {
				t.Fatalf("Blue Dragon = %+v, want an Xbox 360 game with 3 discs", g)
			}
			for _, f := range g.Files {
				if f[0] != "microsoft_xbox360_b_part2" || !strings.HasSuffix(f[1], ".zip") || f[2] == "" {
					t.Fatalf("Blue Dragon file = %v", f)
				}
			}
		}
		if g.Platform != "x360" && g.Platform != "xbox" && g.Platform != "xbla" && g.Platform != "xblig" {
			t.Fatalf("%s has unknown platform %q", g.Name, g.Platform)
		}
		if len(g.Files) == 0 || g.Size <= 0 {
			t.Fatalf("%s has no files or size: %+v", g.Name, g)
		}
	}
	if !found {
		t.Fatal("catalog is missing Blue Dragon")
	}
}

func TestSaveKeysChecksWithArchiveOrg(t *testing.T) {
	var gotAuth string
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		gotAuth = r.Header.Get("Authorization")
		switch r.URL.Path {
		case "/good":
			fmt.Fprint(w, `{"authorized":true}`)
		case "/bad":
			fmt.Fprint(w, `{"authorized":false,"error":"The AWS Access Key Id you provided does not exist in our records."}`)
		default:
			w.WriteHeader(http.StatusInternalServerError)
		}
	}))
	defer srv.Close()
	oldURL := checkAuthURL
	checkAuthURL = srv.URL + "/good"
	defer func() { checkAuthURL = oldURL }()

	dir, err := os.MkdirTemp("", "omni360helper-pc-test")
	if err != nil {
		t.Fatal(err)
	}
	defer os.RemoveAll(dir)
	s := newStore(dir, 2, 1<<30)
	q := newPcQueue(s, dir)

	if msg, err := q.saveUserKeys("access1", "secret1"); err != nil || msg != "Keys saved." {
		t.Fatalf("saveUserKeys good: %q, %v", msg, err)
	}
	if gotAuth != "LOW access1:secret1" {
		t.Fatalf("archive.org saw Authorization %q", gotAuth)
	}
	if !q.snapshot().KeysSaved {
		t.Fatal("keys not marked saved")
	}
	// Reload from disk, as after a helper update or restart.
	if !newPcQueue(s, dir).snapshot().KeysSaved {
		t.Fatal("saved keys were not read back from disk")
	}

	checkAuthURL = srv.URL + "/bad"
	if _, err := q.saveUserKeys("wrong", "keys"); err == nil || !strings.Contains(err.Error(), "does not exist") {
		t.Fatalf("bad keys: %v", err)
	}
	q.mu.Lock()
	if q.keys.Access != "access1" || q.keys.Secret != "secret1" {
		t.Fatalf("bad keys replaced good keys: %+v", q.keys)
	}
	q.mu.Unlock()

	if _, err := q.saveUserKeys("access\nInjected: 1", "secret"); err == nil {
		t.Fatal("a newline in a key was accepted")
	}

	// Offline: archive.org gives no verdict, so the keys are saved for later.
	checkAuthURL = "http://127.0.0.1:1/?check_auth=1"
	if msg, err := q.saveUserKeys("access2", "secret2"); err != nil || !strings.Contains(msg, "couldn't be reached") {
		t.Fatalf("offline save: %q, %v", msg, err)
	}
}

func TestPCQueueDownloadsThenConsoleReusesIt(t *testing.T) {
	const size = 4096
	body := bytes.Repeat([]byte("x"), size)
	var mu sync.Mutex
	var authSeen []string
	var paths []string
	chunks := 0
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		var from, to int64
		fmt.Sscanf(r.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		if to >= size {
			to = size - 1
		}
		mu.Lock()
		authSeen = append(authSeen, r.Header.Get("Authorization"))
		paths = append(paths, r.URL.Path)
		if to-from > 0 {
			chunks++
		}
		mu.Unlock()
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, size))
		w.WriteHeader(http.StatusPartialContent)
		w.Write(body[from : to+1])
	}))
	defer srv.Close()
	oldArchive := archiveURL
	archiveURL = func(item, file string) string { return srv.URL + "/" + item + "/" + file }
	defer func() { archiveURL = oldArchive }()

	checkSrv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		fmt.Fprint(w, `{"authorized":true}`)
	}))
	defer checkSrv.Close()
	oldCheck := checkAuthURL
	checkAuthURL = checkSrv.URL
	defer func() { checkAuthURL = oldCheck }()

	dir, err := os.MkdirTemp("", "omni360helper-pc-test")
	if err != nil {
		t.Fatal(err)
	}
	defer os.RemoveAll(dir)
	s := newStore(dir, 2, 1<<30)
	q := newPcQueue(s, dir)
	go q.run()
	if _, err := q.saveUserKeys("access1", "secret1"); err != nil {
		t.Fatal(err)
	}

	g := embeddedCatalog.Games[0]
	name, added, err := q.enqueueGame(0)
	if err != nil || added != len(g.Files) {
		t.Fatalf("enqueueGame: %q %d %v", name, added, err)
	}
	deadline := time.Now().Add(15 * time.Second)
	for {
		st := q.snapshot()
		if len(st.Jobs) == 1 && st.Jobs[0].State == "ready" {
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("not ready in 15s: %+v", st)
		}
		time.Sleep(50 * time.Millisecond)
	}

	mu.Lock()
	if chunks == 0 {
		t.Fatal("nothing was downloaded from archive.org")
	}
	for _, a := range authSeen {
		if a != "LOW access1:secret1" {
			t.Fatalf("archive.org saw Authorization %q", a)
		}
	}
	wantPath := "/" + g.Files[0][0] + "/" + g.Files[0][1]
	foundPath := false
	for _, p := range paths {
		if p == wantPath {
			foundPath = true
		}
	}
	if !foundPath {
		t.Fatalf("archive.org paths %v, want %s", paths, wantPath)
	}
	chunksBeforeHandover := chunks
	mu.Unlock()

	// The Xbox switching on and installing the same game: its /fetch finds
	// the whole file already here, with no chunks fetched again.
	d, err := s.get(g.Files[0][0], g.Files[0][1], "")
	if err != nil {
		t.Fatal(err)
	}
	d.wantAll()
	sz, have := d.progress()
	if sz != size || have != size {
		t.Fatalf("console's copy: %d of %d bytes, want all %d", have, sz, size)
	}
	mu.Lock()
	if chunks != chunksBeforeHandover {
		t.Fatalf("the console's request fetched %d more chunks instead of using the PC's copy", chunks-chunksBeforeHandover)
	}
	mu.Unlock()

	// The queue survives a helper restart (an update restarts it), and the
	// local API needs the per-run token.
	token := "test-token"
	api := httptest.NewServer(newPcMux(q, nil, token))
	defer api.Close()
	resp, err := http.Get(api.URL + "/api/state?k=" + token)
	if err != nil {
		t.Fatal(err)
	}
	stateBody, err := io.ReadAll(resp.Body)
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if strings.Contains(string(stateBody), "secret1") || strings.Contains(string(stateBody), "access1") {
		t.Fatalf("the API returned the archive.org keys: %s", stateBody)
	}
	var st pcState
	if err := json.Unmarshal(stateBody, &st); err != nil {
		t.Fatalf("state from API: %v: %s", err, stateBody)
	}
	if !st.KeysSaved || len(st.Jobs) != 1 || st.Jobs[0].State != "ready" {
		t.Fatalf("state from API: %+v", st)
	}
	page, err := http.Get(api.URL + "/?k=" + token)
	if err != nil {
		t.Fatal(err)
	}
	page.Body.Close()
	if page.StatusCode != http.StatusOK || !strings.Contains(page.Header.Get("Content-Security-Policy"), "default-src 'none'") {
		t.Fatalf("local page: HTTP %d, CSP %q", page.StatusCode, page.Header.Get("Content-Security-Policy"))
	}
	noToken, err := http.Get(api.URL + "/api/state")
	if err != nil {
		t.Fatal(err)
	}
	noToken.Body.Close()
	if noToken.StatusCode != http.StatusForbidden {
		t.Fatalf("state without token: HTTP %d, want 403", noToken.StatusCode)
	}

	if reloaded := newPcQueue(s, dir); len(reloaded.snapshot().Jobs) != 1 || !reloaded.snapshot().KeysSaved {
		t.Fatalf("queue or keys lost on reload: %+v", reloaded.snapshot())
	}

	// Delete from PC removes the queue entry and the cached file.
	payload := fmt.Sprintf(`{"item":%q,"file":%q}`, g.Files[0][0], g.Files[0][1])
	resp, err = http.Post(api.URL+"/api/remove?k="+token, "application/json", strings.NewReader(payload))
	if err != nil {
		t.Fatal(err)
	}
	var result map[string]any
	json.NewDecoder(resp.Body).Decode(&result)
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK || result["ok"] != true {
		t.Fatalf("remove: HTTP %d %v", resp.StatusCode, result)
	}
	if len(q.snapshot().Jobs) != 0 {
		t.Fatalf("queue still has jobs after remove: %+v", q.snapshot())
	}
	path := s.cachePath(g.Files[0][0], g.Files[0][1])
	for i := 0; i < 60; i++ {
		if _, err := os.Stat(path); os.IsNotExist(err) {
			break
		}
		if i == 59 {
			t.Fatal("cached file was not deleted")
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func TestPCQueueForXboxAndDone(t *testing.T) {
	dir, err := os.MkdirTemp("", "omni360helper-pc-test")
	if err != nil {
		t.Fatal(err)
	}
	defer os.RemoveAll(dir)
	s := newStore(dir, 1, 1<<30)
	q := newPcQueue(s, dir)
	q.jobs = []*pcJob{
		{Name: "Minecraft Xbox 360 Edition", Item: "XBOX_360_XBLA", File: "Minecraft Xbox 360 Edition.rar", Size: 5, Done: true},
		{Name: "Not started", Item: "item", File: "waiting.rar"},
	}
	q.saveQueueLocked()
	if err := os.WriteFile(s.cachePath("XBOX_360_XBLA", "Minecraft Xbox 360 Edition.rar"), []byte("hello"), 0o644); err != nil {
		t.Fatal(err)
	}

	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, s, p, q, nil, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()

	unauth, err := http.Get(srv.URL + "/pc/queue")
	if err != nil {
		t.Fatal(err)
	}
	unauth.Body.Close()
	if unauth.StatusCode != http.StatusUnauthorized {
		t.Fatalf("/pc/queue without token: HTTP %d, want 401", unauth.StatusCode)
	}

	resp, err := http.Get(srv.URL + "/pc/queue?t=console-token")
	if err != nil {
		t.Fatal(err)
	}
	body, err := io.ReadAll(resp.Body)
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		t.Fatalf("/pc/queue: HTTP %d: %s", resp.StatusCode, body)
	}
	if strings.Contains(string(body), "secret") || strings.Contains(string(body), "access") {
		t.Fatalf("/pc/queue leaked keys: %s", body)
	}
	var listing struct {
		Games []pcXboxGame `json:"games"`
	}
	if err := json.Unmarshal(body, &listing); err != nil {
		t.Fatalf("/pc/queue JSON: %v: %s", err, body)
	}
	if len(listing.Games) != 1 || listing.Games[0].Name != "Minecraft Xbox 360 Edition" ||
		listing.Games[0].Item != "XBOX_360_XBLA" || listing.Games[0].File != "Minecraft Xbox 360 Edition.rar" ||
		listing.Games[0].Size != 5 {
		t.Fatalf("/pc/queue games = %+v", listing.Games)
	}

	// Console installs it: the queue entry and cached file both go.
	doneURL := srv.URL + "/pc/done?t=console-token&item=XBOX_360_XBLA&file=Minecraft%20Xbox%20360%20Edition.rar"
	resp, err = http.Get(doneURL)
	if err != nil {
		t.Fatal(err)
	}
	doneBody, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK || string(doneBody) != "removed" {
		t.Fatalf("/pc/done: HTTP %d %q, want 200 removed", resp.StatusCode, doneBody)
	}
	if jobs := q.snapshot().Jobs; len(jobs) != 1 || jobs[0].Name != "Not started" {
		t.Fatalf("queue after done: %+v", jobs)
	}
	path := s.cachePath("XBOX_360_XBLA", "Minecraft Xbox 360 Edition.rar")
	for i := 0; i < 60; i++ {
		if _, err := os.Stat(path); os.IsNotExist(err) {
			break
		}
		if i == 59 {
			t.Fatal("cached file was not deleted after the console installed it")
		}
		time.Sleep(50 * time.Millisecond)
	}
	resp, err = http.Get(doneURL)
	if err != nil {
		t.Fatal(err)
	}
	again, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != http.StatusOK || string(again) != "none" {
		t.Fatalf("/pc/done again: HTTP %d %q, want 200 none", resp.StatusCode, again)
	}
}

func TestPCQueueNeedsKeys(t *testing.T) {
	dir, err := os.MkdirTemp("", "omni360helper-pc-test")
	if err != nil {
		t.Fatal(err)
	}
	defer os.RemoveAll(dir)
	q := newPcQueue(newStore(dir, 1, 1<<30), dir)
	api := httptest.NewServer(newPcMux(q, nil, "tok"))
	defer api.Close()
	resp, err := http.Post(api.URL+"/api/queue?k=tok", "application/json", strings.NewReader(`{"id":0}`))
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusBadRequest {
		t.Fatalf("queue without keys: HTTP %d, want 400", resp.StatusCode)
	}
	var result map[string]any
	json.NewDecoder(resp.Body).Decode(&result)
	if !strings.Contains(fmt.Sprint(result["message"]), "keys") {
		t.Fatalf("message = %v", result["message"])
	}
	if len(q.snapshot().Jobs) != 0 {
		t.Fatal("a game was queued without keys")
	}
}
