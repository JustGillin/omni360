package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"regexp"
	"sort"
	"strings"
	"sync"
	"time"
)

// Which of archive.org's servers a download comes from. An item is on a pair
// of them and most have another copy kept elsewhere, and they can be ten
// times apart: 0.3 and 0.5 MB/s from the pair for one game on 2026-12-30, 8.8
// from the copy. archive.org's own redirect goes to any of them, so they're
// compared when a download's turn comes and the fastest is used. The others
// are for when it stops answering.

const (
	compareFrom = 32 << 20        // a smaller file is here before a comparison would be
	probeBytes  = 8 << 20         // read from each server to time it
	probeTime   = 5 * time.Second // at most
	lookupTime  = 5 * time.Second // asking archive.org which servers there are
	chooseWait  = 12 * time.Second

	// A connection slower than this has the servers compared again
	// (compareAgain). It may be the user's own line that's slow, so each time
	// doubles the wait for the next, up to this long.
	slowRate         = 512 << 10
	compareAgainMost = 5 * time.Minute

	// This many failures with nothing finished between them, and a server is
	// left alone for a while: longer each time, and then tried on one
	// connection before the rest go back to it.
	strikesOut = 3
	awayFirst  = 30 * time.Second
	awayMost   = 8 * time.Minute
)

// lookEvery is how often a connection's speed is looked at.
var lookEvery = 5 * time.Second

// compareAgain is how soon the servers can be compared a second time. Soon,
// because one can start quickly and then crawl: on 2026-12-30 one gave a PC
// 13 MB/s for the first five seconds and under 4 from then on. Both are
// variables for the tests.
var compareAgain = 20 * time.Second

// stallAfter is how long a connection may receive nothing before it's
// dropped. archive.org's servers pause for 2 to 4 seconds and carry on by
// themselves (measured 2026-12-30), so well over that. A variable for the
// tests.
var stallAfter = 15 * time.Second

var (
	errStalled = errors.New("nothing arrived for a while")
	errMoved   = errors.New("moving to a faster server")
	errChanged = errors.New("the file changed on archive.org")
)

type server struct {
	url     string
	rate    float64 // bytes a second when last compared
	refused bool    // doesn't have the file, or won't give it
	using   int     // connections on it now
	strikes int
	aways   int
	away    time.Time // left alone until then
	suspect bool      // was left alone, and nothing has finished from it since
}

func (v *server) host() string {
	if u, err := url.Parse(v.url); err == nil {
		return u.Host
	}
	return v.url
}

// servers is the ones a download can come from, best first.
type servers struct {
	mu        sync.Mutex
	all       []*server
	ready     chan struct{} // closed when the first comparison is done
	comparing bool
	next      time.Time // no other comparison before then
	wait      time.Duration
	running   map[*fetch]bool
	runs      int // goes up when the download starts again, with a new list
}

// fetch is one request to a server, from asking to the last byte.
type fetch struct {
	resp   *http.Response
	from   *server // nil if archive.org answered without a redirect
	asked  bool    // archive.org itself chose the server just now
	cancel context.CancelCauseFunc
	ctx    context.Context
	idle   *time.Timer
	list   *servers

	slow  func()    // called when it's crawling, if set
	since time.Time // when this look at its speed began
	got   int64     // and what has come since
}

func (l *servers) reset() {
	l.mu.Lock()
	l.all, l.ready, l.comparing, l.next, l.wait = nil, nil, false, time.Time{}, 0
	l.running = map[*fetch]bool{}
	l.runs++
	l.mu.Unlock()
}

// pick takes the best server that's worth using now; nil is to ask
// archive.org, which redirects to one.
func (l *servers) pick(f *fetch) *server {
	l.mu.Lock()
	defer l.mu.Unlock()
	for _, v := range l.all {
		if v.refused || time.Now().Before(v.away) || (v.suspect && v.using > 0) {
			continue
		}
		l.use(f, v)
		return v
	}
	return nil
}

// use notes that f is on v. Called with l.mu held.
func (l *servers) use(f *fetch, v *server) {
	v.using++
	f.from = v
	if l.running == nil {
		l.running = map[*fetch]bool{}
	}
	l.running[f] = true
}

