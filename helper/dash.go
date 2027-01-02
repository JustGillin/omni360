package main

import (
	"bufio"
	"errors"
	"io"
	"net"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"sync"
	"time"
)

// dashStatus is the contract the OmniDash Android app reads from
// GET /api/dash/status?k=<token>.
type dashStatus struct {
	OK        bool              `json:"ok"`
	Helper    dashHelperStatus  `json:"helper"`
	Console   dashConsoleStatus `json:"console"`
	Queue     dashQueueStatus   `json:"queue"`
	KeysSaved bool              `json:"keys_saved"`
}

type dashHelperStatus struct {
	ID       string `json:"id"`
	Version  string `json:"version"`
	Protocol int    `json:"protocol"`
}

type dashConsoleStatus struct {
	Paired    bool             `json:"paired"`
	Connected bool             `json:"connected"`
	Address   string           `json:"address"`
	Version   string           `json:"version"`
	Protocol  int              `json:"protocol"`
	Title     string           `json:"title,omitempty"`
	Memory    *dashMemory      `json:"memory,omitempty"`
	Temps     *dashTemps       `json:"temps,omitempty"`
	Guide     *dashGuideStatus `json:"guide,omitempty"`
}

// dashMemory is the RAM reading a console sends with its check-in, in MB.
type dashMemory struct {
	FreeMB  int64 `json:"free_mb"`
	TotalMB int64 `json:"total_mb"`
}

// dashTemps are the four SMC sensors Omni360 reports, in degrees Celsius.
type dashTemps struct {
	CPU  int `json:"cpu,omitempty"`
	GPU  int `json:"gpu,omitempty"`
	Mem  int `json:"mem,omitempty"`
	Case int `json:"case,omitempty"`
}

type dashQueueStatus struct {
	Total       int           `json:"total"`
	Waiting     int           `json:"waiting"`
	Downloading int           `json:"downloading"`
	Xbox        int           `json:"xbox"`
	Ready       int           `json:"ready"`
	Missing     int           `json:"missing"`
	Failed      int           `json:"failed"`
	Current     *dashQueueJob `json:"current,omitempty"`
}

type dashQueueJob struct {
	Name  string `json:"name"`
	Item  string `json:"item"`
	File  string `json:"file"`
	Size  int64  `json:"size"`
	Have  int64  `json:"have"`
	State string `json:"state"`
}

// consoleStatus reports what the console last told the helper, in one locked
// snapshot so the app never sees halves of two different check-ins.
func (p *pairing) consoleStatus() dashConsoleStatus {
	p.mu.Lock()
	defer p.mu.Unlock()
	connected := !p.seenAt.IsZero() && time.Since(p.seenAt) < 30*time.Second
	out := dashConsoleStatus{
		Paired:    len(p.Tokens) > 0,
		Connected: connected,
		Address:   p.seenFrom,
		Version:   p.seenVersion,
		Protocol:  p.seenProtocol,
	}
	// Memory and temperatures come from the console's /hello check-in; they
	// go away with the console rather than showing old numbers as live.
	if connected {
		out.Memory = p.seenMemory
		out.Temps = p.seenTemps
	}
	out.Guide = p.guideStatusLocked(time.Now())
	return out
}

func dashInt(q url.Values, key string) (int64, bool) {
	s := strings.TrimSpace(q.Get(key))
	if s == "" {
		return 0, false
	}
	n, err := strconv.ParseInt(s, 10, 64)
	return n, err == nil
}

// parseDashTelemetry reads optional memory and temperature fields the console
// may add to /hello. Missing or out-of-range values are left out.
func parseDashTelemetry(q url.Values) (*dashMemory, *dashTemps) {
	var mem *dashMemory
	if free, ok := dashInt(q, "mem_free"); ok {
		if total, ok := dashInt(q, "mem_total"); ok && free >= 0 && total > 0 && free <= total && total <= 1<<20 {
			mem = &dashMemory{FreeMB: free, TotalMB: total}
		}
	}
	t := dashTemps{}
	any := false
	set := func(dst *int, key string) {
		if n, ok := dashInt(q, key); ok && n > 0 && n < 150 {
			*dst = int(n)
			any = true
		}
	}
	set(&t.CPU, "temp_cpu")
	set(&t.GPU, "temp_gpu")
	set(&t.Mem, "temp_mem")
	set(&t.Case, "temp_case")
	if any {
		return mem, &t
	}
	return mem, nil
}

