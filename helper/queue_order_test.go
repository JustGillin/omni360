package main

import (
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"strings"
	"sync"
	"testing"
	"time"
)

// Files queued with /fetch while the console isn't reading anything (it's
// switched off) are fetched one at a time, in the order they were queued:
// every piece of the first before any of the second.
func TestQueuedFilesFetchInOrder(t *testing.T) {
	const size = 2 * chunkSize
	body := make([]byte, size)
	var mu sync.Mutex
	var order []string               // each piece's file, as it starts
	firstStart := map[string]time.Time{}
	lastEnd := map[string]time.Time{}
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		var from, to int64
		fmt.Sscanf(r.Header.Get("Range"), "bytes=%d-%d", &from, &to)
		if to >= size {
			to = size - 1
		}
		if to-from > 0 { // not the one-byte size check
			f := strings.TrimPrefix(r.URL.Path, "/")
			mu.Lock()
			order = append(order, f)
			if _, ok := firstStart[f]; !ok {
				firstStart[f] = time.Now()
			}
			mu.Unlock()
			time.Sleep(200 * time.Millisecond)
			defer func() {
				mu.Lock()
				lastEnd[f] = time.Now()
				mu.Unlock()
			}()
		}
		w.Header().Set("Content-Range", fmt.Sprintf("bytes %d-%d/%d", from, to, size))
		w.WriteHeader(http.StatusPartialContent)
		w.Write(body[from : to+1])
	}))
	defer srv.Close()
	old := archiveURL
	archiveURL = func(item, file string) string { return srv.URL + "/" + file }
	defer func() { archiveURL = old }()

	// Not t.TempDir: the downloads keep their cache files open.
	dir, err := os.MkdirTemp("", "omni360helper-test")
	if err != nil {
		t.Fatal(err)
	}
	defer os.RemoveAll(dir)
	s := newStore(dir, 4, 1<<30)
	files := []string{"first", "second", "third"}
	var ds []*download
	for _, f := range files {
		d, err := s.get("item", f, "")
		if err != nil {
			t.Fatal(err)
		}
		// /fetch starts the download, then asks for all of it: its
		// connections can be asleep waiting for work by then.
		time.Sleep(20 * time.Millisecond)
		d.wantAll()
		ds = append(ds, d)
		time.Sleep(10 * time.Millisecond)
	}
	deadline := time.Now().Add(30 * time.Second)
	for _, d := range ds {
		for d.busy() {
			if time.Now().After(deadline) {
				t.Fatal("not finished in 30 s")
			}
			time.Sleep(50 * time.Millisecond)
		}
	}

	mu.Lock()
	defer mu.Unlock()
	if len(order) != 2*len(files) {
		t.Fatalf("%d pieces fetched, want %d: %v", len(order), 2*len(files), order)
	}
	// Each file's first piece starts only once the one before has all
	// arrived - not alongside it.
	for i := 1; i < len(files); i++ {
		if firstStart[files[i]].Before(lastEnd[files[i-1]]) {
			t.Fatalf("%s started before %s finished", files[i], files[i-1])
		}
	}
}
