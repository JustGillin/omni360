package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"image"
	"image/color"
	"image/png"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"net/url"
	"path"
	"strconv"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestDashExtraAuthCatalogAndQueue(t *testing.T) {
	if len(dashCatalogMetas) != len(embeddedCatalog.Games) {
		t.Fatalf("dashCatalogMetas len %d != catalog %d", len(dashCatalogMetas), len(embeddedCatalog.Games))
	}
	// Names to metadata checks catch a catalog reorder across every platform.
	spot := []struct {
		name    string
		titleID uint32
		regions uint32
	}{
		{"007: Blood Stone", 0x4156081F, 0xD},
		{"007: Agent Under Fire", 0x4541000D, 0x5},
		{"0 Day Attack on Earth", 0x584109B7, 0},
		{"0 Gravity Y3030", 0x584E07D2, 0},
	}
	for _, want := range spot {
		found := false
		for i := range embeddedCatalog.Games {
			if embeddedCatalog.Games[i].Name != want.name {
				continue
			}
			found = true
			if dashCatalogMetas[i].TitleID != want.titleID || dashCatalogMetas[i].Regions != want.regions {
				t.Fatalf("%s meta = {0x%08X, 0x%X}, want {0x%08X, 0x%X}",
					want.name, dashCatalogMetas[i].TitleID, dashCatalogMetas[i].Regions, want.titleID, want.regions)
			}
			break
		}
		if !found {
			t.Fatalf("%s not found in catalog", want.name)
		}
	}
	dir := t.TempDir()
	s := newStore(dir, 2, 1<<30)
	q := newPcQueue(s, dir)
	q.keys = archiveKeys{Access: "ak", Secret: "sk"} // set in memory; q.run() not started

	mux := http.NewServeMux()
	registerDashExtra(mux, q, fixedDashAuth("dtok"), dashFTPConfig{}, dir, func() string { return "" })
	srv := httptest.NewServer(mux)
	defer srv.Close()

	for _, p := range []string{
		"/api/dash/catalog", "/api/dash/queue", "/api/dash/cover?id=0",
		"/api/dash/ftp/list?path=/", "/api/dash/games",
	} {
		r, err := http.Get(srv.URL + p)
		if err != nil {
			t.Fatal(err)
		}
		io.Copy(io.Discard, r.Body)
		r.Body.Close()
		if r.StatusCode != http.StatusUnauthorized {
			t.Fatalf("no token %s: status %d, want 401", p, r.StatusCode)
		}
		sep := "?"
		if strings.Contains(p, "?") {
			sep = "&"
		}
		r, err = http.Get(srv.URL + p + sep + "k=wrong")
		if err != nil {
			t.Fatal(err)
		}
		io.Copy(io.Discard, r.Body)
		r.Body.Close()
		if r.StatusCode != http.StatusUnauthorized {
			t.Fatalf("wrong token %s: status %d, want 401", p, r.StatusCode)
		}
	}

	resp, err := http.Post(srv.URL+"/api/dash/catalog?k=dtok", "application/json", strings.NewReader("{}"))
	if err != nil {
		t.Fatal(err)
	}
	resp.Body.Close()
	if resp.StatusCode != http.StatusMethodNotAllowed {
		t.Fatalf("POST catalog status = %d, want 405", resp.StatusCode)
	}

	// Search + platform filter + pagination.
	cget := func(query string) dashCatalogReply {
		t.Helper()
		r, err := http.Get(srv.URL + "/api/dash/catalog?k=dtok&" + query)
		if err != nil {
			t.Fatal(err)
		}
		defer r.Body.Close()
		if r.StatusCode != http.StatusOK {
			t.Fatalf("catalog HTTP %d", r.StatusCode)
		}
		var out dashCatalogReply
		if err := json.NewDecoder(r.Body).Decode(&out); err != nil {
			t.Fatal(err)
		}
		return out
	}
	page1 := cget("p=x360&q=halo&off=0&limit=5")
	if !page1.OK || page1.Total < 2 || len(page1.Items) == 0 || len(page1.Items) > 5 {
		t.Fatalf("halo page1 = %+v", page1)
	}
	for _, it := range page1.Items {
		if it.P != "x360" || !strings.Contains(strings.ToLower(it.Name), "halo") {
			t.Fatalf("unexpected item %+v", it)
		}
	}
	page2 := cget("p=x360&q=halo&off=5&limit=5")
	if page2.Total != page1.Total {
		t.Fatalf("page totals differ: %d vs %d", page1.Total, page2.Total)
	}
	if len(page2.Items) > 0 && page2.Items[0].ID == page1.Items[0].ID {
		t.Fatalf("pagination repeated first item id %d", page2.Items[0].ID)
	}

	// Queue add / queue listing / queued flag in catalog / remove.
	target := page1.Items[0]
	body := fmt.Sprintf(`{"id":%d}`, target.ID)
	r, err := http.Post(srv.URL+"/api/dash/queue/add?k=dtok", "application/json", strings.NewReader(body))
	if err != nil {
		t.Fatal(err)
	}
	r.Body.Close()
	if r.StatusCode != http.StatusOK {
		t.Fatalf("queue add status %d", r.StatusCode)
	}

	// Adding same game again is rejected as duplicate.
	r, err = http.Post(srv.URL+"/api/dash/queue/add?k=dtok", "application/json", strings.NewReader(body))
	if err != nil {
		t.Fatal(err)
	}
	r.Body.Close()
	if r.StatusCode != http.StatusBadRequest {
		t.Fatalf("duplicate queue add status = %d, want 400", r.StatusCode)
	}

	qr, err := http.Get(srv.URL + "/api/dash/queue?k=dtok")
	if err != nil {
		t.Fatal(err)
	}
	var qrep dashQueueReply
	if err := json.NewDecoder(qr.Body).Decode(&qrep); err != nil {
		t.Fatal(err)
	}
	qr.Body.Close()
	if !qrep.KeysSaved || len(qrep.Jobs) == 0 || qrep.Jobs[0].State != "waiting" {
		t.Fatalf("queue reply = %+v", qrep)
	}
	job := qrep.Jobs[0]

	catAfter := cget(fmt.Sprintf("p=x360&q=%s&limit=48", url.QueryEscape(target.Name)))
	foundQueued := false
	for _, it := range catAfter.Items {
		if it.ID == target.ID && it.Queued {
			foundQueued = true
		}
	}
	if !foundQueued {
		t.Fatalf("queued game not marked queued in catalog")
	}

	delBody := fmt.Sprintf(`{"item":%q,"file":%q}`, job.Item, job.File)
	dr, err := http.Post(srv.URL+"/api/dash/queue/remove?k=dtok", "application/json", strings.NewReader(delBody))
	if err != nil {
		t.Fatal(err)
	}
	dr.Body.Close()
	if dr.StatusCode != http.StatusOK {
		t.Fatalf("remove status = %d", dr.StatusCode)
	}
	qr2, _ := http.Get(srv.URL + "/api/dash/queue?k=dtok")
	var qrep2 dashQueueReply
	json.NewDecoder(qr2.Body).Decode(&qrep2)
	qr2.Body.Close()
	if len(qrep2.Jobs) != 0 {
		t.Fatalf("queue not empty after remove: %+v", qrep2.Jobs)
	}
}

