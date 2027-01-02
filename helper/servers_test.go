package main

import (
	"bytes"
	"fmt"
	"math/rand"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

// fakeServer is one storage server with a copy of the file.
type fakeServer struct {
	*httptest.Server
	perSecond atomic.Int64 // each connection's speed; 0 is as fast as it goes
	status    atomic.Int64 // answers with this instead, if set
	silent    atomic.Bool  // stops part way through every answer
	asked     atomic.Int64 // requests
	sent      atomic.Int64
	burst     atomic.Int64 // crawls once it has sent this much, if set
}

func newFakeServer(t *testing.T, body []byte) *fakeServer {
	f := &fakeServer{}
	f.Server = httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		f.asked.Add(1)
		if r.URL.Path != "/7/items/item/a game.zip" {
			http.NotFound(w, r)
			return
		}
		if n := f.status.Load(); n != 0 {
			w.WriteHeader(int(n))
			return
		}
		var from, to int
		fmt.Sscanf(r.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, len(body)))
		w.Header().Set("Content-Length", fmt.Sprint(to+1-from))
		w.WriteHeader(http.StatusPartialContent)
		for at := from; at <= to; {
			if f.silent.Load() && at > from {
				select {
				case <-r.Context().Done():
				case <-time.After(20 * time.Second):
				}
				return
			}
			end := min(at+64<<10, to+1)
			n, err := w.Write(body[at:end])
			f.sent.Add(int64(n))
			if err != nil {
				return
			}
			w.(http.Flusher).Flush()
			at = end
			v := f.perSecond.Load()
			if b := f.burst.Load(); b > 0 && f.sent.Load() > b {
				v = 256 << 10
			}
			if v > 0 {
				time.Sleep(time.Duration(float64(64<<10) / float64(v) * float64(time.Second)))
			}
		}
	}))
	t.Cleanup(f.Close)
	return f
}

// fakeArchive is archive.org: it redirects to first, and lists the others.
func fakeArchive(t *testing.T, first *fakeServer, pair, elsewhere []*fakeServer) *store {
	host := func(f *fakeServer) string { return strings.TrimPrefix(f.URL, "http://") }
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/download/a game.zip":
			http.Redirect(w, r, first.URL+"/7/items/item/a%20game.zip", http.StatusFound)
		case "/metadata/item/dir":
			fmt.Fprint(w, `{"result":"/7/items/item"}`)
		case "/metadata/item/workable_servers":
			var l []string
			for _, f := range pair {
				l = append(l, `"`+host(f)+`"`)
			}
			fmt.Fprintf(w, `{"result":[%s]}`, strings.Join(l, ","))
		case "/metadata/item/alternate_locations/workable":
			var l []string
			for _, f := range elsewhere {
				l = append(l, `{"server":"`+host(f)+`","dir":"/7/items/item"}`)
			}
			fmt.Fprintf(w, `{"result":[%s]}`, strings.Join(l, ","))
		default:
			http.NotFound(w, r)
		}
	}))
	a, m, c, st, ca, le := archiveURL, metadataURL, copyURL, stallAfter, compareAgain, lookEvery
	archiveURL = func(item, file string) string { return srv.URL + "/download/a%20game.zip" }
	metadataURL = func(item, field string) string { return srv.URL + "/metadata/" + item + "/" + field }
	copyURL = func(host, path string) string { return "http://" + host + path }
	stallAfter = 700 * time.Millisecond
	dir, err := os.MkdirTemp("", "omni360helper-test")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() {
		srv.Close()
		archiveURL, metadataURL, copyURL, stallAfter, compareAgain, lookEvery = a, m, c, st, ca, le
		os.RemoveAll(dir)
	})
	return newStore(dir, 4, 1<<30)
}

func fakeGame() []byte {
	b := make([]byte, 6*chunkSize+12345)
	rand.New(rand.NewSource(1)).Read(b)
	return b
}

// wait has the whole file arrive and checks it, byte for byte.
func wait(t *testing.T, d *download, body []byte, most time.Duration) {
	t.Helper()
	d.wantAll()
	for end := time.Now().Add(most); ; time.Sleep(20 * time.Millisecond) {
		size, have, failed, _, _ := d.info()
		if failed != nil {
			t.Fatal(failed)
		}
		if have == size {
			break
		}
		if time.Now().After(end) {
			t.Fatalf("%d of %d bytes after %v", have, size, most)
		}
	}
	got, err := os.ReadFile(d.path)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(got, body) {
		t.Fatal("what arrived isn't the file")
	}
}

// archive.org sends the helper to a slow server; a copy elsewhere is quick.
func TestFastestServerIsUsed(t *testing.T) {
	body := fakeGame()
	slow, slow2, quick := newFakeServer(t, body), newFakeServer(t, body), newFakeServer(t, body)
	slow.perSecond.Store(1 << 20)
	slow2.perSecond.Store(1 << 20)
	s := fakeArchive(t, slow, []*fakeServer{slow, slow2}, []*fakeServer{quick})
	d, err := s.get("item", "a game.zip", "")
	if err != nil {
		t.Fatal(err)
	}
	wait(t, d, body, 10*time.Second)
	if n := slow.sent.Load() + slow2.sent.Load(); n > 8<<20 {
		t.Errorf("%d MB came from the slow servers", n>>20)
	}
}