// summarizeDashQueue turns a queue snapshot into dashboard counts plus the
// job currently moving bytes, if any.
func summarizeDashQueue(st pcState) dashQueueStatus {
	out := dashQueueStatus{Total: len(st.Jobs)}
	for _, j := range st.Jobs {
		switch j.State {
		case "waiting":
			out.Waiting++
		case "downloading":
			out.Downloading++
		case "xbox":
			out.Xbox++
		case "ready":
			out.Ready++
		case "missing":
			out.Missing++
		case "failed":
			out.Failed++
		}
		if out.Current == nil && (j.State == "downloading" || j.State == "xbox") {
			out.Current = &dashQueueJob{
				Name: j.Name, Item: j.Item, File: j.File,
				Size: j.Size, Have: j.Have, State: j.State,
			}
		}
	}
	return out
}

func dashQueue(q *pcQueue) dashQueueStatus {
	if q == nil {
		return dashQueueStatus{}
	}
	return summarizeDashQueue(q.snapshot())
}

// xbdmValue strips the optional double quotes around an XBDM key=value field.
func xbdmValue(raw string) string {
	s := strings.TrimSpace(raw)
	if len(s) >= 2 && s[0] == '"' && s[len(s)-1] == '"' {
		if unq, err := strconv.Unquote(s); err == nil {
			return unq
		}
		return s[1 : len(s)-1]
	}
	return s
}

// fetchXbeTitle asks XBDM's xbeinfo RUNNING for the active title's name.
func fetchXbeTitle(addr string, timeout time.Duration) (string, error) {
	conn, err := net.DialTimeout("tcp", addr, timeout)
	if err != nil {
		return "", err
	}
	defer conn.Close()
	if err := conn.SetDeadline(time.Now().Add(timeout)); err != nil {
		return "", err
	}
	if _, err := io.WriteString(conn, "xbeinfo RUNNING\r\n"); err != nil {
		return "", err
	}
	r := bufio.NewReader(io.LimitReader(conn, 8192))
	title := ""
	for {
		line, readErr := r.ReadString('\n')
		line = strings.TrimSpace(line)
		if line == "." {
			break
		}
		if strings.HasPrefix(line, "name=") {
			title = xbdmValue(strings.TrimPrefix(line, "name="))
		}
		if readErr != nil {
			break
		}
	}
	if title == "" {
		return "", errors.New("xbdm reply had no title name")
	}
	return title, nil
}

// titleProbe caches the last XBDM title lookup so a dashboard refresh doesn't
// hit the console more than once per few seconds.
type titleProbe struct {
	port  string
	fetch func(addr string, timeout time.Duration) (string, error)

	mu      sync.Mutex
	addr    string
	name    string
	checked time.Time
}

func newTitleProbe() *titleProbe {
	return &titleProbe{port: "730", fetch: fetchXbeTitle}
}

func (t *titleProbe) current(host string) string {
	if host == "" || t.fetch == nil {
		return ""
	}
	addr := net.JoinHostPort(host, t.port)
	t.mu.Lock()
	if t.addr == addr && time.Since(t.checked) < 5*time.Second {
		name := t.name
		t.mu.Unlock()
		return name
	}
	t.mu.Unlock()

	name, err := t.fetch(addr, 500*time.Millisecond)
	if err != nil {
		name = ""
	}
	t.mu.Lock()
	t.addr, t.name, t.checked = addr, name, time.Now()
	t.mu.Unlock()
	return name
}

// dashConsoleWithTitle keeps a paired console online while XBDM answers even
// when Omni360 is not running its /hello check-in loop (for example, in a game).
// Memory and temperatures still come only from a recent check-in.
func dashConsoleWithTitle(p *pairing, probe *titleProbe) dashConsoleStatus {
	console := p.consoleStatus()
	if console.Address != "" {
		if title := probe.current(console.Address); title != "" {
			console.Connected = true
			console.Title = title
		}
	}
	return console
}

func handleDashStatus(p *pairing, q *pcQueue, auth dashAuth) http.HandlerFunc {
	probe := newTitleProbe()
	return func(w http.ResponseWriter, r *http.Request) {
		if auth == nil || !auth.active() {
			http.NotFound(w, r)
			return
		}
		if !dashAllowed(r, auth) {
			http.Error(w, "unauthorized", http.StatusUnauthorized)
			return
		}
		if r.Method != http.MethodGet {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return
		}
		console := dashConsoleWithTitle(p, probe)
		applyFriendlyGameTitle(&console)
		qs := pcState{}
		if q != nil {
			qs = q.snapshot()
		}
		writeJSON(w, http.StatusOK, dashStatus{
			OK: true,
			Helper: dashHelperStatus{
				ID:       p.ID,
				Version:  helperVersion,
				Protocol: protocol,
			},
			Console:   console,
			Queue:     summarizeDashQueue(qs),
			KeysSaved: qs.KeysSaved,
		})
	}
}