func TestDashFTPPathSafety(t *testing.T) {
	if p, err := cleanFTPPath("/Hdd1/Games/../Content/"); err != nil || p != "/Hdd1/Content" {
		t.Fatalf("cleanFTPPath = %q, %v", p, err)
	}
	for _, bad := range []string{"/Hdd1/a\r\nDELE /Hdd1/b", "/Hdd1/\x00x", strings.Repeat("a", 500)} {
		if _, err := cleanFTPPath(bad); err == nil {
			t.Fatalf("cleanFTPPath accepted %q", bad)
		}
	}
	if !isDriveRoot("/") || !isDriveRoot("/Hdd1") || isDriveRoot("/Hdd1/Games") {
		t.Fatal("isDriveRoot classification wrong")
	}
	if consolePathToFTP(`Hdd1:\Games\Halo 3`) != "/Hdd1/Games/Halo 3" ||
		consolePathToFTP(`game:\Store`) != "/Game/Store" ||
		consolePathToFTP(`Usb0:\Content\X`) != "/Usb0/Content/X" {
		t.Fatalf("consolePathToFTP mismatch: %s", consolePathToFTP(`Hdd1:\Games\Halo 3`))
	}

	// Guard must refuse drive roots and CRLF before ever dialling FTP.
	mux := http.NewServeMux()
	registerDashExtra(mux, nil, fixedDashAuth("dtok"), dashFTPConfig{Host: "127.0.0.1", Port: 1}, t.TempDir(), func() string { return "" })
	srv := httptest.NewServer(mux)
	defer srv.Close()
	for _, body := range []string{
		`{"path":"/Hdd1","dir":true}`,
		`{"path":"/","dir":true}`,
		`{"path":"/Hdd1/a\r\nDELE /Hdd1/x","dir":false}`,
	} {
		r, err := http.Post(srv.URL+"/api/dash/ftp/delete?k=dtok", "application/json", strings.NewReader(body))
		if err != nil {
			t.Fatal(err)
		}
		io.Copy(io.Discard, r.Body)
		r.Body.Close()
		if r.StatusCode != http.StatusBadRequest {
			t.Fatalf("delete %s: status %d, want 400", body, r.StatusCode)
		}
	}
}

