package main

import (
	"crypto/sha1"
	"crypto/tls"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"sort"
	"sync"
	"sync/atomic"
	"time"
)

// chunkSize is the unit the PC downloads in. It's smaller than the console's
// 32 MB pieces so the first bytes the console wants show up fast.
const chunkSize = 8 << 20

// readAhead is how far past what the console has asked for the PC fetches, in
// chunks (512 MB). A disc game's zip is read front to back, so the PC stays
// ahead of it; a DLC pack out of a big RAR costs about its own size, not the
// whole archive's.
const readAhead = 64

// download is one archive.org file being fetched into the cache.
type download struct {
	item, file string
	path       string
	size       int64
	auth       string

	directMu sync.Mutex
	direct   string // the datanode archive.org redirected to, used from then on

	mu       sync.Mutex
	cond     *sync.Cond
	done     []bool // per chunk
	queued   []bool // per chunk: waiting in pending, or being fetched
	pending  []int  // chunks to fetch, in order
	inFlight int    // chunks being fetched now
	failed   error
	started  bool

	// When the console last read from it. A download the console is reading
	// comes first; one only asked for ahead (/fetch, a game queued behind
	// it) waits while one is.
	lastServed time.Time

	// When /fetch first asked for the whole file: the console queued it.
	// Queued files are fetched one at a time, in this order, so with the
	// console off the first finishes instead of all of them sharing
	// archive.org's limit (issue #40; d9c98dc is what that sharing did).
	// Zero for one only read by the console, which counts as first.
	asked time.Time
}

// foreground is whether the console has read from it in the last 30 seconds.
func (d *download) foreground() bool {
	d.mu.Lock()
	defer d.mu.Unlock()
	return time.Since(d.lastServed) < 30*time.Second
}

func (d *download) noteServed() {
	d.mu.Lock()
	d.lastServed = time.Now()
	d.mu.Unlock()
}

type store struct {
	received atomic.Int64 // bytes from archive.org, all downloads - for the tray's speed
	dir      string
	conns    int
	slots    chan struct{} // one per connection to archive.org, shared by every download
	maxBytes int64         // the cache's limit; the oldest downloads go to make room
	mu       sync.Mutex
	all      map[string]*download
	http     *http.Client
}

func newStore(dir string, conns int, maxBytes int64) *store {
	return &store{dir: dir, conns: conns, slots: make(chan struct{}, conns), maxBytes: maxBytes, all: map[string]*download{},
		http: &http.Client{Transport: separateConnections()}}
}

func key(item, file string) string { return item + "\x00" + file }

func (s *store) cachePath(item, file string) string {
	h := sha1.Sum([]byte(key(item, file)))
	return filepath.Join(s.dir, hex.EncodeToString(h[:8]))
}

// archiveURL is a variable so the tests can point it at a server of their own.
var archiveURL = func(item, file string) string {
	return "https://archive.org/download/" + url.PathEscape(item) + "/" + url.PathEscape(file)
}

// get returns the download for item/file, starting it if it isn't running.
// auth may be empty for public items.
func (s *store) get(item, file, auth string) (*download, error) {
	s.mu.Lock()
	d := s.all[key(item, file)]
	isNew := d == nil
	if isNew {
		d = &download{item: item, file: file, path: s.cachePath(item, file)}
		d.cond = sync.NewCond(&d.mu)
		s.all[key(item, file)] = d
	}
	s.mu.Unlock()
	if isNew {
		s.makeRoom(d.path)
	}

	d.mu.Lock()
	defer d.mu.Unlock()
	if auth != "" {
		d.auth = auth
	}
	if d.started && d.failed == nil {
		return d, nil
	}
	d.failed = nil
	if err := s.start(d); err != nil {
		d.failed = err
		return nil, err
	}
	return d, nil
}

// start finds the size, picks up what an earlier run left, and launches the
// connections. Called with d.mu held.
func (s *store) start(d *download) error {
	size, err := s.remoteSize(d)
	if err != nil {
		return err
	}
	d.size = size
	n := int((size + chunkSize - 1) / chunkSize)
	d.done = loadProgress(d.path, n)
	d.queued = make([]bool, n)
	d.pending = d.pending[:0]
	d.inFlight = 0
	have := 0
	for i := 0; i < n; i++ {
		if d.done[i] {
			have++
		}
	}
	f, err := os.OpenFile(d.path, os.O_RDWR|os.O_CREATE, 0o644)
	if err != nil {
		return err
	}
	if err := f.Truncate(size); err != nil {
		f.Close()
		return err
	}
	d.started = true
	log.Printf("ready for %s/%s: %d MB, %d of %d chunks already here",
		d.item, d.file, size>>20, have, n)
	left := s.conns
	for i := 0; i < s.conns; i++ {
		go func() {
			s.worker(d, f)
			d.mu.Lock()
			left--
			if left == 0 {
				f.Close() // Windows can't delete a file the finished workers still hold
			}
			d.mu.Unlock()
		}()
	}
	return nil
}

