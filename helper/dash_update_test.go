package main

import (
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func TestDashHelperSelfUpdateRouteGuardsAndBusy(t *testing.T) {
	u := newUpdater()
	u.busy = true // pretend an update is already running so no network/disk work happens
	mux := http.NewServeMux()
	registerDashHelperUpdateRoute(mux, fixedDashAuth("tok"), u, &app{})
	srv := httptest.NewServer(mux)
	defer srv.Close()

	// Wrong token -> 401, GET -> 405, POST with token -> 200 started:false.
	r, _ := http.Post(srv.URL+"/api/dash/update/helper?k=bad", "application/json", strings.NewReader("{}"))
	io.Copy(io.Discard, r.Body)
	r.Body.Close()
	if r.StatusCode != http.StatusUnauthorized {
		t.Fatalf("bad token status %d, want 401", r.StatusCode)
	}
	r, _ = http.Get(srv.URL + "/api/dash/update/helper?k=tok")
	io.Copy(io.Discard, r.Body)
	r.Body.Close()
	if r.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("GET helper update status %d, want 405", r.StatusCode)
	}
	r, _ = http.Post(srv.URL+"/api/dash/update/helper?k=tok", "application/json", strings.NewReader("{}"))
	b, _ := io.ReadAll(r.Body)
	r.Body.Close()
	if r.StatusCode != http.StatusOK || !strings.Contains(string(b), `"started":false`) || !strings.Contains(string(b), `"ok":true`) {
		t.Fatalf("busy helper response unexpected: %d %s", r.StatusCode, string(b))
	}

	// Inactive access and wrong token must not reach the updater.
	muxOff := http.NewServeMux()
	uOff := newUpdater()
	registerDashHelperUpdateRoute(muxOff, fixedDashAuth(""), uOff, &app{})
	srvOff := httptest.NewServer(muxOff)
	defer srvOff.Close()
	r, _ = http.Post(srvOff.URL+"/api/dash/update/helper?k=", "application/json", strings.NewReader("{}"))
	io.Copy(io.Discard, r.Body)
	r.Body.Close()
	if r.StatusCode != http.StatusNotFound {
		t.Fatalf("inactive helper update status %d, want 404", r.StatusCode)
	}
}