func TestFTPListLineParser(t *testing.T) {
	// Exact ListLine format from src/FtpServer.cpp.
	lineDir := fmt.Sprintf("drwxr-xr-x 1 xbox xbox %13d %s %2d %5s %s", 0, "Dec", 27, "13:05", "Halo 3")
	lineFile := fmt.Sprintf("-rw-r--r-- 1 xbox xbox %13d %s %2d %5s %s", 734003200, "Jan", 5, " 2025", "default.xex")
	name, dir, size, ok := parseFTPListLine(lineDir)
	if !ok || !dir || name != "Halo 3" || size != 0 {
		t.Fatalf("dir line parsed = %q %v %d %v", name, dir, size, ok)
	}
	name, dir, size, ok = parseFTPListLine(lineFile)
	if !ok || dir || name != "default.xex" || size != 734003200 {
		t.Fatalf("file line parsed = %q %v %d %v", name, dir, size, ok)
	}
	dosName, dosDir, dosSize, ok := parseFTPListLine("01-05-26  03:04PM       <DIR>          Content")
	if !ok || !dosDir || dosName != "Content" || dosSize != 0 {
		t.Fatalf("DOS line parsed = %q %v %d %v", dosName, dosDir, dosSize, ok)
	}
}

func testPNG(t *testing.T, c color.RGBA) []byte {
	t.Helper()
	img := image.NewRGBA(image.Rect(0, 0, 16, 16))
	for y := 0; y < 16; y++ {
		for x := 0; x < 16; x++ {
			img.SetRGBA(x, y, c)
		}
	}
	var b bytes.Buffer
	if err := png.Encode(&b, img); err != nil {
		t.Fatal(err)
	}
	return b.Bytes()
}

func putU32(b *bytes.Buffer, v uint32) { _ = binary.Write(b, binary.BigEndian, v) }

func putStr(b *bytes.Buffer, s string) {
	putU32(b, uint32(len(s)))
	b.WriteString(s)
}

func buildTestLibraryCache(games []libGameRaw) []byte {
	return buildTestLibraryCacheAs(libraryCacheMagic, games)
}

// buildTestLibraryCacheAs writes what src/LibraryCache.cpp's SaveLibraryCache
// did when its format was magic.
func buildTestLibraryCacheAs(magic uint32, games []libGameRaw) []byte {
	var b bytes.Buffer
	putU32(&b, magic)
	putStr(&b, "Hdd1:\\Content;Hdd1:\\Games")
	putU32(&b, 2)
	putU32(&b, 1)
	putU32(&b, 1)
	putU32(&b, uint32(len(games)))
	for _, g := range games {
		putU32(&b, g.titleID)
		putU32(&b, g.contentType)
		flag := byte(0)
		if g.folder {
			flag = 1
		}
		b.WriteByte(flag)
		putStr(&b, g.name)
		putStr(&b, g.pkgPath)
		putU32(&b, uint32(len(g.titleThumb)))
		b.Write(g.titleThumb)
		putU32(&b, uint32(len(g.contThumb)))
		b.Write(g.contThumb)
		putU32(&b, 0x11223344)
		b.WriteByte(1)
		b.WriteByte(1)
		if magic != libraryCacheNoHints {
			b.WriteByte(2)
		}
		if magic == libraryCacheMagic {
			b.Write([]byte{1, 2, 3, 4, 5, 6, 7, 8})
		}
		// otherDiscCount = 1 with a dummy disc entry to exercise skipping.
		putU32(&b, 1)
		b.WriteByte(2)
		b.WriteByte(0)
		putU32(&b, 0xAABBCCDD)
		if magic != libraryCacheNoHints {
			b.WriteByte(1)
		}
		putStr(&b, `Hdd1:\Disc2\default.xex`)
	}
	return b.Bytes()
}

// fakeFTPServer is a minimal in-memory FTP server for loopback bridge tests.
type fakeFTPServer struct {
	ln       net.Listener
	mu       sync.Mutex
	files    map[string][]byte
	dirs     map[string]bool
	siteCmds []string
	siteCode int
	siteMsg  string
	retrFail map[string]int
	retrCut  map[string]int // sends only this many bytes of the file, and says it went fine
	storCut  map[string]int // keeps only this many, and says so too
}

func newFakeFTPServer(t *testing.T) *fakeFTPServer {
	t.Helper()
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	s := &fakeFTPServer{
		ln:    ln,
		files: map[string][]byte{},
		dirs: map[string]bool{
			"/":             true,
			"/Hdd1":         true,
			"/Hdd1/Games":   true,
			"/Game":         true,
			"/Hdd1/Content": true,
		},
	}
	t.Cleanup(func() { ln.Close() })
	go s.acceptLoop()
	return s
}

func (s *fakeFTPServer) port() int { return s.ln.Addr().(*net.TCPAddr).Port }

func (s *fakeFTPServer) acceptLoop() {
	for {
		c, err := s.ln.Accept()
		if err != nil {
			return
		}
		go s.serveConn(c)
	}
}

func cleanFakePath(p string) string {
	p = strings.TrimSpace(p)
	if p == "" {
		return "/"
	}
	if !strings.HasPrefix(p, "/") {
		p = "/" + p
	}
	for len(p) > 1 && strings.HasSuffix(p, "/") {
		p = p[:len(p)-1]
	}
	return p
}