// redirected notes the server archive.org sent f to.
func (l *servers) redirected(f *fetch, to string) (isNew bool) {
	l.mu.Lock()
	defer l.mu.Unlock()
	v, isNew := l.add(to)
	v.refused = false // it was just told to give us the file
	l.use(f, v)
	return isNew
}

// add is the server at u's host, new to the list or not. Called with l.mu held.
func (l *servers) add(u string) (v *server, isNew bool) {
	v = &server{url: u}
	for _, o := range l.all {
		if o.host() == v.host() {
			return o, false
		}
	}
	l.all = append(l.all, v)
	return v, true
}

func (l *servers) refuse(v *server) {
	l.mu.Lock()
	if v != nil {
		v.refused = true
	}
	l.mu.Unlock()
}

// strike is a request to v failing.
func (l *servers) strike(v *server) {
	l.mu.Lock()
	defer l.mu.Unlock()
	if v == nil || time.Now().Before(v.away) {
		return // its other connections, failing with it
	}
	v.strikes++
	if v.strikes < strikesOut && !v.suspect {
		return
	}
	wait := awayMost
	if v.aways < 4 {
		wait = awayFirst << v.aways
	}
	v.strikes, v.suspect, v.away = 0, true, time.Now().Add(wait)
	v.aways++
	log.Printf("%s keeps failing - leaving it alone for %v", v.host(), wait)
}

// finished is a request to v having gone without trouble.
func (l *servers) finished(v *server) {
	l.mu.Lock()
	if v != nil {
		v.strikes, v.aways, v.suspect = 0, 0, false
	}
	l.mu.Unlock()
}

// open asks for a range of the file, from the best server or, with none to
// use, from archive.org. close the fetch when done with it.
func (s *store) open(d *download, rangeHeader string) (*fetch, error) {
	f := &fetch{list: &d.servers}
	f.ctx, f.cancel = context.WithCancelCause(context.Background())
	f.idle = time.AfterFunc(stallAfter, func() { f.cancel(errStalled) })
	target := ""
	if v := d.servers.pick(f); v != nil {
		target = v.url
	} else {
		target, f.asked = archiveURL(d.item, d.file), true
	}
	resp, err := s.ask(f.ctx, d, target, rangeHeader)
	if err != nil {
		err = f.why(err)
		if !errors.Is(err, errMoved) {
			d.servers.strike(f.from) // no answer at all
		}
		f.close()
		return nil, err
	}
	f.resp, f.since = resp, time.Now()
	if to := resp.Request.URL.String(); f.asked && to != target {
		if d.servers.redirected(f, to) {
			log.Printf("%s comes from %s", d.file, resp.Request.URL.Host)
		}
	}
	return f, nil
}

func (s *store) ask(ctx context.Context, d *download, target, rangeHeader string) (*http.Response, error) {
	req, err := http.NewRequestWithContext(ctx, "GET", target, nil)
	if err != nil {
		return nil, err
	}
	if d.auth != "" {
		req.Header.Set("Authorization", d.auth)
	}
	req.Header.Set("Range", rangeHeader)
	req.Header.Set("User-Agent", "Omni360Helper/1")
	return s.http.Do(req)
}

func (f *fetch) Read(p []byte) (int, error) {
	n, err := f.resp.Body.Read(p)
	if n > 0 {
		f.idle.Reset(stallAfter)
	}
	f.got += int64(n)
	if took := time.Since(f.since); took > lookEvery {
		if f.slow != nil && float64(f.got) < slowRate*took.Seconds() {
			f.slow()
		}
		f.since, f.got = time.Now(), 0
	}
	return n, f.why(err)
}

// why is what stopped it, in place of the "context canceled" that comes of it.
func (f *fetch) why(err error) error {
	if err != nil && err != io.EOF && context.Cause(f.ctx) != nil {
		return context.Cause(f.ctx)
	}
	return err
}

func (f *fetch) close() {
	f.idle.Stop()
	f.cancel(nil)
	if f.resp != nil {
		f.resp.Body.Close()
	}
	f.list.mu.Lock()
	if f.list.running[f] {
		delete(f.list.running, f)
	}
	if f.from != nil {
		f.from.using--
	}
	f.list.mu.Unlock()
}

