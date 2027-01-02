package main

import (
	"bytes"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"
)

func TestConsoleStatusRequiresTokenAndStoresReport(t *testing.T) {
	liveStatus = newConsoleStatus()
	dir := t.TempDir()
	s := newStore(dir, 1, 1<<20)
	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}}
	mux := http.NewServeMux()
	registerHandlers(mux, s, p, newPcQueue(s, dir), nil, nil)
	srv := httptest.NewServer(mux)
	defer srv.Close()

	denied, err := http.Post(srv.URL+"/pc/console/status", "application/json", bytes.NewReader([]byte(`{}`)))
	if err != nil {
		t.Fatal(err)
	}
	denied.Body.Close()
	if denied.StatusCode != http.StatusUnauthorized {
		t.Fatalf("status without token: %d", denied.StatusCode)
	}

	getDenied, err := http.Get(srv.URL + "/pc/console/status?t=console-token")
	if err != nil {
		t.Fatal(err)
	}
	getDenied.Body.Close()
	if getDenied.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("GET status: %d", getDenied.StatusCode)
	}

	bad, err := http.Post(srv.URL+"/pc/console/status?t=console-token", "application/json", bytes.NewReader([]byte(`{`)))
	if err != nil {
		t.Fatal(err)
	}
	bad.Body.Close()
	if bad.StatusCode != http.StatusBadRequest {
		t.Fatalf("bad JSON: %d", bad.StatusCode)
	}

	body := `{"phase":"downloading","phaseText":"Downloading","title":"Halo 3","progress":42,"consoleBytesPerSec":8500000,"queue":[{"name":"Halo 3","kind":"Store game","state":"active","progress":42,"viaPc":true},{"name":"Fable II","kind":"Store game","state":"waiting","progress":0}]}`
	resp, err := http.Post(srv.URL+"/pc/console/status?t=console-token", "application/json", bytes.NewReader([]byte(body)))
	if err != nil {
		t.Fatal(err)
	}
	got, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if resp.StatusCode != 200 || string(got) != "ok" {
		t.Fatalf("post: %d %q", resp.StatusCode, got)
	}

	pagePairing, pageStore = p, s
	api := httptest.NewServer(newPcMux(newPcQueue(s, dir), nil, "tok"))
	defer api.Close()

	noKey, err := http.Get(api.URL + "/api/console/status")
	if err != nil {
		t.Fatal(err)
	}
	noKey.Body.Close()
	if noKey.StatusCode != http.StatusForbidden {
		t.Fatalf("page status without k: %d", noKey.StatusCode)
	}

	page, err := http.Get(api.URL + "/api/console/status?k=tok")
	if err != nil {
		t.Fatal(err)
	}
	raw, _ := io.ReadAll(page.Body)
	page.Body.Close()
	if page.StatusCode != 200 {
		t.Fatalf("page status: %d %s", page.StatusCode, raw)
	}
	var view consoleStatusView
	if err := json.Unmarshal(raw, &view); err != nil {
		t.Fatal(err)
	}
	if !view.Telemetry || view.Title != "Halo 3" || view.Progress != 42 || view.ConsoleBytesPerSec != 8500000 {
		t.Fatalf("view %+v", view)
	}
	if len(view.Queue) != 2 || view.Queue[0].Name != "Halo 3" || !view.Queue[0].ViaPc || view.Queue[1].State != "waiting" {
		t.Fatalf("queue %+v", view.Queue)
	}
	if !view.Connected {
		t.Fatalf("expected connected after a token request: %+v", view)
	}
	if view.IP == "" {
		t.Fatalf("expected console IP after a token request: %+v", view)
	}
}