func (s *fakeFTPServer) children(p string) ([]ftpEntry, bool) {
	p = cleanFakePath(p)
	s.mu.Lock()
	defer s.mu.Unlock()
	if !s.dirs[p] {
		return nil, false
	}
	out := []ftpEntry{}
	prefix := p
	if prefix != "/" {
		prefix += "/"
	}
	seen := map[string]bool{}
	for d := range s.dirs {
		if d != p && strings.HasPrefix(d, prefix) {
			rest := strings.TrimPrefix(d, prefix)
			name := strings.Split(rest, "/")[0]
			if name != "" && !seen[name] {
				seen[name] = true
				out = append(out, ftpEntry{Name: name, Path: ftpJoin(p, name), Dir: true})
			}
		}
	}
	for f, data := range s.files {
		if strings.HasPrefix(f, prefix) {
			rest := strings.TrimPrefix(f, prefix)
			if rest != "" && !strings.Contains(rest, "/") && !seen[rest] {
				seen[rest] = true
				out = append(out, ftpEntry{Name: rest, Path: f, Dir: false, Size: int64(len(data))})
			}
		}
	}
	return out, true
}

func (s *fakeFTPServer) serveConn(c net.Conn) {
	defer c.Close()
	br := bufio.NewReader(c)
	writeLine := func(format string, a ...any) {
		fmt.Fprintf(c, format+"\r\n", a...)
	}
	writeLine("220 Fake Xbox FTP ready.")
	var pasvLn net.Listener
	closePasv := func() {
		if pasvLn != nil {
			pasvLn.Close()
			pasvLn = nil
		}
	}
	defer closePasv()
	var rnfr string
	var restAt int64

	for {
		c.SetDeadline(time.Now().Add(10 * time.Second))
		line, err := br.ReadString('\n')
		if err != nil {
			return
		}
		line = strings.TrimRight(line, "\r\n")
		parts := strings.SplitN(line, " ", 2)
		cmd := strings.ToUpper(parts[0])
		arg := ""
		if len(parts) == 2 {
			arg = parts[1]
		}
		switch cmd {
		case "USER":
			writeLine("331 Password please")
		case "PASS":
			if arg != "xboxftp" {
				writeLine("530 Bad password")
			} else {
				writeLine("230 Logged in")
			}
		case "TYPE", "NOOP":
			writeLine("200 OK")
		case "QUIT":
			writeLine("221 Bye")
			return
		case "SIZE":
			s.mu.Lock()
			b, ok := s.files[cleanFakePath(arg)]
			s.mu.Unlock()
			if !ok {
				writeLine("550 No such file")
			} else {
				writeLine("213 %d", len(b))
			}
		case "EPSV":
			closePasv()
			l, err := net.Listen("tcp", "127.0.0.1:0")
			if err != nil {
				writeLine("425 Cannot listen")
				continue
			}
			pasvLn = l
			writeLine("229 Entering Extended Passive Mode (|||%d|)", l.Addr().(*net.TCPAddr).Port)
		case "PASV":
			closePasv()
			l, err := net.Listen("tcp", "127.0.0.1:0")
			if err != nil {
				writeLine("425 Cannot listen")
				continue
			}
			pasvLn = l
			p := l.Addr().(*net.TCPAddr).Port
			writeLine("227 Entering Passive Mode (127,0,0,1,%d,%d)", p/256, p%256)
		case "LIST":
			entries, ok := s.children(arg)
			if !ok {
				closePasv()
				writeLine("550 No such folder.")
				continue
			}
			if pasvLn == nil {
				writeLine("425 Use PASV first.")
				continue
			}
			writeLine("150 Opening data connection")
			pasvLn.(*net.TCPListener).SetDeadline(time.Now().Add(3 * time.Second))
			dc, err := pasvLn.Accept()
			closePasv()
			if err != nil {
				writeLine("425 Data accept failed")
				continue
			}
			for _, e := range entries {
				perm := "-rw-r--r--"
				if e.Dir {
					perm = "drwxr-xr-x"
				}
				fmt.Fprintf(dc, "%s 1 xbox xbox %13d Dec 27 13:05 %s\r\n", perm, e.Size, e.Name)
			}
			dc.Close()
			writeLine("226 Listing sent.")
		case "REST":
			off, perr := strconv.ParseInt(strings.TrimSpace(arg), 10, 64)
			if perr != nil || off < 0 {
				off = 0
			}
			restAt = off
			writeLine("350 Starting at %d.", restAt)
		case "SITE":
			s.mu.Lock()
			s.siteCmds = append(s.siteCmds, "SITE "+arg)
			siteCode, siteMsg := s.siteCode, s.siteMsg
			s.mu.Unlock()
			sub := strings.Fields(arg)
			if len(sub) == 0 {
				writeLine("504 SITE knows REBOOT and EXEC.")
				continue
			}
			switch strings.ToUpper(sub[0]) {
			case "HELP":
				writeLine("214-SITE commands:")
				writeLine(" REBOOT")
				writeLine(" EXEC <file>")
				writeLine("214 End")
			case "EXEC":
				execPath := strings.TrimSpace(arg[len(sub[0]):])
				lowP := strings.ToLower(cleanFakePath(execPath))
				allowed := strings.HasPrefix(lowP, "/hdd1/") || strings.HasPrefix(lowP, "/usb0/") ||
					strings.HasPrefix(lowP, "/usb1/") || strings.HasPrefix(lowP, "/usb2/")
				switch {
				case siteCode != 0:
					if siteMsg != "" {
						writeLine("%d %s", siteCode, siteMsg)
					} else {
						writeLine("%d SITE refused.", siteCode)
					}
				case !allowed:
					writeLine("550 Only from Hdd1 or a USB drive.")
				case !strings.HasSuffix(lowP, ".xex"):
					writeLine("550 Only an .xex can be started.")
				default:
					writeLine("200 Starting it.")
				}
			default:
				writeLine("504 SITE knows REBOOT and EXEC.")
			}
		case "RETR":
			off := restAt
			restAt = 0
			s.mu.Lock()
			b, ok := s.files[cleanFakePath(arg)]
			failCode := 0
			if s.retrFail != nil {
				failCode = s.retrFail[cleanFakePath(arg)]
			}
			s.mu.Unlock()
			if failCode != 0 {
				closePasv()
				writeLine("%d Can't read that file.", failCode)
				continue
			}
			if !ok || pasvLn == nil {
				writeLine("550 Couldn't open that file.")
				continue
			}
			if off > 0 {
				if off > int64(len(b)) {
					off = int64(len(b))
				}
				b = b[off:]
			}
			writeLine("150 Opening data connection")
			pasvLn.(*net.TCPListener).SetDeadline(time.Now().Add(3 * time.Second))
			dc, err := pasvLn.Accept()
			closePasv()
			if err != nil {
				writeLine("426 No data")
				continue
			}
			s.mu.Lock()
			if cut, ok := s.retrCut[cleanFakePath(arg)]; ok && cut < len(b) {
				b = b[:cut]
			}
			s.mu.Unlock()
			dc.Write(b)
			dc.Close()
			writeLine("226 Sent.")
		case "STOR":
			off := restAt
			restAt = 0
			if pasvLn == nil {
				writeLine("425 Use PASV first.")
				continue
			}
			writeLine("150 Opening data connection")
			pasvLn.(*net.TCPListener).SetDeadline(time.Now().Add(3 * time.Second))
			dc, err := pasvLn.Accept()
			closePasv()
			if err != nil {
				writeLine("426 No data")
				continue
			}
			data, _ := io.ReadAll(dc)
			dc.Close()
			p := cleanFakePath(arg)
			s.mu.Lock()
			if cut, ok := s.storCut[p]; ok && cut < len(data) {
				data = data[:cut]
			}
			if off > 0 {
				prev := s.files[p]
				baseLen := int(off)
				if baseLen > len(prev) {
					padded := make([]byte, baseLen)
					copy(padded, prev)
					prev = padded
				} else {
					prev = prev[:baseLen]
				}
				merged := make([]byte, 0, len(prev)+len(data))
				merged = append(merged, prev...)
				merged = append(merged, data...)
				s.files[p] = merged
			} else {
				s.files[p] = data
			}
			s.mu.Unlock()
			writeLine("226 Stored.")
		case "MKD":
			p := cleanFakePath(arg)
			parent := cleanFakePath(path.Dir(p))
			s.mu.Lock()
			_, parentOK := s.dirs[parent]
			_, existsDir := s.dirs[p]
			_, existsFile := s.files[p]
			if parentOK && !existsDir && !existsFile && parent != p {
				s.dirs[p] = true
				s.mu.Unlock()
				writeLine("257 Created")
			} else {
				s.mu.Unlock()
				writeLine("550 Couldn't make that folder.")
			}
		case "RMD":
			p := cleanFakePath(arg)
			prefix := p + "/"
			s.mu.Lock()
			_, ok := s.dirs[p]
			empty := true
			for d := range s.dirs {
				if d != p && strings.HasPrefix(d, prefix) {
					empty = false
				}
			}
			for f := range s.files {
				if strings.HasPrefix(f, prefix) {
					empty = false
				}
			}
			if ok && empty {
				delete(s.dirs, p)
				s.mu.Unlock()
				writeLine("250 Removed")
			} else {
				s.mu.Unlock()
				writeLine("550 Couldn't remove that folder - is it empty?")
			}
		case "DELE":
			p := cleanFakePath(arg)
			s.mu.Lock()
			_, ok := s.files[p]
			if ok {
				delete(s.files, p)
			}
			s.mu.Unlock()
			if !ok {
				writeLine("550 Missing")
			} else {
				writeLine("250 Deleted")
			}
		case "RNFR":
			p := cleanFakePath(arg)
			s.mu.Lock()
			_, fileOK := s.files[p]
			_, dirOK := s.dirs[p]
			s.mu.Unlock()
			if !fileOK && !dirOK {
				rnfr = ""
				writeLine("550 No such file or folder.")
				continue
			}
			rnfr = p
			writeLine("350 Ready for RNTO")
		case "RNTO":
			if rnfr == "" {
				writeLine("503 RNFR first.")
				continue
			}
			to := cleanFakePath(arg)
			from := rnfr
			rnfr = ""
			fromDrive := strings.SplitN(strings.TrimPrefix(from, "/"), "/", 2)[0]
			toDrive := strings.SplitN(strings.TrimPrefix(to, "/"), "/", 2)[0]
			s.mu.Lock()
			_, destFile := s.files[to]
			_, destDir := s.dirs[to]
			_, srcFile := s.files[from]
			_, srcDir := s.dirs[from]
			switch {
			case fromDrive != toDrive || destFile || destDir || (!srcFile && !srcDir):
				s.mu.Unlock()
				writeLine("553 Couldn't rename that.")
			case srcFile:
				s.files[to] = s.files[from]
				delete(s.files, from)
				s.mu.Unlock()
				writeLine("250 Renamed")
			default:
				oldPrefix := from + "/"
				newPrefix := to + "/"
				movedFiles := map[string][]byte{}
				for f, b := range s.files {
					if strings.HasPrefix(f, oldPrefix) {
						movedFiles[newPrefix+strings.TrimPrefix(f, oldPrefix)] = b
						delete(s.files, f)
					}
				}
				for f, b := range movedFiles {
					s.files[f] = b
				}
				movedDirs := map[string]bool{to: true}
				for d := range s.dirs {
					if strings.HasPrefix(d, oldPrefix) {
						movedDirs[newPrefix+strings.TrimPrefix(d, oldPrefix)] = true
					}
				}
				for d := range s.dirs {
					if d == from || strings.HasPrefix(d, oldPrefix) {
						delete(s.dirs, d)
					}
				}
				for d := range movedDirs {
					s.dirs[d] = true
				}
				s.mu.Unlock()
				writeLine("250 Renamed")
			}
		default:
			writeLine("502 Not implemented")
		}
	}
}

