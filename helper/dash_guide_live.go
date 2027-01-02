package main

import (
	"crypto/subtle"
	"errors"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	dashGuideFresh = 5 * time.Second
	// Power commands are best-effort: if the console does not poll before the
	// deadline, OmniDash asks the user to retry rather than replaying an old one.
	dashPowerTTL = 20 * time.Second
)

// dashGuideStatus is telemetry from GuidePlugin's outbound poll. Temperatures
// are tenths of a degree so the phone does not lose the SMC reading's precision.
type dashGuideStatus struct {
	TitleID        string `json:"title_id"`
	HomePower      bool   `json:"home_power,omitempty"` // pwv=2 in poll: accepts power commands on dashboard too
	Playtime       bool   `json:"playtime,omitempty"`
	SessionSeconds int64  `json:"session_seconds"`
	TotalSeconds   int64  `json:"total_seconds"`
	Starts         int64  `json:"starts"`
	TempCPUTenths  int    `json:"temp_cpu_tenths,omitempty"`
	TempGPUTenths  int    `json:"temp_gpu_tenths,omitempty"`
	TempMemTenths  int    `json:"temp_mem_tenths,omitempty"`
	TempCaseTenths int    `json:"temp_case_tenths,omitempty"`
}

func parseGuideHexTitle(raw string) (string, bool) {
	s := strings.ToUpper(strings.TrimSpace(raw))
	if len(s) != 8 {
		return "", false
	}
	if _, err := strconv.ParseUint(s, 16, 32); err != nil {
		return "", false
	}
	return s, true
}

// parseGuideTelemetry validates the GuidePlugin poll. Missing playtime fields
// mean play-time is off (or no game is running); they are reported as zeroes.
func parseGuideTelemetry(q url.Values) (*dashGuideStatus, bool) {
	title, ok := parseGuideHexTitle(q.Get("title_id"))
	if !ok {
		return nil, false
	}
	out := &dashGuideStatus{TitleID: title}
	if pv, ok := dashInt(q, "pwv"); ok && pv >= 2 {
		out.HomePower = true
	}

	// Playtime fields are omitted while play-time is off or outside a game.
	// Only a complete, consistent triple is shown; a damaged one is ignored.
	session, sok := dashInt(q, "session")
	total, tok := dashInt(q, "total")
	starts, nok := dashInt(q, "starts")
	const maxSession = int64(10 * 365 * 24 * 60 * 60)
	const maxTotal = int64(100 * 365 * 24 * 60 * 60)
	if sok && tok && nok && session >= 0 && total >= 0 && starts >= 0 &&
		session <= total && total <= maxTotal && session <= maxSession && starts <= 10_000_000 {
		out.Playtime = true
		out.SessionSeconds = session
		out.TotalSeconds = total
		out.Starts = starts
	}

	setTemp := func(dst *int, key string) {
		if n, ok := dashInt(q, key); ok && n >= -400 && n <= 1500 {
			*dst = int(n)
		}
	}
	setTemp(&out.TempCPUTenths, "temp_cpu")
	setTemp(&out.TempGPUTenths, "temp_gpu")
	setTemp(&out.TempMemTenths, "temp_mem")
	setTemp(&out.TempCaseTenths, "temp_case")
	return out, true
}

func (p *pairing) checkConsoleTokenLocked(token string) bool {
	if token == "" {
		return false
	}
	ok := false
	for paired := range p.Tokens {
		if len(paired) == len(token) &&
			subtle.ConstantTimeCompare([]byte(paired), []byte(token)) == 1 {
			ok = true
		}
	}
	return ok
}

