package main

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"testing"
	"time"
)

func TestParseGuideTelemetry(t *testing.T) {
	q := url.Values{
		"title_id":  {"4d5307e6"},
		"session":   {"125"},
		"total":     {"3600"},
		"starts":    {"7"},
		"temp_cpu":  {"585"},
		"temp_gpu":  {"510"},
		"temp_mem":  {"490"},
		"temp_case": {"410"},
	}
	st, ok := parseGuideTelemetry(q)
	if !ok || st.TitleID != "4D5307E6" || !st.Playtime || st.SessionSeconds != 125 || st.TotalSeconds != 3600 ||
		st.Starts != 7 || st.TempCPUTenths != 585 || st.TempGPUTenths != 510 ||
		st.TempMemTenths != 490 || st.TempCaseTenths != 410 {
		t.Fatalf("telemetry = %+v, ok=%v", st, ok)
	}

	// play-time off omits playtime values; outside a game title is zero.
	st, ok = parseGuideTelemetry(url.Values{"title_id": {"00000000"}})
	if !ok || st.TitleID != "00000000" || st.Playtime || st.SessionSeconds != 0 || st.TotalSeconds != 0 || st.Starts != 0 {
		t.Fatalf("empty telemetry = %+v, ok=%v", st, ok)
	}
	if st.TempCPUTenths != 0 {
		t.Fatalf("absent temp was filled: %+v", st)
	}

	for _, q := range []url.Values{
		{},
		{"title_id": {"1234"}},
		{"title_id": {"ZZZZZZZZ"}},
		{"title_id": {"4D5307E6"}, "session": {"999"}, "total": {"100"}, "starts": {"1"}},
		{"title_id": {"4D5307E6"}, "session": {"-1"}, "total": {"100"}, "starts": {"1"}},
	} {
		got, ok := parseGuideTelemetry(q)
		if !ok {
			continue
		}
		if got.TitleID == "1234" || got.TitleID == "ZZZZZZZZ" {
			t.Fatalf("bad title accepted: %+v", got)
		}
		if got.Playtime || got.SessionSeconds != 0 || got.TotalSeconds != 0 || got.Starts != 0 {
			t.Fatalf("bad playtime accepted for %v: %+v", q, got)
		}
	}
	if got, ok := parseGuideTelemetry(url.Values{"title_id": {"4D5307E6"}, "temp_cpu": {"9999"}}); !ok || got.TempCPUTenths != 0 {
		t.Fatalf("temperature out of range should be ignored, not fail the poll: %+v, %v", got, ok)
	}
}

func TestGuideLiveSeparateFromHelloAndFreshness(t *testing.T) {
	p := &pairing{ID: "abcd1234", Tokens: map[string]string{"ctok": "now"}}
	mux := http.NewServeMux()
	power := newDashPowerQueue()
	mux.HandleFunc("/api/guide/live", handleDashGuideLive(p, power))
	srv := httptest.NewServer(mux)
	defer srv.Close()

	for _, path := range []string{"/api/guide/live?title_id=4D5307E6", "/api/guide/live?title_id=4D5307E6&t=wrong"} {
		resp, err := http.Get(srv.URL + path)
		if err != nil {
			t.Fatal(err)
		}
		resp.Body.Close()
		if resp.StatusCode != http.StatusUnauthorized {
			t.Fatalf("%s: HTTP %d, want 401", path, resp.StatusCode)
		}
	}

	resp, err := http.Get(srv.URL + "/api/guide/live?t=ctok&title_id=4D5307E6&session=10&total=100&starts=2&temp_cpu=585")
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		t.Fatalf("poll: HTTP %d", resp.StatusCode)
	}
	var reply struct {
		OK      bool              `json:"ok"`
		Command *dashPowerCommand `json:"command"`
	}
	if err := json.NewDecoder(resp.Body).Decode(&reply); err != nil || !reply.OK || reply.Command != nil {
		t.Fatalf("poll reply = %+v, %v", reply, err)
	}

	// The poll must not mark /hello as seen or invent its protocol/version.
	st := p.consoleStatus()
	if st.Connected || st.Version != "" || st.Protocol != 0 {
		t.Fatalf("guide poll changed /hello state: %+v", st)
	}
	if st.Guide == nil || st.Guide.TitleID != "4D5307E6" || !st.Guide.Playtime || st.Guide.SessionSeconds != 10 ||
		st.Guide.TotalSeconds != 100 || st.Guide.Starts != 2 || st.Guide.TempCPUTenths != 585 {
		t.Fatalf("guide status = %+v", st.Guide)
	}

	// A bare /hello updates the console's check-in but leaves Guide telemetry alone.
	p.allowed(httptest.NewRequest(http.MethodGet, "/hello?t=ctok&p=2&v=0.45.0", nil))
	st = p.consoleStatus()
	if !st.Connected || st.Version != "0.45.0" || st.Guide == nil || st.Guide.TitleID != "4D5307E6" {
		t.Fatalf("after hello: %+v", st)
	}

	p.mu.Lock()
	p.seenGuideAt = time.Now().Add(-dashGuideFresh - time.Second)
	p.mu.Unlock()
	if st := p.consoleStatus(); st.Guide != nil {
		t.Fatalf("stale guide telemetry shown: %+v", st.Guide)
	}
}