func TestDashFTPEndpointsAndGamesEndToEnd(t *testing.T) {
	fake := newFakeFTPServer(t)
	fake.files["/Hdd1/Games/readme.txt"] = []byte("hello xbox")

	pngBytes := testPNG(t, color.RGBA{R: 200, G: 40, B: 40, A: 255})
	cache := buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Zeta Quest", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg.live`},
		{titleID: 0x454107D4, contentType: 0x00080000, name: "Alpha Game", pkgPath: `Usb0:\Games\AlphaGame`, folder: true, titleThumb: pngBytes},
	})
	fake.files["/Game/Library.cache"] = cache

	q := newPcQueue(newStore(t.TempDir(), 2, 1<<30), t.TempDir())
	ftpCfg := dashFTPConfig{Host: "127.0.0.1", Port: fake.port(), User: "xboxftp", Pass: "xboxftp"}
	mux := http.NewServeMux()
	registerDashExtra(mux, q, fixedDashAuth("dtok"), ftpCfg, t.TempDir(), func() string { return "" })
	srv := httptest.NewServer(mux)
	defer srv.Close()

	// List via HTTP->FTP.
	lr, err := http.Get(srv.URL + "/api/dash/ftp/list?k=dtok&path=" + url.QueryEscape("/Hdd1/Games"))
	if err != nil {
		t.Fatal(err)
	}
	var lrep struct {
		OK      bool       `json:"ok"`
		Path    string     `json:"path"`
		Entries []ftpEntry `json:"entries"`
	}
	if err := json.NewDecoder(lr.Body).Decode(&lrep); err != nil {
		t.Fatal(err)
	}
	lr.Body.Close()
	if !lrep.OK || lrep.Path != "/Hdd1/Games" || len(lrep.Entries) != 1 || lrep.Entries[0].Name != "readme.txt" || lrep.Entries[0].Size != 10 {
		t.Fatalf("list reply = %+v", lrep)
	}

	// Download via HTTP->FTP.
	dr, err := http.Get(srv.URL + "/api/dash/ftp/download?k=dtok&path=" + url.QueryEscape("/Hdd1/Games/readme.txt"))
	if err != nil {
		t.Fatal(err)
	}
	db, _ := io.ReadAll(dr.Body)
	dr.Body.Close()
	if dr.StatusCode != http.StatusOK || string(db) != "hello xbox" {
		t.Fatalf("download status %d body %q", dr.StatusCode, db)
	}

	// Upload with space in target name (URL-encoded path in query).
	upTarget := "/Hdd1/Games/up test.bin"
	ur, err := http.Post(srv.URL+"/api/dash/ftp/upload?k=dtok&path="+url.QueryEscape(upTarget), "application/octet-stream", strings.NewReader("payload123"))
	if err != nil {
		t.Fatal(err)
	}
	io.Copy(io.Discard, ur.Body)
	ur.Body.Close()
	if ur.StatusCode != http.StatusOK {
		t.Fatalf("upload status %d", ur.StatusCode)
	}

	// Rename then delete, mkdir.
	rr, err := http.Post(srv.URL+"/api/dash/ftp/rename?k=dtok", "application/json",
		strings.NewReader(`{"from":"/Hdd1/Games/up test.bin","to":"/Hdd1/Games/renamed.bin"}`))
	if err != nil {
		t.Fatal(err)
	}
	rr.Body.Close()
	if rr.StatusCode != http.StatusOK {
		t.Fatalf("rename status %d", rr.StatusCode)
	}

	mr, err := http.Post(srv.URL+"/api/dash/ftp/mkdir?k=dtok", "application/json",
		strings.NewReader(`{"path":"/Hdd1/Games/Nowy Katalog"}`))
	if err != nil {
		t.Fatal(err)
	}
	mr.Body.Close()
	if mr.StatusCode != http.StatusOK {
		t.Fatalf("mkdir status %d", mr.StatusCode)
	}

	xr, err := http.Post(srv.URL+"/api/dash/ftp/delete?k=dtok", "application/json",
		strings.NewReader(`{"path":"/Hdd1/Games/renamed.bin","dir":false}`))
	if err != nil {
		t.Fatal(err)
	}
	xr.Body.Close()
	if xr.StatusCode != http.StatusOK {
		t.Fatalf("delete status %d", xr.StatusCode)
	}
	fake.mu.Lock()
	_, stillThere := fake.files["/Hdd1/Games/renamed.bin"]
	_, dirThere := fake.dirs["/Hdd1/Games/Nowy Katalog"]
	fake.mu.Unlock()
	if stillThere || !dirThere {
		t.Fatalf("fake FS state mismatch after rename/delete/mkdir")
	}

	// Installed games from Library.cache with names sorted and icons served.
	gr, err := http.Get(srv.URL + "/api/dash/games?k=dtok&refresh=1")
	if err != nil {
		t.Fatal(err)
	}
	var grep struct {
		OK     bool       `json:"ok"`
		Source string     `json:"source"`
		Games  []dashGame `json:"games"`
	}
	if err := json.NewDecoder(gr.Body).Decode(&grep); err != nil {
		t.Fatal(err)
	}
	gr.Body.Close()
	if gr.StatusCode != http.StatusOK || !grep.OK || grep.Source != "library" || len(grep.Games) != 2 {
		t.Fatalf("games reply = status %d source %s games %+v", gr.StatusCode, grep.Source, grep.Games)
	}
	if grep.Games[0].Name != "Alpha Game" || grep.Games[0].Idx != 0 || !grep.Games[0].HasIcon || grep.Games[0].Path != "/Usb0/Games/AlphaGame" {
		t.Fatalf("games[0] = %+v", grep.Games[0])
	}
	ir, err := http.Get(srv.URL + "/api/dash/game_icon?k=dtok&idx=0")
	if err != nil {
		t.Fatal(err)
	}
	ib, _ := io.ReadAll(ir.Body)
	ir.Body.Close()
	if ir.StatusCode != http.StatusOK || len(ib) != 128*128*4 {
		t.Fatalf("game icon status %d len %d", ir.StatusCode, len(ib))
	}

	// Unconnected console path returns a clean conflict JSON rather than hanging.
	mux2 := http.NewServeMux()
	registerDashExtra(mux2, nil, fixedDashAuth("dtok"), dashFTPConfig{}, t.TempDir(), func() string { return "" })
	srv2 := httptest.NewServer(mux2)
	defer srv2.Close()
	cr, err := http.Get(srv2.URL + "/api/dash/ftp/list?k=dtok&path=/")
	if err != nil {
		t.Fatal(err)
	}
	io.Copy(io.Discard, cr.Body)
	cr.Body.Close()
	if cr.StatusCode != http.StatusConflict {
		t.Fatalf("console offline status = %d, want 409", cr.StatusCode)
	}
}

