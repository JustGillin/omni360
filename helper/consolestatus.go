package main

// Console Status: live queue, speeds and activity on the helper page.
// This feature idea came from IDIR54.
//
// Omni360 posts a small JSON report to POST /pc/console/status while it is
// running. The helper page reads GET /api/console/status so someone can watch
// a long download with the TV off. An older console that never posts still
// shows as connected from its last HTTP request, and speeds fall back to
// bytes this helper fetched from archive.org and served to the Xbox.

import (
	"encoding/json"
	"io"
	"net/http"
	"sync"
	"sync/atomic"
	"time"
)

const consoleStaleAfter = 30 * time.Second

type consoleQueueItem struct {
	Name     string `json:"name"`
	Kind     string `json:"kind"`
	State    string `json:"state"`
	Progress int    `json:"progress"`
	ViaPc    bool   `json:"viaPc,omitempty"`
}

type consoleReport struct {
	Phase              string             `json:"phase"`
	PhaseText          string             `json:"phaseText"`
	Title              string             `json:"title"`
	Progress           int                `json:"progress"`
	ConsoleBytesPerSec int64              `json:"consoleBytesPerSec"`
	Queue              []consoleQueueItem `json:"queue"`
}

type consoleStatusView struct {
	Connected          bool               `json:"connected"`
	Stale              bool               `json:"stale"`
	EverSeen           bool               `json:"everSeen"`
	IP                 string             `json:"ip,omitempty"`
	LastSeen           string             `json:"lastSeen,omitempty"`
	LastSeenAgoSec     int                `json:"lastSeenAgoSec"`
	OmniVersion        string             `json:"omniVersion,omitempty"`
	Phase              string             `json:"phase"`
	PhaseText          string             `json:"phaseText"`
	Title              string             `json:"title,omitempty"`
	Progress           int                `json:"progress"`
	ConsoleBytesPerSec int64              `json:"consoleBytesPerSec"`
	ServedBytesPerSec  int64              `json:"servedBytesPerSec"`
	PcBytesPerSec      int64              `json:"pcBytesPerSec"`
	Telemetry          bool               `json:"telemetry"`
	Queue              []consoleQueueItem `json:"queue"`
}

type consoleStatus struct {
	mu sync.Mutex

	report     consoleReport
	reportedAt time.Time
	haveReport bool

	servedBytes atomic.Int64
	servedAt    time.Time
	servedLast  int64
	servedRate  int64

	now func() time.Time
}

var liveStatus = newConsoleStatus()

func newConsoleStatus() *consoleStatus {
	return &consoleStatus{now: time.Now}
}

func (c *consoleStatus) clock() time.Time {
	if c.now != nil {
		return c.now()
	}
	return time.Now()
}

func (c *consoleStatus) noteServed(n int64) {
	if n > 0 {
		c.servedBytes.Add(n)
	}
}

func (c *consoleStatus) takeReport(r consoleReport) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if r.Queue == nil {
		r.Queue = []consoleQueueItem{}
	}
	if r.Progress < 0 {
		r.Progress = 0
	}
	if r.Progress > 100 {
		r.Progress = 100
	}
	c.report = r
	c.reportedAt = c.clock()
	c.haveReport = true
}

func (c *consoleStatus) servedSpeedLocked(now time.Time) int64 {
	total := c.servedBytes.Load()
	if !c.servedAt.IsZero() {
		if secs := now.Sub(c.servedAt).Seconds(); secs > 0.5 {
			rate := int64(float64(total-c.servedLast) / secs)
			if c.servedRate == 0 {
				c.servedRate = rate
			} else {
				c.servedRate = (c.servedRate*6 + rate*4) / 10
			}
			if c.servedRate < 1024 {
				c.servedRate = 0
			}
			c.servedAt, c.servedLast = now, total
		}
	} else {
		c.servedAt, c.servedLast = now, total
	}
	return c.servedRate
}

func (c *consoleStatus) snapshot(p *pairing, s *store) consoleStatusView {
	now := c.clock()
	view := consoleStatusView{
		Phase:     "idle",
		PhaseText: "Idle",
		Queue:     []consoleQueueItem{},
	}

	if p != nil {
		p.mu.Lock()
		seenAt, seenFrom, version := p.seenAt, p.seenFrom, p.seenVersion
		p.mu.Unlock()
		if !seenAt.IsZero() {
			view.EverSeen = true
			view.IP = seenFrom
			view.LastSeen = seenAt.UTC().Format(time.RFC3339)
			ago := now.Sub(seenAt)
			if ago < 0 {
				ago = 0
			}
			view.LastSeenAgoSec = int(ago.Seconds())
			view.Connected = ago < consoleStaleAfter
			view.Stale = !view.Connected
			view.OmniVersion = version
		} else {
			view.Stale = true
		}
	} else {
		view.Stale = true
	}

	c.mu.Lock()
	served := c.servedSpeedLocked(now)
	have := c.haveReport
	report := c.report
	reportedAt := c.reportedAt
	c.mu.Unlock()

	view.ServedBytesPerSec = served
	if s != nil {
		view.PcBytesPerSec = int64(s.speed() * (1 << 20))
	}

	telemetryFresh := have && now.Sub(reportedAt) < consoleStaleAfter
	view.Telemetry = telemetryFresh
	if telemetryFresh {
		if report.Phase != "" {
			view.Phase = report.Phase
		}
		if report.PhaseText != "" {
			view.PhaseText = report.PhaseText
		}
		view.Title = report.Title
		view.Progress = report.Progress
		view.ConsoleBytesPerSec = report.ConsoleBytesPerSec
		if report.Queue != nil {
			view.Queue = report.Queue
		}
		if view.ConsoleBytesPerSec == 0 && served > 0 {
			view.ConsoleBytesPerSec = served
		}
	} else {
		view.ConsoleBytesPerSec = served
		switch {
		case !view.EverSeen:
			view.Phase, view.PhaseText = "offline", "No console has checked in yet"
		case view.Stale:
			view.Phase, view.PhaseText = "offline", "Console offline"
		case served > 0:
			view.Phase, view.PhaseText = "downloading", "Copying from this PC"
		case view.PcBytesPerSec > 0:
			view.Phase, view.PhaseText = "downloading", "This PC is fetching a game"
		default:
			view.Phase, view.PhaseText = "idle", "Connected, waiting for a status report"
		}
	}
	return view
}

func (c *consoleStatus) handleReport(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodPost {
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	var report consoleReport
	if err := json.NewDecoder(io.LimitReader(r.Body, 64<<10)).Decode(&report); err != nil {
		http.Error(w, "bad status", http.StatusBadRequest)
		return
	}
	c.takeReport(report)
	w.Header().Set("Content-Type", "text/plain; charset=utf-8")
	w.Write([]byte("ok"))
}
