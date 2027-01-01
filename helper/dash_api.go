package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"image"
	_ "image/gif"
	_ "image/jpeg"
	"image/png"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Extra LAN endpoints for the OmniDash phone app. Every route checks the
// helper's dash token (?k=), never the console's pairing token: the phone is a
// remote control for the helper, not a console installing bytes.

// writeDashJSON always sends Content-Length so the phone's non-blocking HTTP
// reader never has to reassemble chunked bodies from a Go server.
func writeDashJSON(w http.ResponseWriter, status int, v any) {
	b, err := json.Marshal(v)
	if err != nil {
		http.Error(w, "encode failed", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "application/json; charset=utf-8")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Length", strconv.Itoa(len(b)))
	w.WriteHeader(status)
	_, _ = w.Write(b)
}

func writeDashErr(w http.ResponseWriter, status int, code, msg string) {
	writeDashJSON(w, status, map[string]any{
		"ok":      false,
		"code":    code,
		"message": msg,
	})
}

func dashGuard(auth dashAuth, method string, h http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if auth == nil || !auth.active() {
			http.NotFound(w, r)
			return
		}
		if !dashAllowed(r, auth) {
			writeDashErr(w, http.StatusUnauthorized, "unauthorized", "unauthorized")
			return
		}
		if r.Method != method {
			writeDashErr(w, http.StatusMethodNotAllowed, "method", "method not allowed")
			return
		}
		h(w, r)
	}
}

type dashCatalogItem struct {
	ID     int    `json:"id"`
	Name   string `json:"name"`
	P      string `json:"p"`
	Size   int64  `json:"size"`
	Discs  int    `json:"discs"`
	TID    string `json:"tid,omitempty"`
	Queued bool   `json:"queued"`
}

type dashPlatformCounts struct {
	All  int `json:"all"`
	X360 int `json:"x360"`
	Xbox int `json:"xbox"`
	XBLA int `json:"xbla"`
	XBLG int `json:"xblig"`
}

type dashCatalogReply struct {
	OK        bool               `json:"ok"`
	Total     int                `json:"total"`
	Offset    int                `json:"offset"`
	Limit     int                `json:"limit"`
	KeysSaved bool               `json:"keys_saved"`
	Counts    dashPlatformCounts `json:"counts"`
	Items     []dashCatalogItem  `json:"items"`
}

var (
	dashLowerOnce  sync.Once
	dashLowerNames []string
)

func dashLowerCatalogNames() []string {
	dashLowerOnce.Do(func() {
		games := embeddedCatalog.Games
		dashLowerNames = make([]string, len(games))
		for i, g := range games {
			dashLowerNames[i] = strings.ToLower(g.Name)
		}
	})
	return dashLowerNames
}

func dashValidPlatform(p string) bool {
	switch p {
	case "", "all", "x360", "xbox", "xbla", "xblig":
		return true
	}
	return false
}

func (q *pcQueue) queuedFileSet() map[string]bool {
	out := map[string]bool{}
	if q == nil {
		return out
	}
	for _, j := range q.snapshot().Jobs {
		out[j.Item+"\x00"+j.File] = true
	}
	return out
}

func gameQueued(g catalogGame, set map[string]bool) bool {
	for _, f := range g.Files {
		if set[f[0]+"\x00"+f[1]] {
			return true
		}
	}
	return false
}