func TestPowerQueueDeliverOnceAndExpiry(t *testing.T) {
	now := time.Unix(1000, 0)
	q := &dashPowerQueue{now: func() time.Time { return now }}
	cmd, err := q.enqueue("restart")
	if err != nil || cmd.ID == "" || cmd.Action != "restart" {
		t.Fatalf("enqueue = %+v, %v", cmd, err)
	}
	if _, err := q.enqueue("poweroff"); err == nil {
		t.Fatal("second pending command accepted")
	}
	if _, err := q.enqueue("exec"); err == nil {
		t.Fatal("unknown action accepted")
	}
	got := q.take()
	if got == nil || got.ID != cmd.ID || got.Action != "restart" {
		t.Fatalf("take = %+v", got)
	}
	if again := q.take(); again != nil {
		t.Fatalf("command delivered twice: %+v", again)
	}
	if _, err := q.enqueue("poweroff"); err != nil {
		t.Fatalf("re-enqueue failed: %v", err)
	}
	now = now.Add(dashPowerTTL + time.Second)
	if got := q.take(); got != nil {
		t.Fatalf("expired command delivered: %+v", got)
	}
	if _, err := q.enqueue("poweroff"); err != nil {
		t.Fatalf("enqueue after expiry failed: %v", err)
	}
}

func TestGuideLiveDeliversPowerCommandOnlyToPairedConsole(t *testing.T) {
	p := &pairing{ID: "abcd1234", Tokens: map[string]string{"ctok": "now"}}
	q := &dashPowerQueue{now: time.Now}
	mux := http.NewServeMux()
	mux.HandleFunc("/api/guide/live", handleDashGuideLive(p, q))
	srv := httptest.NewServer(mux)
	defer srv.Close()

	if _, err := q.enqueue("poweroff"); err != nil {
		t.Fatal(err)
	}
	// A wrong token must not consume the queued command.
	bad, err := http.Get(srv.URL + "/api/guide/live?t=wrong&title_id=4D5307E6")
	if err != nil {
		t.Fatal(err)
	}
	bad.Body.Close()
	if bad.StatusCode != http.StatusUnauthorized {
		t.Fatalf("wrong token HTTP %d", bad.StatusCode)
	}

	for want := 1; want <= 2; want++ {
		resp, err := http.Get(srv.URL + "/api/guide/live?t=ctok&title_id=4D5307E6")
		if err != nil {
			t.Fatal(err)
		}
		var reply struct {
			OK      bool              `json:"ok"`
			Command *dashPowerCommand `json:"command"`
		}
		err = json.NewDecoder(resp.Body).Decode(&reply)
		resp.Body.Close()
		if err != nil || !reply.OK {
			t.Fatalf("poll %d: %+v, %v", want, reply, err)
		}
		if want == 1 {
			if reply.Command == nil || reply.Command.Action != "poweroff" || reply.Command.ID == "" {
				t.Fatalf("first poll command = %+v", reply.Command)
			}
		} else if reply.Command != nil {
			t.Fatalf("command replayed on second poll: %+v", reply.Command)
		}
	}
}

