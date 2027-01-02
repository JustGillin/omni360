package main

import (
	"bytes"
	"net/http"
	"testing"
)

// Moving to another drive is a copy and then a delete, so a copy that was cut
// short must leave the original alone - even when the console said it was fine.
func TestDashFTPMoveKeepsTheOriginalOfACutShortCopy(t *testing.T) {
	data := bytes.Repeat([]byte("omni"), 5000)
	const from, to = "/Hdd1/Games/a.bin", "/Usb0/Games/a.bin"
	for _, c := range []struct {
		name string
		cut  func(*fakeFTPServer)
		ok   bool
	}{
		{"whole", func(*fakeFTPServer) {}, true},
		{"read short", func(s *fakeFTPServer) { s.retrCut = map[string]int{from: 700} }, false},
		{"read as nothing", func(s *fakeFTPServer) { s.retrCut = map[string]int{from: 0} }, false},
		{"written short", func(s *fakeFTPServer) { s.storCut = map[string]int{to: 700} }, false},
	} {
		t.Run(c.name, func(t *testing.T) {
			fake := newFakeFTPServer(t)
			testFTPMkdir(fake, "/Usb0")
			testFTPMkdir(fake, "/Usb0/Games")
			testFTPPut(fake, from, data)
			c.cut(fake)
			mux := http.NewServeMux()
			registerDashFTPRoutes(mux, fixedDashAuth("dtok"), testFTPBridgeFor(fake))
			code, body := testDoDash(mux, http.MethodPost, "/api/dash/ftp/move", `{"from":"`+from+`","to":"`+to+`"}`)
			left, there := testFTPGet(fake, from)
			if c.ok {
				moved, _ := testFTPGet(fake, to)
				if code != http.StatusOK || there || !bytes.Equal(moved, data) {
					t.Fatalf("status %d %s, original left %v, moved %d bytes", code, body, there, len(moved))
				}
				return
			}
			if code == http.StatusOK || !there || !bytes.Equal(left, data) {
				t.Fatalf("status %d %s, original left %v with %d bytes", code, body, there, len(left))
			}
		})
	}
}

func TestDashFTPCopyAndDeleteGuards(t *testing.T) {
	fake := newFakeFTPServer(t)
	testFTPPut(fake, "/Hdd1/Games/a.bin", []byte("one"))
	testFTPPut(fake, "/Hdd1/Games/b.bin", []byte("two"))
	mux := http.NewServeMux()
	registerDashFTPRoutes(mux, fixedDashAuth("dtok"), testFTPBridgeFor(fake))
	if code, body := testDoDash(mux, http.MethodPost, "/api/dash/ftp/copy", `{"from":"/Hdd1/Games/a.bin","to":"/Hdd1/Games/c.bin"}`); code != http.StatusOK {
		t.Fatalf("copy: %d %s", code, body)
	}
	if b, _ := testFTPGet(fake, "/Hdd1/Games/c.bin"); string(b) != "one" {
		t.Fatalf("copied %q", b)
	}
	for _, c := range []struct{ route, body string }{
		{"copy", `{"from":"/Hdd1/Games/a.bin","to":"/Hdd1/Games/b.bin"}`}, // something's there
		{"move", `{"from":"/Hdd1/Games/a.bin","to":"/Hdd1/Games/b.bin"}`},
		{"copy", `{"from":"/Hdd1/Games","to":"/Hdd1/Games/inside"}`}, // into itself
		{"delete", `{"path":"/Hdd1","dir":true}`},                     // a whole drive
		{"delete", `{"path":"/","dir":true}`},
		{"delete", `{"path":"/Hdd1/Games/../..","dir":true}`},
	} {
		if code, body := testDoDash(mux, http.MethodPost, "/api/dash/ftp/"+c.route, c.body); code == http.StatusOK {
			t.Errorf("%s %s went through: %s", c.route, c.body, body)
		}
	}
	for p, want := range map[string]string{"/Hdd1/Games/a.bin": "one", "/Hdd1/Games/b.bin": "two"} {
		if b, _ := testFTPGet(fake, p); string(b) != want {
			t.Errorf("%s is now %q", p, b)
		}
	}
}