func handleDashCatalog(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		vals := r.URL.Query()
		plat := vals.Get("p")
		if !dashValidPlatform(plat) {
			plat = "all"
		}
		query := strings.ToLower(strings.TrimSpace(vals.Get("q")))
		if len(query) > 120 {
			query = query[:120]
		}
		sortBy := vals.Get("sort")
		if sortBy != "size_desc" && sortBy != "size_asc" {
			sortBy = "name"
		}
		off, _ := strconv.Atoi(vals.Get("off"))
		if off < 0 {
			off = 0
		}
		limit, _ := strconv.Atoi(vals.Get("limit"))
		if limit <= 0 || limit > 100 {
			limit = 48
		}
		letter := strings.ToUpper(strings.TrimSpace(vals.Get("letter")))
		if letter != "" {
			c := letter[0]
			if (c < 'A' || c > 'Z') && c != '#' {
				letter = ""
			}
		}

		lowerNames := dashLowerCatalogNames()
		games := embeddedCatalog.Games
		keysSaved := q != nil && q.snapshot().KeysSaved
		var counts dashPlatformCounts
		matches := make([]int, 0, 256)
		matchPlat := func(p string) bool { return plat == "all" || p == plat }

		for i, g := range games {
			if query != "" && !strings.Contains(lowerNames[i], query) {
				continue
			}
			switch g.Platform {
			case "x360":
				counts.X360++
			case "xbox":
				counts.Xbox++
			case "xbla":
				counts.XBLA++
			case "xblig":
				counts.XBLG++
			}
			counts.All++
			if !matchPlat(g.Platform) {
				continue
			}
			if letter != "" {
				c := strings.ToUpper(string([]rune(g.Name)[0]))
				isLetter := c[0] >= 'A' && c[0] <= 'Z'
				if letter == "#" && isLetter {
					continue
				}
				if letter != "#" && c != letter {
					continue
				}
			}
			matches = append(matches, i)
		}

		if sortBy != "name" {
			sort.Slice(matches, func(a, b int) bool {
				sa, sb := games[matches[a]].Size, games[matches[b]].Size
				if sortBy == "size_desc" {
					return sa > sb
				}
				return sa < sb
			})
		}

		total := len(matches)
		if off > total {
			off = total
		}
		end := off + limit
		if end > total {
			end = total
		}
		qset := q.queuedFileSet()
		items := make([]dashCatalogItem, 0, end-off)
		for _, idx := range matches[off:end] {
			g := games[idx]
			it := dashCatalogItem{
				ID: idx, Name: g.Name, P: g.Platform,
				Size: g.Size, Discs: len(g.Files),
				Queued: gameQueued(g, qset),
			}
			if idx < len(dashCatalogMetas) && dashCatalogMetas[idx].TitleID != 0 {
				it.TID = hex8(dashCatalogMetas[idx].TitleID)
			}
			items = append(items, it)
		}
		writeDashJSON(w, http.StatusOK, dashCatalogReply{
			OK: true, Total: total, Offset: off, Limit: limit,
			KeysSaved: keysSaved, Counts: counts, Items: items,
		})
	}
}

func hex8(v uint32) string {
	const digits = "0123456789ABCDEF"
	b := [8]byte{}
	for i := 7; i >= 0; i-- {
		b[i] = digits[v&15]
		v >>= 4
	}
	return string(b[:])
}

type dashQueueReply struct {
	OK        bool         `json:"ok"`
	KeysSaved bool         `json:"keys_saved"`
	Jobs      []pcJobState `json:"jobs"`
}

func handleDashQueueGet(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		st := pcState{}
		if q != nil {
			st = q.snapshot()
		}
		writeDashJSON(w, http.StatusOK, dashQueueReply{OK: true, KeysSaved: st.KeysSaved, Jobs: st.Jobs})
	}
}

func decodeDashBody(w http.ResponseWriter, r *http.Request, maxBytes int64, v any) bool {
	r.Body = http.MaxBytesReader(w, r.Body, maxBytes)
	if err := json.NewDecoder(r.Body).Decode(v); err != nil {
		writeDashErr(w, http.StatusBadRequest, "bad_json", "Couldn't read the request body.")
		return false
	}
	return true
}

func handleDashQueueAdd(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			ID int `json:"id"`
		}
		if !decodeDashBody(w, r, 4096, &in) {
			return
		}
		if q == nil {
			writeDashErr(w, http.StatusServiceUnavailable, "no_queue", "Download queue is not running.")
			return
		}
		name, n, err := q.enqueueGame(in.ID)
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "queue_rejected", err.Error())
			return
		}
		msg := "Queued on the PC: " + name
		if n > 1 {
			msg += " (plyt: " + strconv.Itoa(n) + ")"
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "message": msg, "added": n})
	}
}

func handleDashQueueRetry(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Item string `json:"item"`
			File string `json:"file"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		if in.Item == "" || in.File == "" || q == nil {
			writeDashErr(w, http.StatusBadRequest, "bad_args", "item and file are needed")
			return
		}
		if err := q.retryJob(in.Item, in.File); err != nil {
			writeDashErr(w, http.StatusBadRequest, "retry_failed", err.Error())
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}
}

func handleDashQueueRemove(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Item string `json:"item"`
			File string `json:"file"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		if in.Item == "" || in.File == "" || q == nil {
			writeDashErr(w, http.StatusBadRequest, "bad_args", "item and file are needed")
			return
		}
		if err := q.removeJob(in.Item, in.File); err != nil {
			writeDashErr(w, http.StatusConflict, "remove_failed", err.Error())
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}
}

