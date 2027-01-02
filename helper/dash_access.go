package main

import (
	"crypto/subtle"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
)

// dashAuth is the token source the OmniDash LAN routes use. A nil or inactive
// source makes those routes unavailable; a wrong token on an active route is 401.
type dashAuth interface {
	token() string
	active() bool
}

type fixedDashAuth string

func (f fixedDashAuth) token() string { return string(f) }
func (f fixedDashAuth) active() bool  { return f != "" }

// dashAccess is off until the user picks Connect phone with QR. Connecting
// creates a persisted token; disconnecting removes it, so the next pairing
// gets a different token and an old phone cannot reconnect with the old one.
type dashAccess struct {
	mu       sync.RWMutex
	path     string
	tokenVal string
	override string
}

func newDashAccess(dir, override string) *dashAccess {
	a := &dashAccess{
		path:     filepath.Join(dir, "dash_token"),
		override: strings.TrimSpace(override),
	}
	// An explicit -dash-token is used only once the user connects a phone.
	if a.override == "" {
		if b, err := os.ReadFile(a.path); err == nil {
			a.tokenVal = strings.TrimSpace(string(b))
		}
	}
	return a
}

func (a *dashAccess) token() string {
	if a == nil {
		return ""
	}
	a.mu.RLock()
	defer a.mu.RUnlock()
	return a.tokenVal
}

func (a *dashAccess) active() bool { return a.token() != "" }

// connect enables the dash routes and returns the token to show in the QR.
func (a *dashAccess) connect() string {
	if a == nil {
		return ""
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	if a.tokenVal != "" {
		return a.tokenVal
	}
	if a.override != "" {
		a.tokenVal = a.override
		return a.tokenVal
	}
	a.tokenVal = randomHex(16)
	if err := os.WriteFile(a.path, []byte(a.tokenVal+"\n"), 0o600); err != nil {
		log.Printf("couldn't save %s: %v", a.path, err)
	} else {
		log.Printf("OmniDash token saved in %s", a.path)
	}
	return a.tokenVal
}

// disconnect turns the dash routes off and removes the token. The next connect
// generates a fresh one.
func (a *dashAccess) disconnect() {
	if a == nil {
		return
	}
	a.mu.Lock()
	defer a.mu.Unlock()
	wasActive := a.tokenVal != ""
	a.tokenVal = ""
	a.override = ""
	if err := os.Remove(a.path); err != nil && !os.IsNotExist(err) {
		log.Printf("couldn't remove %s: %v", a.path, err)
	}
	if wasActive {
		log.Printf("phone disconnected - OmniDash routes off and dash token changed")
	}
}

func dashAllowed(r *http.Request, auth dashAuth) bool {
	if auth == nil || !auth.active() {
		return false
	}
	token := auth.token()
	got := r.URL.Query().Get("k")
	return len(got) == len(token) &&
		subtle.ConstantTimeCompare([]byte(got), []byte(token)) == 1
}