// check is whether the answer is the range asked for, of the file as it was
// when the download started.
func (f *fetch) check(from, size int64) error {
	if f.resp.StatusCode != http.StatusPartialContent {
		e := &statusError{code: f.resp.StatusCode, status: f.resp.Status}
		if e.refusal() {
			f.list.refuse(f.from)
			e.final = f.asked || f.from == nil
		} else {
			f.list.strike(f.from) // busy, or broken
		}
		return e
	}
	a, total, err := contentRange(f.resp)
	if err != nil {
		return err
	}
	if a != from || total != size {
		if f.asked {
			return errChanged
		}
		f.list.refuse(f.from) // an older or newer copy than the others
		return fmt.Errorf("%s has a different copy", f.from.host())
	}
	return nil
}

func contentRange(resp *http.Response) (from, total int64, err error) {
	var to int64
	if _, err := fmt.Sscanf(resp.Header.Get("Content-Range"), "bytes %d-%d/%d", &from, &to, &total); err != nil {
		return 0, 0, errors.New("no size from archive.org")
	}
	return from, total, nil
}

// chooseServer has the servers compared the first time it's called for a
// download, and waits for that: with the download's own connections running,
// the server they're on would look slower than it is.
func (s *store) chooseServer(d *download) {
	if d.size < compareFrom {
		return
	}
	l := &d.servers
	l.mu.Lock()
	if l.ready == nil {
		ready := make(chan struct{})
		l.ready, l.comparing = ready, true
		go func() {
			s.compareServers(d)
			close(ready)
		}()
	}
	ready := l.ready
	l.mu.Unlock()
	select {
	case <-ready:
	case <-time.After(chooseWait):
	}
}

// crawling is one of a download's connections going slowly: the servers are
// compared again beside it, unless that was done a moment ago.
func (s *store) crawling(d *download) {
	l := &d.servers
	l.mu.Lock()
	start := !l.comparing && !l.next.IsZero() && time.Now().After(l.next)
	if start {
		l.comparing = true
	}
	l.mu.Unlock()
	if start {
		go s.compareServers(d)
	}
}

func (s *store) compareServers(d *download) {
	l := &d.servers
	l.mu.Lock()
	run := l.runs
	known := ""
	if len(l.all) > 0 {
		known = l.all[0].url
	}
	l.mu.Unlock()

	copies := s.findCopies(known)

	l.mu.Lock()
	if l.runs != run {
		l.mu.Unlock()
		return
	}
	for _, u := range copies {
		l.add(u)
	}
	var try []*server
	for _, v := range l.all {
		if !v.refused {
			try = append(try, v)
		}
	}
	l.mu.Unlock()

	rates := make([]float64, len(try))
	if len(try) > 1 {
		ctx, cancel := context.WithTimeout(context.Background(), probeTime)
		var wg sync.WaitGroup
		var first sync.Once
		began := time.Now()
		for i, v := range try {
			wg.Add(1)
			go func() {
				defer wg.Done()
				n, whole := s.probe(ctx, d, v)
				took := max(time.Since(began), time.Millisecond) // a refusal can take no time at all
				rates[i] = float64(n) / took.Seconds()
				if whole {
					// The rest get as long again: any that aren't done by
					// then are less than half as fast.
					first.Do(func() { time.AfterFunc(max(took, 500*time.Millisecond), cancel) })
				}
			}()
		}
		wg.Wait()
		cancel()
	}

	l.mu.Lock()
	defer l.mu.Unlock()
	if l.runs != run {
		return
	}
	l.comparing = false
	if len(try) > 1 {
		was := l.all[0]
		for i, v := range try {
			v.rate = rates[i]
		}
		// Not worth moving for a little: they vary from one second to the next.
		worth := func(v *server) float64 {
			if v.refused {
				return -1
			}
			if v == was {
				return v.rate * 1.5
			}
			return v.rate
		}
		sort.SliceStable(l.all, func(i, j int) bool { return worth(l.all[i]) > worth(l.all[j]) })
		best := l.all[0]
		var each []string
		for _, v := range l.all {
			each = append(each, fmt.Sprintf("%s %.1f MB/s", v.host(), v.rate/(1<<20)))
		}
		log.Printf("%s: using the fastest of %s", d.file, strings.Join(each, ", "))
		for f := range l.running {
			if f.from != best && f.from.rate*2 <= best.rate {
				f.cancel(errMoved)
			}
		}
	}
	l.wait = min(max(l.wait*2, compareAgain), compareAgainMost)
	l.next = time.Now().Add(l.wait)
}