func TestDashFTPTransferEndpoints(t *testing.T) {
	fake := newFakeFTPServer(t)
	fake.files["/Hdd1/Games/a.txt"] = []byte("alpha")
	fake.files["/Hdd1/Games/sub/b.txt"] = []byte("beta")
	fake.dirs["/Hdd1/Games/sub"] = true

	cfg := dashFTPConfig{Host: "127.0.0.1", Port: fake.port(), User: "xboxftp", Pass: "xboxftp"}
	mux := http.NewServeMux()
	registerDashExtra(mux, nil, fixedDashAuth("dtok"), cfg, t.TempDir(), func() string { return "" })
	srv := httptest.NewServer(mux)
	defer srv.Close()

	post := func(route, body string) int {
		t.Helper()
		r, err := http.Post(srv.URL+"/api/dash/ftp/"+route+"?k=dtok", "application/json", strings.NewReader(body))
		if err != nil {
			t.Fatal(err)
		}
		b, _ := io.ReadAll(r.Body)
		r.Body.Close()
		if r.StatusCode != http.StatusOK {
			t.Logf("%s %s -> %d %s", route, body, r.StatusCode, b)
		}
		return r.StatusCode
	}
	checkFS := func(path, want string) {
		t.Helper()
		fake.mu.Lock()
		b, ok := fake.files[path]
		fake.mu.Unlock()
		if !ok || string(b) != want {
			t.Fatalf("file %s = %q,%v want %q", path, b, ok, want)
		}
	}
	exists := func(path string) bool {
		fake.mu.Lock()
		defer fake.mu.Unlock()
		_, f := fake.files[path]
		_, d := fake.dirs[path]
		return f || d
	}

	// Copy a whole folder to a new folder.
	if st := post("copy", `{"from":"/Hdd1/Games","to":"/Hdd1/Backup"}`); st != http.StatusOK {
		t.Fatalf("copy status = %d", st)
	}
	checkFS("/Hdd1/Games/sub/b.txt", "beta")
	checkFS("/Hdd1/Backup/a.txt", "alpha")
	checkFS("/Hdd1/Backup/sub/b.txt", "beta")
	if st := post("copy", `{"from":"/Hdd1/Games/a.txt","to":"/Hdd1/Backup"}`); st != http.StatusConflict {
		t.Fatalf("copy file onto folder status = %d, want 409", st)
	}
	if st := post("copy", `{"from":"/Hdd1/Games","to":"/Hdd1/Backup"}`); st != http.StatusConflict {
		t.Fatalf("copy folder onto existing folder status = %d, want 409", st)
	}

	// Merge into an existing folder: keeps extra files and overwrites same-named ones.
	fake.mu.Lock()
	fake.files["/Hdd1/Backup/extra.txt"] = []byte("keep")
	fake.files["/Hdd1/Backup/a.txt"] = []byte("old")
	fake.mu.Unlock()
	fake.files["/Hdd1/Games/a.txt"] = []byte("new")
	if st := post("merge", `{"from":"/Hdd1/Games","to":"/Hdd1/Backup"}`); st != http.StatusOK {
		t.Fatalf("merge status = %d", st)
	}
	checkFS("/Hdd1/Backup/a.txt", "new")
	checkFS("/Hdd1/Backup/extra.txt", "keep")
	if st := post("merge", `{"from":"/Hdd1/Games/a.txt","to":"/Hdd1/Backup"}`); st != http.StatusBadRequest {
		t.Fatalf("merge file source status = %d, want 400", st)
	}

	// Same-drive move is a rename; cross-drive move falls back to copy + delete.
	if st := post("move", `{"from":"/Hdd1/Backup","to":"/Hdd1/Moved"}`); st != http.StatusOK {
		t.Fatalf("same-drive move status = %d", st)
	}
	if exists("/Hdd1/Backup") {
		t.Fatalf("same-drive move left source behind")
	}
	checkFS("/Hdd1/Moved/sub/b.txt", "beta")
	if st := post("move", `{"from":"/Hdd1/Moved","to":"/Game/Moved"}`); st != http.StatusOK {
		t.Fatalf("cross-drive move status = %d", st)
	}
	if exists("/Hdd1/Moved") {
		t.Fatalf("cross-drive move left source behind")
	}
	checkFS("/Game/Moved/a.txt", "new")
	if st := post("move", `{"from":"/Hdd1/Games","to":"/Hdd1/Games/sub/x"}`); st != http.StatusBadRequest {
		t.Fatalf("move inside self status = %d, want 400", st)
	}
	if st := post("move", `{"from":"/Game/Moved","to":"/Game/Moved"}`); st != http.StatusBadRequest {
		t.Fatalf("move onto self status = %d, want 400", st)
	}
	fake.files["/Game/other.txt"] = []byte("x")
	if st := post("move", `{"from":"/Game/other.txt","to":"/Game/Moved"}`); st != http.StatusConflict {
		t.Fatalf("move onto existing status = %d, want 409", st)
	}
	if st := post("move", `{"from":"/Game/nope","to":"/Game/nope2"}`); st != http.StatusNotFound {
		t.Fatalf("move missing source status = %d, want 404", st)
	}

	// Delete folder recursively and protect drive roots.
	if st := post("delete", `{"path":"/Game/Moved","dir":true}`); st != http.StatusOK {
		t.Fatalf("recursive delete status = %d", st)
	}
	if exists("/Game/Moved") {
		t.Fatalf("recursive delete left folder behind")
	}
	if st := post("delete", `{"path":"/Hdd1","dir":true}`); st != http.StatusBadRequest {
		t.Fatalf("delete drive root status = %d, want 400", st)
	}
	if st := post("copy", `{"from":"/Hdd1/Games","to":"/Hdd1\\Games"}`); st != http.StatusBadRequest {
		t.Fatalf("backslash path status = %d, want 400", st)
	}
}