// The fastest one crawls after a quick start: the servers are compared again,
// and what's on its way from it is taken over by the other.
func TestServerThatSlowsDownIsLeft(t *testing.T) {
	body := fakeGame()
	other, quick := newFakeServer(t, body), newFakeServer(t, body)
	other.perSecond.Store(6 << 20)
	quick.burst.Store(20 << 20)
	s := fakeArchive(t, other, []*fakeServer{other}, []*fakeServer{quick})
	compareAgain, lookEvery = 100*time.Millisecond, 300*time.Millisecond
	d, err := s.get("item", "a game.zip", "")
	if err != nil {
		t.Fatal(err)
	}
	wait(t, d, body, 15*time.Second)
	if n := quick.sent.Load(); n > 30<<20 {
		t.Errorf("%d MB came from the one that crawls", n>>20)
	}
}

// The fastest one goes silent part way: the rest of the file comes from
// another, without starting the pieces over.
func TestSilentServerIsLeft(t *testing.T) {
	body := fakeGame()
	other, quick := newFakeServer(t, body), newFakeServer(t, body)
	other.perSecond.Store(6 << 20)
	s := fakeArchive(t, other, []*fakeServer{other}, []*fakeServer{quick})
	d, err := s.get("item", "a game.zip", "")
	if err != nil {
		t.Fatal(err)
	}
	s.chooseServer(d)
	if v := d.servers.all[0]; v.host() != strings.TrimPrefix(quick.URL, "http://") {
		t.Fatalf("chose %s", v.host())
	}
	quick.silent.Store(true)
	wait(t, d, body, 25*time.Second)
	d.servers.mu.Lock()
	defer d.servers.mu.Unlock()
	if v := d.servers.all[0]; !v.suspect || v.away.IsZero() {
		t.Error("the silent server wasn't left alone")
	}
}

// Once it answers again, the fastest is gone back to.
func TestServerIsTriedAgain(t *testing.T) {
	l := &servers{}
	l.reset()
	l.add("https://quick.archive.org/a")
	l.add("https://other.archive.org/a")
	quick, other := l.all[0], l.all[1]
	for range strikesOut {
		l.strike(quick)
	}
	if v := l.pick(&fetch{}); v != other {
		t.Fatal("still using the one that failed")
	}
	quick.away = time.Now().Add(-time.Second)
	if v := l.pick(&fetch{}); v != quick {
		t.Fatal("didn't go back to the fastest")
	}
	if v := l.pick(&fetch{}); v != other {
		t.Fatal("more than one connection on it before it's shown to work")
	}
	l.finished(quick)
	if v := l.pick(&fetch{}); v != quick {
		t.Fatal("it works, and isn't used")
	}
}

// One server refusing the file doesn't end the download. archive.org
// refusing it does.
func TestRefusals(t *testing.T) {
	body := fakeGame()
	first, quick := newFakeServer(t, body), newFakeServer(t, body)
	first.perSecond.Store(40 << 20)
	s := fakeArchive(t, first, []*fakeServer{first}, []*fakeServer{quick})
	d, err := s.get("item", "a game.zip", "")
	if err != nil {
		t.Fatal(err)
	}
	s.chooseServer(d)
	quick.status.Store(404)
	wait(t, d, body, 15*time.Second)

	// Its files can take a second to go (removeSoon), and with them still
	// there nothing would be asked for again.
	s.forget("item", "a game.zip")
	for end := time.Now().Add(10 * time.Second); ; time.Sleep(20 * time.Millisecond) {
		if _, err := os.Stat(d.path + ".progress"); os.IsNotExist(err) {
			break
		}
		if time.Now().After(end) {
			t.Fatal("a forgotten download's files are still there")
		}
	}
	if d, err = s.get("item", "a game.zip", ""); err != nil {
		t.Fatal(err)
	}
	first.status.Store(403)
	d.wantAll()
	for end := time.Now().Add(8 * time.Second); ; time.Sleep(20 * time.Millisecond) {
		if _, _, failed, _, _ := d.info(); failed != nil {
			break
		}
		if time.Now().After(end) {
			t.Fatal("kept trying a file nobody will give")
		}
	}
}

// A copy that isn't the same file is never mixed in.
func TestDifferentCopyIsNotUsed(t *testing.T) {
	body := fakeGame()
	first, wrong := newFakeServer(t, body), newFakeServer(t, make([]byte, len(body)+1))
	first.perSecond.Store(20 << 20)
	s := fakeArchive(t, first, []*fakeServer{first}, []*fakeServer{wrong})
	d, err := s.get("item", "a game.zip", "")
	if err != nil {
		t.Fatal(err)
	}
	wait(t, d, body, 15*time.Second)
}

// The user's keys go to archive.org's servers and nowhere else.
func TestCopyURLIsArchiveOrgOnly(t *testing.T) {
	if got := copyURL("dn711502.ca.archive.org", "/0/items/a/b%20c.zip"); got != "https://dn711502.ca.archive.org/0/items/a/b%20c.zip" {
		t.Error(got)
	}
	for _, host := range []string{"", "archive.org.example.com", "example.com/.archive.org", "example.com#.archive.org",
		"user@evil.archive.org", "notarchive.org", ".archive.org", "a.archive.org:8080"} {
		if got := copyURL(host, "/0/items/a/b"); got != "" {
			t.Errorf("%q gave %s", host, got)
		}
	}
	if got := copyURL("a.archive.org", "@example.com/"); got != "" {
		t.Error(got)
	}
}