// probe reads a little of the file from v, from its middle. whole is whether
// all of it came before ctx ran out.
func (s *store) probe(ctx context.Context, d *download, v *server) (n int64, whole bool) {
	from := (d.size - probeBytes) / 2
	resp, err := s.ask(ctx, d, v.url, fmt.Sprintf("bytes=%d-%d", from, from+probeBytes-1))
	if err != nil {
		return 0, false
	}
	defer resp.Body.Close()
	a, total, err := contentRange(resp)
	if resp.StatusCode != http.StatusPartialContent || err != nil || a != from || total != d.size {
		if resp.StatusCode < 500 && resp.StatusCode != http.StatusTooManyRequests {
			d.servers.refuse(v)
		}
		return 0, false
	}
	n, err = io.Copy(io.Discard, io.LimitReader(resp.Body, probeBytes))
	return n, err == nil && n == probeBytes
}

// metadataURL and copyURL are variables so the tests can use servers of their own.
var metadataURL = func(item, field string) string {
	return "https://archive.org/metadata/" + item + "/" + field
}

var archiveHost = regexp.MustCompile(`^[a-z0-9-]+(\.[a-z0-9-]+)*\.archive\.org$`)

// copyURL is where a server's copy is, or "" for a server that isn't
// archive.org's: the user's keys go with every request.
var copyURL = func(host, path string) string {
	if !archiveHost.MatchString(host) || !strings.HasPrefix(path, "/") {
		return ""
	}
	return "https://" + host + path
}

// findCopies is every server with a copy of the file at known, a storage
// server's own address: https://<server>/<n>/items/<item>/<file>. The console
// has the same in SharedFindServers (src/downloadFile.cpp).
func (s *store) findCopies(known string) []string {
	u, err := url.Parse(known)
	if err != nil {
		return nil
	}
	_, rest, ok := strings.Cut(u.EscapedPath(), "/items/")
	item, file, ok2 := strings.Cut(rest, "/")
	if !ok || !ok2 || item == "" || file == "" {
		return nil
	}
	ctx, cancel := context.WithTimeout(context.Background(), lookupTime)
	defer cancel()
	var pair []string
	var dir string
	var elsewhere []struct{ Server, Dir string }
	var wg sync.WaitGroup
	for field, into := range map[string]any{"workable_servers": &pair, "dir": &dir, "alternate_locations/workable": &elsewhere} {
		wg.Add(1)
		go func() {
			defer wg.Done()
			s.metadata(ctx, item, field, into)
		}()
	}
	wg.Wait()

	var found []string
	add := func(host, dir string) {
		if dir == "" {
			return
		}
		if c := copyURL(host, dir+"/"+file); c != "" {
			found = append(found, c)
		}
	}
	for _, e := range elsewhere {
		add(e.Server, e.Dir)
	}
	for _, host := range pair {
		add(host, dir)
	}
	return found
}

// metadata reads the "result" of one field of an item's metadata. Without it
// there's one server fewer to choose from, and that's all.
func (s *store) metadata(ctx context.Context, item, field string, into any) {
	req, err := http.NewRequestWithContext(ctx, "GET", metadataURL(item, field), nil)
	if err != nil {
		return
	}
	req.Header.Set("User-Agent", "Omni360Helper/1")
	resp, err := s.http.Do(req)
	if err != nil {
		return
	}
	defer resp.Body.Close()
	var reply struct{ Result json.RawMessage }
	if json.NewDecoder(io.LimitReader(resp.Body, 1<<20)).Decode(&reply) == nil && len(reply.Result) > 0 {
		json.Unmarshal(reply.Result, into)
	}
}
