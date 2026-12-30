package main

import (
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"testing"
	"time"
)

// roomStore is a store whose cache holds half a download, fetching from a
// server of its own, so every new download has to make room.
func roomStore(t *testing.T) *store {
	const size = 2 * chunkSize
	body := make([]byte, size)
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		var from, to int64
		fmt.Sscanf(r.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		if to >= size {
			to = size - 1
		}
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, size))
		w.WriteHeader(http.StatusPartialContent)
		w.Write(body[from : to+1])
	}))
	old := archiveURL
	archiveURL = func(item, file string) string { return srv.URL + "/" + file }
	// Not t.TempDir: the downloads keep their cache files open.
	dir, err := os.MkdirTemp("", "omni360helper-test")
	if err != nil {
		t.Fatal(err)
	}
	s := newStore(dir, 4, size/2)
	t.Cleanup(func() {
		s.mu.Lock()
		for _, d := range s.all {
			d.stop()
		}
		s.mu.Unlock()
		srv.Close()
		archiveURL = old
		time.Sleep(200 * time.Millisecond)
		os.RemoveAll(dir)
	})
	return s
}

// whole downloads all of a file.
func whole(t *testing.T, s *store, file string) *download {
	d, err := s.get("item", file, "")
	if err != nil {
		t.Fatal(err)
	}
	d.wantAll()
	for end := time.Now().Add(20 * time.Second); ; time.Sleep(20 * time.Millisecond) {
		if size, have := d.progress(); have == size {
			return d
		}
		if time.Now().After(end) {
			t.Fatalf("%s isn't downloaded after 20 s", file)
		}
	}
}

func there(path string) bool {
	_, err := os.Stat(path)
	return err == nil
}

// A download made room for is really gone, though it was fetched since the
// helper started and so was still open. Windows refused to delete it, and its
// progress went all the same: the file stayed, taking its space, useless.
func TestMakeRoomDeletesFinishedDownloads(t *testing.T) {
	s := roomStore(t)
	first := whole(t, s, "first")
	whole(t, s, "second")
	for end := time.Now().Add(10 * time.Second); there(first.path) || there(first.path+".progress"); time.Sleep(50 * time.Millisecond) {
		if time.Now().After(end) {
			t.Fatalf("10 s on: the file is there %v, its progress %v", there(first.path), there(first.path+".progress"))
		}
	}
	if s.lookup("item", "first") != nil {
		t.Error("the store still lists it")
	}
	// Asked for again, it's downloaded again.
	if again := whole(t, s, "first"); again == first {
		t.Error("the same download came back")
	}
}

// What the console is reading stays, however full the cache is.
func TestMakeRoomKeepsWhatTheConsoleReads(t *testing.T) {
	s := roomStore(t)
	first := whole(t, s, "first")
	first.noteServed()
	whole(t, s, "second")
	time.Sleep(1500 * time.Millisecond) // removing one takes a second try
	if !there(first.path) || !there(first.path+".progress") || s.lookup("item", "first") != first {
		t.Error("it was removed while the console was reading it")
	}
}