func (s *store) request(d *download, method string, rangeHeader string) (*http.Response, error) {
	d.directMu.Lock()
	target := d.direct
	d.directMu.Unlock()
	if target == "" {
		target = archiveURL(d.item, d.file)
	}
	req, err := http.NewRequest(method, target, nil)
	if err != nil {
		return nil, err
	}
	if d.auth != "" {
		req.Header.Set("Authorization", d.auth)
	}
	if rangeHeader != "" {
		req.Header.Set("Range", rangeHeader)
	}
	req.Header.Set("User-Agent", "Omni360Helper/1")
	resp, err := s.http.Do(req)
	if err == nil && resp.Request.URL.String() != target {
		d.directMu.Lock()
		d.direct = resp.Request.URL.String()
		d.directMu.Unlock()
		log.Printf("%s comes from %s", d.file, resp.Request.URL.Host)
	}
	return resp, err
}

func (s *store) remoteSize(d *download) (int64, error) {
	resp, err := s.request(d, "GET", "bytes=0-0")
	if err != nil {
		return 0, err
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusPartialContent {
		return 0, fmt.Errorf("archive.org answered %s", resp.Status)
	}
	var a, b, total int64
	if _, err := fmt.Sscanf(resp.Header.Get("Content-Range"), "bytes %d-%d/%d", &a, &b, &total); err != nil {
		return 0, errors.New("no size from archive.org")
	}
	return total, nil
}

// foregroundBusy is whether a download the console is reading has anything
// left to fetch, other than except.
func (s *store) foregroundBusy(except *download) bool {
	s.mu.Lock()
	all := make([]*download, 0, len(s.all))
	for _, d := range s.all {
		if d != except {
			all = append(all, d)
		}
	}
	s.mu.Unlock()
	for _, d := range all {
		if d.foreground() && d.busy() {
			return true
		}
	}
	return false
}

// earlierBusy is whether a download queued before d, that the console
// isn't reading either, still has anything to fetch.
func (s *store) earlierBusy(d *download) bool {
	d.mu.Lock()
	asked := d.asked
	d.mu.Unlock()
	s.mu.Lock()
	all := make([]*download, 0, len(s.all))
	for _, o := range s.all {
		if o != d {
			all = append(all, o)
		}
	}
	s.mu.Unlock()
	for _, o := range all {
		o.mu.Lock()
		before := o.asked.Before(asked) && o.failed == nil // a failed one holds nothing up
		o.mu.Unlock()
		if before && !o.foreground() && o.busy() {
			return true
		}
	}
	return false
}

func (s *store) worker(d *download, f *os.File) {
	for {
		// A game queued behind the one the console is downloading waits its
		// turn, so it doesn't share archive.org's limit with it; and behind
		// one queued before it, so they finish in the order they were queued.
		if !d.foreground() && (s.foregroundBusy(d) || s.earlierBusy(d)) {
			time.Sleep(time.Second)
			continue
		}

		d.mu.Lock()
		waited := false
		for len(d.pending) == 0 && d.failed == nil {
			d.cond.Wait() // nothing asked for yet
			waited = true
		}
		if d.failed != nil {
			d.mu.Unlock()
			return
		}
		if waited {
			// Asked for while it slept: whether it's its turn is asked again,
			// or every connection's first piece would skip the queue.
			d.mu.Unlock()
			continue
		}
		c := d.pending[0]
		d.pending = d.pending[1:]
		d.inFlight++
		d.mu.Unlock()

		// A connection from the shared pool: five downloads of sixteen
		// connections each was eighty at once, and archive.org answered that
		// with refusals and stalls.
		s.slots <- struct{}{}
		var err error
		for attempt := 1; ; attempt++ {
			if err = s.fetchChunk(d, f, c); err == nil {
				break
			}
			// Only a real refusal ends the download; anything else - a stall,
			// a 503, a dropped connection - is tried again, a little later
			// each time. One bad chunk failing the whole download made the
			// console's next request start it over, and time out waiting.
			var refused *statusError
			if errors.As(err, &refused) && (refused.code == 401 || refused.code == 403 || refused.code == 404) {
				break
			}
			d.mu.Lock()
			dropped := d.failed == errForgotten
			d.mu.Unlock()
			if dropped {
				break
			}
			log.Printf("chunk %d of %s: %v (try %d)", c, d.file, err, attempt)
			wait := time.Duration(attempt) * 2 * time.Second
			if wait > 30*time.Second {
				wait = 30 * time.Second
			}
			time.Sleep(wait)
		}
		<-s.slots

		d.mu.Lock()
		d.inFlight--
		if err != nil {
			if d.failed == nil {
				d.failed = err
			}
		} else if d.failed != errForgotten { // dropped meanwhile: its files are going
			d.done[c] = true
			saveProgress(d.path, d.done)
		}
		d.cond.Broadcast()
		d.mu.Unlock()
	}
}

func (s *store) fetchChunk(d *download, f *os.File, c int) error {
	from := int64(c) * chunkSize
	to := from + chunkSize
	if to > d.size {
		to = d.size
	}
	resp, err := s.request(d, "GET", fmt.Sprintf("bytes=%d-%d", from, to-1))
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusPartialContent {
		return &statusError{resp.StatusCode, resp.Status}
	}
	_, err = io.Copy(io.NewOffsetWriter(f, from), countingReader{io.LimitReader(resp.Body, to-from), &s.received})
	return err
}

// statusError is archive.org answering with something other than the range.
type statusError struct {
	code   int
	status string
}

func (e *statusError) Error() string { return "archive.org answered " + e.status }

// waitFor blocks until bytes [from, to) are on disk or the download fails.
func (d *download) waitFor(from, to int64) error {
	d.mu.Lock()
	defer d.mu.Unlock()
	d.want(from, to+readAhead*chunkSize)
	for {
		if d.failed != nil {
			return d.failed
		}
		ready := true
		for c := from / chunkSize; c*chunkSize < to; c++ {
			if !d.done[c] {
				ready = false
				d.bump(int(c))
				break
			}
		}
		if ready {
			return nil
		}
		d.cond.Wait()
	}
}

// want queues the chunks covering [from, to) that aren't here or coming
// already, in order. Called with d.mu held.
func (d *download) want(from, to int64) {
	if to > d.size {
		to = d.size
	}
	added := false
	for c := from / chunkSize; c*chunkSize < to && int(c) < len(d.done); c++ {
		if !d.done[c] && !d.queued[c] {
			d.queued[c] = true
			d.pending = append(d.pending, int(c))
			added = true
		}
	}
	if added {
		d.cond.Broadcast()
	}
}

// wantAll queues the whole file: /fetch, for a game queued on the console
// that it hasn't reached yet.
func (d *download) wantAll() {
	d.mu.Lock()
	if d.asked.IsZero() {
		d.asked = time.Now()
	}
	d.want(0, d.size)
	d.mu.Unlock()
}

// busy is whether anything is being fetched or waiting to be.
func (d *download) busy() bool {
	d.mu.Lock()
	defer d.mu.Unlock()
	return len(d.pending) > 0 || d.inFlight > 0
}

// bump moves chunk c to the front of the queue: the console is waiting on it.
func (d *download) bump(c int) {
	for i, p := range d.pending {
		if p == c {
			copy(d.pending[1:i+1], d.pending[:i])
			d.pending[0] = c
			return
		}
	}
}

func (d *download) progress() (int64, int64) {
	d.mu.Lock()
	defer d.mu.Unlock()
	return d.size, d.haveLocked()
}

func (d *download) haveLocked() int64 {
	var have int64
	for c, ok := range d.done {
		if ok {
			n := int64(chunkSize)
			if int64(c+1)*chunkSize > d.size {
				n = d.size - int64(c)*chunkSize
			}
			have += n
		}
	}
	return have
}

// info is everything the PC queue's page needs about a download, read under
// one lock.
func (d *download) info() (size, have int64, failed error, busy, foreground bool) {
	d.mu.Lock()
	defer d.mu.Unlock()
	return d.size, d.haveLocked(), d.failed, len(d.pending) > 0 || d.inFlight > 0,
		time.Since(d.lastServed) < 30*time.Second
}

func (s *store) lookup(item, file string) *download {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.all[key(item, file)]
}

// forget drops a download and its cache files: the console's /forget and the
// PC page's Remove/Download again both end up here.
func (s *store) forget(item, file string) {
	s.mu.Lock()
	d := s.all[key(item, file)]
	delete(s.all, key(item, file))
	s.mu.Unlock()
	if d != nil {
		d.stop() // its workers finish the chunk they're on, then stop
	}
	s.removeSoon(s.cachePath(item, file))
}

// Progress is kept next to the cache file, one byte per chunk.
func loadProgress(path string, n int) []bool {
	done := make([]bool, n)
	if b, err := os.ReadFile(path + ".progress"); err == nil && len(b) == n {
		for i := range b {
			done[i] = b[i] == 1
		}
	}
	return done
}

func saveProgress(path string, done []bool) {
	b := make([]byte, len(done))
	for i, ok := range done {
		if ok {
			b[i] = 1
		}
	}
	os.WriteFile(path+".progress", b, 0o644)
}

// makeRoom removes the least recently used downloads until the cache is under
// its limit, leaving keep, anything still downloading and what the console is
// reading alone. A new download's own size isn't known yet, so the limit is a
// little soft.
func (s *store) makeRoom(keep string) {
	entries, err := os.ReadDir(s.dir)
	if err != nil {
		return
	}
	type cached struct {
		path string
		size int64
		used time.Time
	}
	var files []cached
	var total int64
	for _, e := range entries {
		name := e.Name()
		// Downloads only: not their .progress, nor anything else in a folder
		// the user may keep other things in.
		if e.IsDir() || filepath.Ext(name) != "" || !isDownloadFile(name) {
			continue
		}
		info, err := e.Info()
		if err != nil {
			continue
		}
		files = append(files, cached{filepath.Join(s.dir, name), info.Size(), info.ModTime()})
		total += info.Size()
	}
	if total <= s.maxBytes {
		return
	}
	sort.Slice(files, func(i, j int) bool { return files[i].used.Before(files[j].used) })

	busy := map[string]bool{keep: true}
	s.mu.Lock()
	for _, d := range s.all {
		if size, _ := d.progress(); size == 0 || d.busy() || d.foreground() {
			busy[d.path] = true
		}
	}
	s.mu.Unlock()

	for _, f := range files {
		if total <= s.maxBytes {
			break
		}
		if busy[f.path] {
			continue
		}
		// One used since the helper started is still open, even with all of
		// it here, and Windows won't delete it until its workers let go. Its
		// progress goes only once it has: without that, what's left behind
		// takes its space and is no use to anyone.
		s.mu.Lock()
		for k, d := range s.all {
			if d.path == f.path {
				delete(s.all, k)
				d.stop()
			}
		}
		s.mu.Unlock()
		s.removeSoon(f.path)
		total -= f.size
		log.Printf("made room: removed an old download (%d MB)", f.size>>20)
	}
}

var errForgotten = errors.New("cancelled on the console")

// stop ends a download: no more chunks are started.
func (d *download) stop() {
	d.mu.Lock()
	d.failed = errForgotten
	d.pending = nil
	d.cond.Broadcast()
	d.mu.Unlock()
}

// removeSoon deletes a download's files once its workers have let go of them
// (Windows won't delete a file that's open), trying for half a minute.
func (s *store) removeSoon(path string) {
	go func() {
		for i := 0; i < 30; i++ {
			err := os.Remove(path)
			if err == nil || os.IsNotExist(err) {
				os.Remove(path + ".progress")
				return
			}
			time.Sleep(time.Second)
		}
	}()
}

// have is whether bytes [from, to) are all on disk.
func (d *download) have(from, to int64) bool {
	d.mu.Lock()
	defer d.mu.Unlock()
	for c := from / chunkSize; c*chunkSize < to && int(c) < len(d.done); c++ {
		if !d.done[c] {
			return false
		}
	}
	return true
}

// fetchRange reads bytes [from, to) straight from archive.org, outside the
// chunk queue and its connection pool - for a small read the console is
// waiting on.
func (s *store) fetchRange(d *download, from, to int64) ([]byte, error) {
	resp, err := s.request(d, "GET", fmt.Sprintf("bytes=%d-%d", from, to-1))
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusPartialContent {
		return nil, &statusError{resp.StatusCode, resp.Status}
	}
	body, err := io.ReadAll(io.LimitReader(resp.Body, to-from))
	if err != nil {
		return nil, err
	}
	if int64(len(body)) != to-from {
		return nil, fmt.Errorf("got %d of %d bytes", len(body), to-from)
	}
	return body, nil
}

// separateConnections is an HTTP client transport that gives every request
// its own TCP connection. Go's default speaks HTTP/2 to archive.org, which
// puts every request on one connection - so sixteen "connections" ran at one
// connection's speed (~1 MB/s, where four real ones measured 9 MB/s and
// eight 12, 2026-11-15).
func separateConnections() *http.Transport {
	t := http.DefaultTransport.(*http.Transport).Clone()
	t.ForceAttemptHTTP2 = false
	t.TLSNextProto = map[string]func(string, *tls.Conn) http.RoundTripper{} // no HTTP/2
	// Offer only HTTP/1.1 in the TLS handshake as well: the cloned config
	// still offered "h2", archive.org took it, and an HTTP/1.1 request on an
	// HTTP/2 connection came back as a "malformed HTTP response".
	t.TLSClientConfig = &tls.Config{NextProtos: []string{"http/1.1"}}
	t.MaxIdleConnsPerHost = 32
	t.MaxConnsPerHost = 0
	return t
}

// countingReader adds what it reads to a running total.
type countingReader struct {
	r     io.Reader
	total *atomic.Int64
}

func (c countingReader) Read(p []byte) (int, error) {
	n, err := c.r.Read(p)
	c.total.Add(int64(n))
	return n, err
}
