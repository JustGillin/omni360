package main

import (
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

// askToPair sends a console's /pair/request and returns what's waiting.
func askToPair(t *testing.T, p *pairing) *pairRequest {
	t.Helper()
	r := httptest.NewRequest(http.MethodGet, "/pair/request", nil)
	r.RemoteAddr = "192.168.1.20:5000"
	p.handleRequest(httptest.NewRecorder(), r)
	req := p.waiting()
	if req == nil {
		t.Fatal("no request is waiting")
	}
	return req
}

func terminalPairing(t *testing.T) *pairing {
	p := loadPairing(t.TempDir())
	p.ask = askInTerminal
	return p
}

func waitCode(p *pairing, req *pairRequest) int {
	w := httptest.NewRecorder()
	p.handleWait(w, httptest.NewRequest(http.MethodGet, "/pair/wait?r="+req.id, nil))
	return w.Code
}

func TestTerminalCodeAllows(t *testing.T) {
	p := terminalPairing(t)
	req := askToPair(t, p)
	readAnswers(p, strings.NewReader("\n "+req.code+" \n"))
	if got := waitCode(p, req); got != http.StatusOK {
		t.Fatalf("/pair/wait answered %d, want 200", got)
	}
}

func TestTerminalNoRefuses(t *testing.T) {
	p := terminalPairing(t)
	req := askToPair(t, p)
	readAnswers(p, strings.NewReader("N\n"))
	if got := waitCode(p, req); got != http.StatusForbidden {
		t.Fatalf("/pair/wait answered %d, want 403", got)
	}
}

func TestTerminalOtherInputDecidesNothing(t *testing.T) {
	p := terminalPairing(t)
	readAnswers(p, strings.NewReader("n\n")) // before anything asked
	req := askToPair(t, p)
	readAnswers(p, strings.NewReader("y\n"+req.code+"0\n\n"))
	if p.waiting() != req {
		t.Fatal("the request was decided without its code or n")
	}
}

// A request that replaced the one on screen must not get its answer.
func TestTerminalOldCodeDoesNotAllowNewRequest(t *testing.T) {
	p := terminalPairing(t)
	old := askToPair(t, p)
	req := askToPair(t, p)
	for req.code == old.code {
		req = askToPair(t, p)
	}
	readAnswers(p, strings.NewReader(old.code+"\n"))
	if p.waiting() != req {
		t.Fatal("the old code decided the new request")
	}
}

func TestTerminalShowsPageLink(t *testing.T) {
	const url = "http://127.0.0.1:4242/?k=abc"
	if got := pageNotice(url); !strings.Contains(got, url) {
		t.Fatalf("the link isn't in %q", got)
	}
	if got := pageNotice(""); got != "" {
		t.Fatalf("the page didn't start, but the terminal shows %q", got)
	}
}