func TestConsoleStatusStaleAndFallback(t *testing.T) {
	now := time.Date(2026, 12, 28, 4, 0, 0, 0, time.UTC)
	st := newConsoleStatus()
	st.now = func() time.Time { return now }
	p := &pairing{ID: "pc", Tokens: map[string]string{"t": "now"}}

	view := st.snapshot(p, nil)
	if view.Connected || !view.Stale || view.Phase != "offline" {
		t.Fatalf("never seen: %+v", view)
	}

	p.seenAt = now
	p.seenFrom = "192.168.1.20"
	st.takeReport(consoleReport{Phase: "converting", PhaseText: "Converting to GOD", Title: "Halo", Progress: 10})
	view = st.snapshot(p, nil)
	if !view.Connected || !view.Telemetry || view.Title != "Halo" || view.IP != "192.168.1.20" {
		t.Fatalf("fresh: %+v", view)
	}

	now = now.Add(45 * time.Second)
	view = st.snapshot(p, nil)
	if view.Connected || !view.Stale || view.Telemetry || view.Phase != "offline" {
		t.Fatalf("stale: %+v", view)
	}
	if view.LastSeenAgoSec < 45 {
		t.Fatalf("last seen ago %d", view.LastSeenAgoSec)
	}

	// Older console: still checking in, no telemetry. Fall back to served bytes.
	p.seenAt = now
	st.noteServed(3 << 20)
	st.servedAt = now.Add(-2 * time.Second)
	st.servedLast = 0
	view = st.snapshot(p, nil)
	if !view.Connected || view.Telemetry {
		t.Fatalf("fallback connected: %+v", view)
	}
	if view.ServedBytesPerSec <= 0 || view.ConsoleBytesPerSec <= 0 {
		t.Fatalf("fallback speed: %+v", view)
	}
	if view.Phase != "downloading" {
		t.Fatalf("fallback phase %s", view.Phase)
	}
}

func TestConsoleStatusPcSpeedAndQueueJSON(t *testing.T) {
	liveStatus = newConsoleStatus()
	dir := t.TempDir()
	s := newStore(dir, 1, 1<<20)
	s.received.Store(8 << 20)
	// Prime the tray speed sampler, then add more bytes.
	_ = s.speed()
	time.Sleep(600 * time.Millisecond)
	s.received.Add(4 << 20)

	p := &pairing{ID: "pc", Tokens: map[string]string{"console-token": "now"}, seenAt: time.Now(), seenFrom: "10.0.0.8"}
	liveStatus.takeReport(consoleReport{
		Phase: "extracting", PhaseText: "Extracting", Title: "DLC pack", Progress: 70,
		Queue: []consoleQueueItem{{Name: "DLC pack", Kind: "DLC", State: "active", Progress: 70}},
	})
	view := liveStatus.snapshot(p, s)
	if view.PcBytesPerSec <= 0 {
		t.Fatalf("pc speed %d", view.PcBytesPerSec)
	}
	if view.ConsoleBytesPerSec != 0 {
		t.Fatalf("console speed should stay at the report's 0 when nothing was served: %+v", view)
	}
	b, err := json.Marshal(view)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Contains(b, []byte(`"DLC pack"`)) || !bytes.Contains(b, []byte(`"queue"`)) {
		t.Fatalf("serialized %s", b)
	}
}

func TestConsoleStatusServedBytesCountTowardConsoleSpeed(t *testing.T) {
	now := time.Date(2026, 12, 28, 5, 0, 0, 0, time.UTC)
	st := newConsoleStatus()
	st.now = func() time.Time { return now }
	p := &pairing{ID: "pc", Tokens: map[string]string{"t": "now"}, seenAt: now, seenFrom: "10.0.0.9"}

	st.takeReport(consoleReport{Phase: "downloading", PhaseText: "Downloading", Title: "Halo 3", Progress: 12})
	st.noteServed(5 << 20)
	st.servedAt = now.Add(-2 * time.Second)
	st.servedLast = 0
	view := st.snapshot(p, nil)
	if !view.Telemetry {
		t.Fatalf("expected telemetry: %+v", view)
	}
	if view.ServedBytesPerSec <= 0 || view.ConsoleBytesPerSec <= 0 {
		t.Fatalf("served fallback while telemetry reports 0 console speed: %+v", view)
	}
}