// recordGuide stores a telemetry snapshot without changing /hello's seenAt,
// seenProtocol or seenVersion. Only a paired console token may update it.
func (p *pairing) recordGuide(token string, st *dashGuideStatus) bool {
	if p == nil || st == nil {
		return false
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	if !p.checkConsoleTokenLocked(token) {
		return false
	}
	p.seenGuideAt = time.Now()
	copy := *st
	p.seenGuide = &copy
	return true
}

// guideStatusLocked must be called with p.mu held.
func (p *pairing) guideStatusLocked(now time.Time) *dashGuideStatus {
	if p.seenGuide == nil || p.seenGuideAt.IsZero() {
		return nil
	}
	age := now.Sub(p.seenGuideAt)
	if age < 0 || age > dashGuideFresh {
		return nil
	}
	copy := *p.seenGuide
	return &copy
}

// registerGuideLiveRoutes wires GuidePlugin's outbound poll and the OmniDash
// endpoints for power commands and screenshots. The console uses its pairing
// token; the phone uses only the helper's dash token.
func registerGuideLiveRoutes(mux *http.ServeMux, p *pairing, auth dashAuth, consoleAddr func() string) {
	power := newDashPowerQueue()
	mux.HandleFunc("/api/guide/live", handleDashGuideLive(p, power))
	mux.HandleFunc("/api/dash/power", dashGuard(auth, http.MethodPost, handleDashPower(p, power)))
	mux.HandleFunc("/api/dash/screenshot", dashGuard(auth, http.MethodGet, handleDashScreenshot(consoleAddr)))
}

func handleDashPower(p *pairing, q *dashPowerQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Action string `json:"action"`
		}
		if !decodeDashBody(w, r, 1024, &in) {
			return
		}
		action := strings.ToLower(strings.TrimSpace(in.Action))
		if action != "restart" && action != "poweroff" {
			writeDashErr(w, http.StatusBadRequest, "bad_action", "Action must be restart or poweroff.")
			return
		}
		if p == nil || q == nil {
			writeDashErr(w, http.StatusServiceUnavailable, "not_ready", "Console control is not ready.")
			return
		}
		st := p.consoleStatus()
		if !st.Paired {
			writeDashErr(w, http.StatusConflict, "unpaired", "Pair Omni360 with this helper first.")
			return
		}
		// A fresh GuidePlugin poll (within dashGuideFresh) proves the live channel
		// is up both on the dashboard (title 0) and in a game. Refuse before
		// queueing when live telemetry is stale or guide-live is off.
		if st.Guide == nil {
			writeDashErr(w, http.StatusConflict, "not_ready", "The console isn't reporting. Turn on Live status for OmniDash in Omni360, under Settings, In game.")
			return
		}
		// An older plugin without pwv>=2 ignores commands outside a game; refuse
		// before queueing so the phone never waits on a command that won't run.
		if st.Guide.TitleID == "00000000" && !st.Guide.HomePower {
			writeDashErr(w, http.StatusConflict, "not_in_game", "The console's Omni360 is too old to do that outside a game. Update it, then turn the console off and on.")
			return
		}
		cmd, err := q.enqueue(action)
		if err != nil {
			writeDashErr(w, http.StatusConflict, "power_pending", err.Error())
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{
			"ok":                 true,
			"id":                 cmd.ID,
			"action":             cmd.Action,
			"expires_in_seconds": int(dashPowerTTL / time.Second),
		})
	}
}

// handleDashGuideLive is the console's outbound poll. The reply carries at
// most one queued power command; taking it consumes it even if the console
// never receives the HTTP response, which is why OmniDash waits for the
// console to actually go Offline or restart before reporting success.
func handleDashGuideLive(p *pairing, q *dashPowerQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		if p == nil {
			http.Error(w, "not paired", http.StatusUnauthorized)
			return
		}
		st, ok := parseGuideTelemetry(r.URL.Query())
		if !ok {
			http.Error(w, "bad telemetry", http.StatusBadRequest)
			return
		}
		if !p.recordGuide(r.URL.Query().Get("t"), st) {
			http.Error(w, "not paired", http.StatusUnauthorized)
			return
		}
		var cmd *dashPowerCommand
		if q != nil {
			cmd = q.take()
		}
		writeDashJSON(w, http.StatusOK, struct {
			OK      bool              `json:"ok"`
			Command *dashPowerCommand `json:"command"`
		}{OK: true, Command: cmd})
	}
}

type dashPowerCommand struct {
	ID     string `json:"id"`
	Action string `json:"action"`
}

type dashPowerQueue struct {
	mu      sync.Mutex
	now     func() time.Time
	pending *dashPowerCommand
	expires time.Time
}

func newDashPowerQueue() *dashPowerQueue {
	return &dashPowerQueue{now: time.Now}
}

func (q *dashPowerQueue) nowTime() time.Time {
	if q.now != nil {
		return q.now()
	}
	return time.Now()
}

func (q *dashPowerQueue) enqueue(action string) (dashPowerCommand, error) {
	if action != "restart" && action != "poweroff" {
		return dashPowerCommand{}, errors.New("action must be restart or poweroff")
	}
	q.mu.Lock()
	defer q.mu.Unlock()
	now := q.nowTime()
	if q.pending != nil && now.Before(q.expires) {
		return dashPowerCommand{}, errors.New("a power command is already waiting for the console")
	}
	q.pending = &dashPowerCommand{ID: randomHex(8), Action: action}
	q.expires = now.Add(dashPowerTTL)
	return *q.pending, nil
}

func (q *dashPowerQueue) take() *dashPowerCommand {
	q.mu.Lock()
	defer q.mu.Unlock()
	if q.pending == nil {
		return nil
	}
	if !q.nowTime().Before(q.expires) {
		q.pending = nil
		q.expires = time.Time{}
		return nil
	}
	cmd := *q.pending
	q.pending = nil
	q.expires = time.Time{}
	return &cmd
}