func TestDashPowerEndpointChecksStateAndDelivers(t *testing.T) {
	p := &pairing{ID: "abcd1234", Tokens: map[string]string{"ctok": "now"}}
	q := newDashPowerQueue()
	mux := http.NewServeMux()
	mux.HandleFunc("/api/dash/power", dashGuard(fixedDashAuth("dtok"), http.MethodPost, handleDashPower(p, q)))
	mux.HandleFunc("/api/guide/live", handleDashGuideLive(p, q))
	srv := httptest.NewServer(mux)
	defer srv.Close()

	post := func(body string) (int, map[string]any) {
		req, err := http.NewRequest(http.MethodPost, srv.URL+"/api/dash/power?k=dtok", strings.NewReader(body))
		if err != nil {
			t.Fatal(err)
		}
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		var out map[string]any
		_ = json.NewDecoder(resp.Body).Decode(&out)
		return resp.StatusCode, out
	}

	if code, out := post(`{"action":"exec"}`); code != http.StatusBadRequest || out["code"] != "bad_action" {
		t.Fatalf("bad action = %d %+v", code, out)
	}

	// No live telemetry yet: reject before queueing.
	if code, out := post(`{"action":"restart"}`); code != http.StatusConflict || out["code"] != "not_ready" {
		t.Fatalf("no telemetry restart = %d %+v", code, out)
	}

	// Older plugin on dashboard (HomePower false): refuse before queueing so phone does not hang.
	p.recordGuide("ctok", &dashGuideStatus{TitleID: "00000000", HomePower: false})
	if code, out := post(`{"action":"restart"}`); code != http.StatusConflict || out["code"] != "not_in_game" {
		t.Fatalf("old plugin dashboard restart = %d %+v", code, out)
	}
	if pv, ok := parseGuideTelemetry(url.Values{"title_id": {"00000000"}}); !ok || pv.HomePower {
		t.Fatalf("no pwv should not set HomePower: %+v %v", pv, ok)
	}
	if pv, ok := parseGuideTelemetry(url.Values{"title_id": {"00000000"}, "pwv": {"2"}}); !ok || !pv.HomePower {
		t.Fatalf("pwv=2 should set HomePower: %+v %v", pv, ok)
	}

	// Updated plugin (pwv>=2) on dashboard says title 0: accepted and delivered on next poll.
	p.recordGuide("ctok", &dashGuideStatus{TitleID: "00000000", HomePower: true})
	code, out := post(`{"action":"poweroff"}`)
	if code != http.StatusOK || out["ok"] != true || out["action"] != "poweroff" {
		t.Fatalf("dashboard poweroff = %d %+v", code, out)
	}
	dpr, err := http.Get(srv.URL + "/api/guide/live?t=ctok&title_id=00000000")
	if err != nil {
		t.Fatal(err)
	}
	var dlive struct {
		Command *dashPowerCommand `json:"command"`
	}
	if err := json.NewDecoder(dpr.Body).Decode(&dlive); err != nil || dlive.Command == nil || dlive.Command.Action != "poweroff" {
		dpr.Body.Close()
		t.Fatalf("dashboard live command = %+v, %v", dlive.Command, err)
	}
	dpr.Body.Close()

	// In a game, a valid command is accepted and delivered on the next poll.
	p.recordGuide("ctok", &dashGuideStatus{TitleID: "4D5307E6"})
	code, out = post(`{"action":"restart"}`)
	if code != http.StatusOK || out["ok"] != true || out["action"] != "restart" || out["id"] == "" ||
		out["expires_in_seconds"] != float64(20) {
		t.Fatalf("queue restart = %d %+v", code, out)
	}
	if code, out := post(`{"action":"poweroff"}`); code != http.StatusConflict || out["code"] != "power_pending" {
		t.Fatalf("second command = %d %+v", code, out)
	}
	pr, err := http.Get(srv.URL + "/api/guide/live?t=ctok&title_id=4D5307E6")
	if err != nil {
		t.Fatal(err)
	}
	defer pr.Body.Close()
	var live struct {
		Command *dashPowerCommand `json:"command"`
	}
	if err := json.NewDecoder(pr.Body).Decode(&live); err != nil || live.Command == nil || live.Command.Action != "restart" {
		t.Fatalf("live command = %+v, %v", live.Command, err)
	}
}

func TestDashPowerRejectsUnpaired(t *testing.T) {
	p := &pairing{ID: "abcd1234", Tokens: map[string]string{}}
	q := newDashPowerQueue()
	mux := http.NewServeMux()
	mux.HandleFunc("/api/dash/power", dashGuard(fixedDashAuth("dtok"), http.MethodPost, handleDashPower(p, q)))
	srv := httptest.NewServer(mux)
	defer srv.Close()
	req, _ := http.NewRequest(http.MethodPost, srv.URL+"/api/dash/power?k=dtok", strings.NewReader(`{"action":"poweroff"}`))
	resp, err := http.DefaultClient.Do(req)
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusConflict {
		t.Fatalf("unpaired power HTTP %d", resp.StatusCode)
	}
}