// Archive.org keys are stored only in the helper's data folder (0600). They
// travel in a POST body, never in a URL, and are never returned by any API.
func handleDashKeysSave(q *pcQueue) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Access string `json:"access"`
			Secret string `json:"secret"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		if q == nil {
			writeDashErr(w, http.StatusServiceUnavailable, "no_queue", "Download queue is not running.")
			return
		}
		msg, err := q.saveUserKeys(in.Access, in.Secret)
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "keys_rejected", err.Error())
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "message": msg})
	}
}

// registerDashExtra wires the LAN endpoints OmniDash calls alongside the
// original handlers in registerHandlers.
func registerDashExtra(mux *http.ServeMux, q *pcQueue, auth dashAuth, ftpCfg dashFTPConfig, dataDir string, consoleAddr func() string) {
	mux.HandleFunc("/api/dash/catalog", dashGuard(auth, http.MethodGet, handleDashCatalog(q)))
	mux.HandleFunc("/api/dash/queue", dashGuard(auth, http.MethodGet, handleDashQueueGet(q)))
	mux.HandleFunc("/api/dash/queue/add", dashGuard(auth, http.MethodPost, handleDashQueueAdd(q)))
	mux.HandleFunc("/api/dash/queue/retry", dashGuard(auth, http.MethodPost, handleDashQueueRetry(q)))
	mux.HandleFunc("/api/dash/queue/remove", dashGuard(auth, http.MethodPost, handleDashQueueRemove(q)))
	mux.HandleFunc("/api/dash/keys", dashGuard(auth, http.MethodPost, handleDashKeysSave(q)))
	mux.HandleFunc("/api/dash/cover", dashGuard(auth, http.MethodGet, handleDashCover(newDashCoverCache(dataDir))))

	setGameTitlesPath(filepath.Join(dataDir, "title_names.json"))
	fb := &ftpBridge{cfg: ftpCfg, consoleAddr: consoleAddr}
	gs := newDashGamesStore()
	gs.setDataDir(dataDir)
	registerDashFTPRoutes(mux, auth, fb)
	registerDashGames(mux, auth, fb, gs)
	probe := newTitleProbe()
	consoleTitle := func() string {
		host := ""
		if consoleAddr != nil {
			host = consoleAddr()
		}
		return probe.current(host) // xbeinfo RUNNING title or "" on failure
	}
	registerDashMarksRoutes(mux, auth, fb, gs, dataDir, consoleTitle)
	registerDashDiagRoutes(mux, auth, fb, gs)
}

// --- Store cover art (downloaded and scaled on the PC, sent as raw RGBA) ---

const (
	dashCoverW = 256
	dashCoverH = 144
)

var dashCoverHTTP = &http.Client{Timeout: 9 * time.Second}

type dashCoverCache struct {
	mu      sync.Mutex
	dir     string
	mem     map[int][]byte
	order   []int
	missing map[int]time.Time
}

func newDashCoverCache(dataDir string) *dashCoverCache {
	return &dashCoverCache{
		dir:     filepath.Join(dataDir, "dash_covers"),
		mem:     make(map[int][]byte, 128),
		missing: make(map[int]time.Time),
	}
}

func (c *dashCoverCache) remember(id int, rgba []byte) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if _, ok := c.mem[id]; !ok {
		c.order = append(c.order, id)
		if len(c.order) > 128 {
			delete(c.mem, c.order[0])
			c.order = c.order[1:]
		}
	}
	c.mem[id] = rgba
}

func (c *dashCoverCache) diskPath(id int) string { return filepath.Join(c.dir, hexInt(id)+".png") }

func hexInt(v int) string { return strconv.FormatInt(int64(v), 16) }

func (c *dashCoverCache) load(id int) []byte {
	c.mu.Lock()
	if b, ok := c.mem[id]; ok {
		c.mu.Unlock()
		return b
	}
	c.mu.Unlock()

	if f, err := os.Open(c.diskPath(id)); err == nil {
		defer f.Close()
		if img, err := png.Decode(f); err == nil {
			rgba := rgbaFromImage(img, dashCoverW, dashCoverH)
			c.remember(id, rgba)
			return rgba
		}
	}
	return nil
}

func (c *dashCoverCache) saveDisk(id int, rgba []byte) {
	if c.dir == "" {
		return
	}
	_ = os.MkdirAll(c.dir, 0o755)
	img := &image.RGBA{
		Pix:    rgba,
		Stride: dashCoverW * 4,
		Rect:   image.Rect(0, 0, dashCoverW, dashCoverH),
	}
	var buf bytes.Buffer
	if png.Encode(&buf, img) == nil {
		tmp := c.diskPath(id) + ".tmp"
		if os.WriteFile(tmp, buf.Bytes(), 0o644) == nil {
			_ = os.Rename(tmp, c.diskPath(id))
		}
	}
}

func (c *dashCoverCache) get(id int) ([]byte, error) {
	if id < 0 || id >= len(embeddedCatalog.Games) {
		return nil, errors.New("bad id")
	}
	if b := c.load(id); b != nil {
		return b, nil
	}
	c.mu.Lock()
	if t, ok := c.missing[id]; ok && time.Since(t) < 6*time.Hour {
		c.mu.Unlock()
		return nil, errors.New("no cover")
	}
	c.mu.Unlock()

	tid := uint32(0)
	if id < len(dashCatalogMetas) {
		tid = dashCatalogMetas[id].TitleID
	}
	var urls []string
	if tid != 0 && (tid&0xFF000000) != 0xEC000000 {
		urls = append(urls, "http://download.xbox.com/content/images/66acd000-77fe-1000-9115-d802"+hexLower8(tid)+"/1033/background.jpg")
	}
	if u, ok := dashLBBackgrounds[tid]; tid != 0 && ok {
		urls = append(urls, "https://images.launchbox-app.com/"+u)
	}
	if u, ok := dashLBFronts[tid]; tid != 0 && ok {
		urls = append(urls, "https://images.launchbox-app.com/"+u)
	}

	for _, u := range urls {
		img, err := fetchImage(dashCoverHTTP, u, nil)
		if err != nil {
			continue
		}
		rgba := rgbaFromImage(img, dashCoverW, dashCoverH)
		c.remember(id, rgba)
		c.saveDisk(id, rgba)
		return rgba, nil
	}

	c.mu.Lock()
	c.missing[id] = time.Now()
	c.mu.Unlock()
	return nil, errors.New("no cover")
}

func hexLower8(v uint32) string {
	s := strings.ToLower(hex8(v))
	return s
}

func fetchImage(client *http.Client, url string, hdr http.Header) (image.Image, error) {
	req, err := http.NewRequest(http.MethodGet, url, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", "Omni360Helper/1")
	for k, vv := range hdr {
		req.Header[k] = vv
	}
	resp, err := client.Do(req)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))
		return nil, errors.New("http status " + strconv.Itoa(resp.StatusCode))
	}
	data, err := io.ReadAll(io.LimitReader(resp.Body, 8<<20+1))
	if err != nil || len(data) == 0 || len(data) > 8<<20 {
		return nil, errors.New("bad image size")
	}
	img, _, err := image.Decode(bytes.NewReader(data))
	if err != nil {
		return nil, err
	}
	return img, nil
}

// squareCropCenter crops the largest centered square of src so square icon
// slots get full-bleed artwork instead of letterbox bars. SubImage keeps
// bounds coordinates, which rgbaFromImage already honors via b.Min.
func squareCropCenter(src image.Image) image.Image {
	b := src.Bounds()
	w, h := b.Dx(), b.Dy()
	if w <= 0 || h <= 0 || w == h {
		return src
	}
	side := w
	if h < side {
		side = h
	}
	x0 := b.Min.X + (w-side)/2
	y0 := b.Min.Y + (h-side)/2
	if sub, ok := src.(interface {
		SubImage(image.Rectangle) image.Image
	}); ok {
		return sub.SubImage(image.Rect(x0, y0, x0+side, y0+side))
	}
	return src
}

// rgbaFromImage scales src to fit inside w x h on a #161616 background with
// bilinear interpolation, returning straight (non-premultiplied) RGBA8 bytes.
// Blood's texture uploader expects straight-alpha sRGB RGBA8.
func rgbaFromImage(src image.Image, w, h int) []byte {
	pix := make([]byte, w*h*4)
	for i := 0; i < len(pix); i += 4 {
		pix[i], pix[i+1], pix[i+2], pix[i+3] = 0x16, 0x16, 0x16, 0xFF
	}
	b := src.Bounds()
	sw, sh := b.Dx(), b.Dy()
	if sw <= 0 || sh <= 0 {
		return pix
	}
	scaleX := float64(w) / float64(sw)
	scaleY := float64(h) / float64(sh)
	s := scaleX
	if scaleY < scaleX {
		s = scaleY
	}
	dw := int(float64(sw)*s + 0.5)
	dh := int(float64(sh)*s + 0.5)
	if dw < 1 {
		dw = 1
	}
	if dh < 1 {
		dh = 1
	}
	ox := (w - dw) / 2
	oy := (h - dh) / 2

	for y := 0; y < dh; y++ {
		sy := (float64(y)+0.5)/float64(dh)*float64(sh) - 0.5
		if sy < 0 {
			sy = 0
		}
		if sy > float64(sh-1) {
			sy = float64(sh - 1)
		}
		y0 := int(sy)
		fy := sy - float64(y0)
		y1 := y0 + 1
		if y1 >= sh {
			y1 = sh - 1
		}
		for x := 0; x < dw; x++ {
			sx := (float64(x)+0.5)/float64(dw)*float64(sw) - 0.5
			if sx < 0 {
				sx = 0
			}
			if sx > float64(sw-1) {
				sx = float64(sw - 1)
			}
			x0 := int(sx)
			fx := sx - float64(x0)
			x1 := x0 + 1
			if x1 >= sw {
				x1 = sw - 1
			}
			r00, g00, b00, a00 := src.At(b.Min.X+x0, b.Min.Y+y0).RGBA()
			r10, g10, b10, a10 := src.At(b.Min.X+x1, b.Min.Y+y0).RGBA()
			r01, g01, b01, a01 := src.At(b.Min.X+x0, b.Min.Y+y1).RGBA()
			r11, g11, b11, a11 := src.At(b.Min.X+x1, b.Min.Y+y1).RGBA()
			// Interpolate 16-bit channels then scale 65535 -> 255 with integer math
			// (never wraps 256 back to 0 like an unclamped byte cast).
			lerp2 := func(v00, v10, v01, v11 uint32) byte {
				top := float64(v00)*(1-fx) + float64(v10)*fx
				bot := float64(v01)*(1-fx) + float64(v11)*fx
				v := top*(1-fy) + bot*fy
				if v < 0 {
					v = 0
				}
				if v > 65535 {
					v = 65535
				}
				n := uint32(v + 0.5)
				return byte((n*255 + 32767) / 65535)
			}
			o := ((oy+y)*w + (ox + x)) * 4
			a := lerp2(a00, a10, a01, a11)
			r := lerp2(r00, r10, r01, r11)
			g := lerp2(g00, g10, g01, g11)
			bc := lerp2(b00, b10, b01, b11)
			if a == 255 {
				pix[o], pix[o+1], pix[o+2] = r, g, bc
			} else if a > 0 {
				// Channels from RGBA() are premultiplied; composite over background.
				alpha := float64(a) / 255.0
				bg := [3]float64{0x16, 0x16, 0x16}
				ch := [3]byte{r, g, bc}
				for c := 0; c < 3; c++ {
					out := float64(ch[c]) + bg[c]*(1-alpha)
					pix[o+c] = byte(out + 0.5)
				}
			}
			pix[o+3] = 0xFF
		}
	}
	return pix
}

func handleDashCover(cc *dashCoverCache) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		id, err := strconv.Atoi(r.URL.Query().Get("id"))
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "bad_id", "bad id")
			return
		}
		rgba, err := cc.get(id)
		if err != nil || len(rgba) != dashCoverW*dashCoverH*4 {
			writeDashErr(w, http.StatusNotFound, "no_cover", "no cover for this game")
			return
		}
		w.Header().Set("Content-Type", "application/octet-stream")
		w.Header().Set("Content-Length", strconv.Itoa(len(rgba)))
		w.Header().Set("X-Img-W", strconv.Itoa(dashCoverW))
		w.Header().Set("X-Img-H", strconv.Itoa(dashCoverH))
		w.Header().Set("Cache-Control", "max-age=3600")
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write(rgba)
	}
}
