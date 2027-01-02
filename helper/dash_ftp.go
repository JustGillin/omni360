package main

import (
	"bufio"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path"
	"sort"
	"strconv"
	"strings"
	"time"
)

// FTP bridge from the phone to the console's built-in FTP server (FtpServer.cpp
// on the console, port 21, passive only, xboxftp/xboxftp by default). The phone
// never opens raw FTP itself; it talks HTTP with the dash token to the helper,
// and the helper speaks FTP on the LAN.

type dashFTPConfig struct {
	Host string // optional override (testing or a fixed console IP); empty = last console check-in address
	Port int    // default 21
	User string // default xboxftp
	Pass string // default xboxftp
}

const (
	dashFTPMaxFileBytes = 64 << 20 // downloads to phone: 64 MB cap, buffered for Content-Length
	dashFTPMaxUpBytes   = 128 << 20
)

var (
	errFTPExists = errors.New("destination already exists")
	errFTPInside = errors.New("destination is inside source folder")
)

type ftpEntry struct {
	Name string `json:"name"`
	Path string `json:"path"`
	Dir  bool   `json:"dir"`
	Size int64  `json:"size"`
}

type ftpClient struct {
	ctrl net.Conn
	br   *bufio.Reader
}

func dialFTP(host string, port int, user, pass string, timeout time.Duration) (*ftpClient, error) {
	if port <= 0 || port > 65535 {
		port = 21
	}
	addr := net.JoinHostPort(host, strconv.Itoa(port))
	conn, err := net.DialTimeout("tcp", addr, timeout)
	if err != nil {
		return nil, fmt.Errorf("connect: %w", err)
	}
	f := &ftpClient{ctrl: conn, br: bufio.NewReaderSize(conn, 8192)}
	freshDeadline(f.ctrl, timeout)
	code, msg, err := f.readReply()
	if err != nil || code != 220 {
		conn.Close()
		return nil, fmt.Errorf("greeting: %s", msg)
	}
	code, msg, err = f.cmd("USER %s", user)
	if err != nil {
		conn.Close()
		return nil, err
	}
	if code == 331 {
		code, msg, err = f.cmd("PASS %s", pass)
		if err != nil || code != 230 {
			conn.Close()
			return nil, fmt.Errorf("auth failed: %s", msg)
		}
	} else if code != 230 {
		conn.Close()
		return nil, fmt.Errorf("user rejected: %s", msg)
	}
	if code, msg, err = f.cmd("TYPE I"); err != nil || code != 200 {
		conn.Close()
		return nil, fmt.Errorf("TYPE I failed: %s", msg)
	}
	return f, nil
}

func freshDeadline(c net.Conn, timeout time.Duration) {
	if timeout <= 0 {
		timeout = 15 * time.Second
	}
	_ = c.SetDeadline(time.Now().Add(timeout))
}

func (f *ftpClient) close() {
	_ = f.ctrl.SetDeadline(time.Now().Add(500 * time.Millisecond))
	_, _ = fmt.Fprintf(f.ctrl, "QUIT\r\n")
	_ = f.ctrl.Close()
}

func (f *ftpClient) readLine() (string, error) {
	line, err := f.br.ReadString('\n')
	if err != nil {
		return "", err
	}
	return strings.TrimRight(line, "\r\n"), nil
}

// FTP multiline reply: "123-..." up to a line starting with "123 ".
func (f *ftpClient) readReply() (int, string, error) {
	first, err := f.readLine()
	if err != nil {
		return 0, "", err
	}
	if len(first) < 3 {
		return 0, first, nil
	}
	code, err := strconv.Atoi(first[:3])
	if err != nil {
		return 0, first, nil
	}
	last := first
	if len(first) >= 4 && first[3] == '-' {
		for i := 0; i < 64; i++ {
			l, rerr := f.readLine()
			if rerr != nil {
				return code, last, rerr
			}
			if strings.HasPrefix(l, first[:3]+" ") {
				last = l
				break
			}
		}
	}
	return code, last, nil
}

func (f *ftpClient) cmd(format string, args ...any) (int, string, error) {
	line := fmt.Sprintf(format, args...)
	if strings.ContainsAny(line, "\r\n") || strings.IndexByte(line, 0) >= 0 {
		return 0, "", errors.New("illegal characters in command")
	}
	for _, r := range line {
		if r < 0x20 && r != '\t' {
			return 0, "", errors.New("control character in command")
		}
	}
	_ = f.ctrl.SetDeadline(time.Now().Add(20 * time.Second))
	if _, err := io.WriteString(f.ctrl, line+"\r\n"); err != nil {
		return 0, "", err
	}
	return f.readReply()
}

// PASV returns a connected passive data socket. EPSV is preferred because it
// carries only a port number; with PASV we dial the control connection's host
// rather than the address inside the reply (which can be wrong behind NAT).
func (f *ftpClient) pasv() (net.Conn, error) {
	code, msg, err := f.cmd("EPSV")
	if err == nil && code == 229 {
		if i := strings.LastIndexByte(msg, '('); i >= 0 {
			inside := msg[i+1:]
			if j := strings.IndexByte(inside, ')'); j >= 0 {
				inside = inside[:j]
			}
			parts := strings.Split(inside, "|")
			for _, p := range parts {
				if p == "" {
					continue
				}
				if n, cerr := strconv.Atoi(p); cerr == nil && n > 0 && n <= 65535 {
					return dialData(f.ctrl, n)
				}
			}
		}
	}
	code, msg, err = f.cmd("PASV")
	if err != nil || code != 227 {
		return nil, fmt.Errorf("PASV failed: %s", msg)
	}
	a := strings.LastIndexByte(msg, '(')
	b := strings.LastIndexByte(msg, ')')
	if a < 0 || b <= a {
		return nil, errors.New("bad PASV reply")
	}
	parts := strings.Split(msg[a+1:b], ",")
	if len(parts) != 6 {
		return nil, errors.New("bad PASV fields")
	}
	p1, e1 := strconv.Atoi(strings.TrimSpace(parts[4]))
	p2, e2 := strconv.Atoi(strings.TrimSpace(parts[5]))
	if e1 != nil || e2 != nil || p1 < 0 || p1 > 255 || p2 < 0 || p2 > 255 {
		return nil, errors.New("bad PASV port")
	}
	return dialData(f.ctrl, p1*256+p2)
}

func dialData(ctrl net.Conn, port int) (net.Conn, error) {
	host, _, err := net.SplitHostPort(ctrl.RemoteAddr().String())
	if err != nil {
		return nil, err
	}
	d := net.Dialer{Timeout: 6 * time.Second}
	c, err := d.Dial("tcp", net.JoinHostPort(host, strconv.Itoa(port)))
	if err != nil {
		return nil, err
	}
	freshDeadline(c, 45*time.Second)
	if tc, ok := c.(*net.TCPConn); ok {
		_ = tc.SetReadBuffer(256 * 1024)
		_ = tc.SetWriteBuffer(256 * 1024)
	}
	return c, nil
}

func expect2xx(code int) bool { return code >= 200 && code < 300 }

// cleanFTPPath normalises to an absolute, slash-separated path with no escape.
func cleanFTPPath(p string) (string, error) {
	p = strings.TrimSpace(p)
	if p == "" {
		return "/", nil
	}
	if !strings.HasPrefix(p, "/") {
		p = "/" + p
	}
	if len(p) > 460 {
		return "", errors.New("path too long")
	}
	if strings.ContainsAny(p, "\\") {
		return "", errors.New("backslash in path")
	}
	for _, r := range p {
		if r < 0x20 || r == 0x7f {
			return "", errors.New("control character in path")
		}
	}
	c := path.Clean(p)
	if c == "." || c == "" {
		c = "/"
	}
	return c, nil
}

func ftpJoin(dir, name string) string {
	if dir == "/" {
		return "/" + name
	}
	return strings.TrimRight(dir, "/") + "/" + name
}

// Top-level drives and "/" cannot be deleted or renamed (FtpServer.cpp also
// refuses them; checking here saves a round trip and documents the rule).
func isDriveRoot(p string) bool {
	if p == "/" || p == "" {
		return true
	}
	rest := strings.TrimPrefix(p, "/")
	return rest != "" && !strings.Contains(rest, "/")
}

func (f *ftpClient) list(p string) ([]ftpEntry, error) {
	p, err := cleanFTPPath(p)
	if err != nil {
		return nil, err
	}
	dc, err := f.pasv()
	if err != nil {
		return nil, err
	}
	defer dc.Close()

	arg := ""
	if p != "/" {
		arg = " " + p
	}
	code, msg, err := f.cmd("LIST" + arg)
	if err != nil {
		return nil, err
	}
	if code/100 != 1 {
		return nil, fmt.Errorf("LIST: %s", msg)
	}
	freshDeadline(dc, 20*time.Second)
	raw, err := io.ReadAll(io.LimitReader(dc, 8<<20+1))
	_ = dc.Close()
	if err != nil && !errors.Is(err, io.EOF) {
		// Read until server closes; limit or timeout errors mean incomplete data.
		return nil, fmt.Errorf("LIST read: %w", err)
	}
	rc, rmsg, err := f.readReply()
	if err != nil || (rc != 226 && rc != 250 && rc != 200) {
		return nil, fmt.Errorf("LIST end: %s", rmsg)
	}

	entries := parseFTPList(string(raw), p)
	return entries, nil
}

func parseFTPList(text, dir string) []ftpEntry {
	out := []ftpEntry{}
	lines := strings.Split(text, "\n")
	for _, line := range lines {
		line = strings.TrimRight(line, "\r")
		if strings.TrimSpace(line) == "" {
			continue
		}
		name, isDir, size, ok := parseFTPListLine(line)
		if !ok || name == "." || name == ".." || strings.ContainsAny(name, "/\\") {
			continue
		}
		out = append(out, ftpEntry{
			Name: name,
			Path: ftpJoin(dir, name),
			Dir:  isDir,
			Size: size,
		})
	}
	sort.Slice(out, func(i, j int) bool {
		if out[i].Dir != out[j].Dir {
			return out[i].Dir
		}
		li, lj := strings.ToLower(out[i].Name), strings.ToLower(out[j].Name)
		if li == lj {
			return out[i].Name < out[j].Name
		}
		return li < lj
	})
	return out
}

// skipToken advances past whitespace then one non-space token, returning the
// byte offset right after the token (or len(s)).
func skipToken(s string, pos int) int {
	for pos < len(s) && s[pos] == ' ' {
		pos++
	}
	for pos < len(s) && s[pos] != ' ' {
		pos++
	}
	return pos
}

func parseFTPListLine(s string) (name string, isDir bool, size int64, ok bool) {
	if len(s) < 8 {
		return "", false, 0, false
	}
	// Unix ls style used by Omni360's FtpServer.cpp:
	// drwxr-xr-x 1 xbox xbox <size> Mon dd hh:mm|yyyy <name>
	if s[0] == 'd' || s[0] == '-' || s[0] == 'l' {
		pos := 0
		fields := make([]string, 0, 8)
		starts, ends := make([]int, 0, 8), make([]int, 0, 8)
		for i := 0; i < 8; i++ {
			for pos < len(s) && s[pos] == ' ' {
				pos++
			}
			if pos >= len(s) {
				return "", false, 0, false
			}
			starts = append(starts, pos)
			pos = skipToken(s, pos)
			ends = append(ends, pos)
			fields = append(fields, s[starts[i]:ends[i]])
		}
		name := strings.TrimLeft(s[pos:], " ")
		if name == "" {
			return "", false, 0, false
		}
		sz, _ := strconv.ParseInt(fields[4], 10, 64)
		if sz < 0 {
			sz = 0
		}
		dir := fields[0][0] == 'd'
		return name, dir, sz, true
	}
	// DOS/Aurora fallback: "01-05-26  03:04PM  <DIR>          name"
	fields := strings.Fields(s)
	if len(fields) >= 4 && strings.Contains(fields[0], "-") && strings.Contains(fields[1], ":") {
		isDir = strings.EqualFold(fields[2], "<DIR>")
		idx := strings.Index(s, fields[2])
		if idx < 0 {
			return "", false, 0, false
		}
		rest := s[idx+len(fields[2]):]
		name = strings.TrimLeft(rest, " ")
		if name == "" {
			return "", false, 0, false
		}
		var sz int64
		if !isDir {
			sz, _ = strconv.ParseInt(fields[2], 10, 64)
			if sz < 0 {
				sz = 0
			}
		}
		return name, isDir, sz, true
	}
	return "", false, 0, false
}

func (f *ftpClient) sizeOf(p string) int64 {
	code, msg, err := f.cmd("SIZE %s", p)
	if err != nil || code != 213 {
		return -1
	}
	parts := strings.Fields(msg)
	if len(parts) < 2 {
		return -1
	}
	n, err := strconv.ParseInt(parts[1], 10, 64)
	if err != nil || n < 0 {
		return -1
	}
	return n
}

func (f *ftpClient) download(p string, maxBytes int64) ([]byte, error) {
	p, err := cleanFTPPath(p)
	if err != nil || p == "/" {
		return nil, errors.New("bad file path")
	}
	if isDriveRoot(p) {
		return nil, errors.New("not a file")
	}
	if sz := f.sizeOf(p); sz > maxBytes {
		return nil, errors.New("file too large")
	}
	dc, err := f.pasv()
	if err != nil {
		return nil, err
	}
	code, msg, err := f.cmd("RETR %s", p)
	if err != nil || code/100 != 1 {
		_ = dc.Close()
		return nil, fmt.Errorf("RETR: %s", msg)
	}
	freshDeadline(dc, 45*time.Second)
	data, err := io.ReadAll(io.LimitReader(dc, maxBytes+1))
	_ = dc.Close()
	if err != nil {
		return nil, err
	}
	if int64(len(data)) > maxBytes {
		return nil, errors.New("file too large")
	}
	rc, rmsg, err := f.readReply()
	if err != nil || !expect2xx(rc) {
		return nil, fmt.Errorf("RETR end: %s", rmsg)
	}
	return data, nil
}

func (f *ftpClient) upload(p string, data []byte) error {
	p, err := cleanFTPPath(p)
	if err != nil || isDriveRoot(p) {
		return errors.New("bad target file path")
	}
	dc, err := f.pasv()
	if err != nil {
		return err
	}
	code, msg, err := f.cmd("STOR %s", p)
	if err != nil || code/100 != 1 {
		_ = dc.Close()
		return fmt.Errorf("STOR: %s", msg)
	}
	freshDeadline(dc, 90*time.Second)
	werr := error(nil)
	for off := 0; off < len(data); {
		n, err := dc.Write(data[off:])
		off += n
		if err != nil {
			werr = err
			break
		}
	}
	_ = dc.Close()
	if werr != nil {
		return werr
	}
	rc, rmsg, err := f.readReply()
	if err != nil || !expect2xx(rc) {
		return fmt.Errorf("STOR end: %s", rmsg)
	}
	return nil
}

func (f *ftpClient) simpleCmd(cmdStr, arg string) error {
	c, m, err := f.cmd("%s %s", cmdStr, arg)
	if err != nil {
		return err
	}
	if !expect2xx(c) && c != 350 {
		return fmt.Errorf("%s: %s", cmdStr, m)
	}
	return nil
}

// statEntry looks up one child name case-insensitively in its parent listing.
func (f *ftpClient) statEntry(p string) (ftpEntry, bool, error) {
	p, err := cleanFTPPath(p)
	if err != nil || p == "/" {
		return ftpEntry{}, false, errors.New("bad path")
	}
	entries, err := f.list(path.Dir(p))
	if err != nil {
		return ftpEntry{}, false, err
	}
	name := path.Base(p)
	for _, e := range entries {
		if strings.EqualFold(e.Name, name) {
			return e, true, nil
		}
	}
	return ftpEntry{}, false, nil
}

func pathsInside(child, parent string) bool {
	c := strings.ToLower(cleanSlashPath(child))
	p := strings.ToLower(cleanSlashPath(parent))
	return c != p && strings.HasPrefix(c, p+"/")
}

func cleanSlashPath(p string) string {
	if p == "/" {
		return p
	}
	return strings.TrimRight(p, "/")
}

// idleTimeoutReader/Writer keep a long transfer alive while enforcing an
// idle limit per read or write instead of one deadline for the whole file.
type idleTimeoutReader struct {
	c net.Conn
	d time.Duration
}

func (r idleTimeoutReader) Read(p []byte) (int, error) {
	_ = r.c.SetDeadline(time.Now().Add(r.d))
	return r.c.Read(p)
}

type idleTimeoutWriter struct {
	c net.Conn
	d time.Duration
}

func (w idleTimeoutWriter) Write(p []byte) (int, error) {
	_ = w.c.SetDeadline(time.Now().Add(w.d))
	return w.c.Write(p)
}

func (f *ftpClient) retrToFile(p, local string) error {
	p, err := cleanFTPPath(p)
	if err != nil || p == "/" || isDriveRoot(p) {
		return errors.New("bad file path")
	}
	dc, err := f.pasv()
	if err != nil {
		return err
	}
	code, msg, err := f.cmd("RETR %s", p)
	if err != nil || code/100 != 1 {
		_ = dc.Close()
		return fmt.Errorf("RETR: %s", msg)
	}
	out, err := os.Create(local)
	if err != nil {
		_ = dc.Close()
		return err
	}
	_, cpErr := io.Copy(out, idleTimeoutReader{c: dc, d: 45 * time.Second})
	_ = dc.Close()
	closeErr := out.Close()
	rc, rmsg, rerr := f.readReply()
	if cpErr != nil {
		return cpErr
	}
	if closeErr != nil {
		return closeErr
	}
	if rerr != nil || !expect2xx(rc) {
		return fmt.Errorf("RETR end: %s", rmsg)
	}
	return nil
}

func (f *ftpClient) storFromFile(p, local string) error {
	p, err := cleanFTPPath(p)
	if err != nil || isDriveRoot(p) {
		return errors.New("bad target file path")
	}
	in, err := os.Open(local)
	if err != nil {
		return err
	}
	defer in.Close()
	dc, err := f.pasv()
	if err != nil {
		return err
	}
	code, msg, err := f.cmd("STOR %s", p)
	if err != nil || code/100 != 1 {
		_ = dc.Close()
		return fmt.Errorf("STOR: %s", msg)
	}
	_, cpErr := io.Copy(idleTimeoutWriter{c: dc, d: 90 * time.Second}, in)
	_ = dc.Close()
	rc, rmsg, rerr := f.readReply()
	if cpErr != nil {
		return cpErr
	}
	if rerr != nil || !expect2xx(rc) {
		return fmt.Errorf("STOR end: %s", rmsg)
	}
	return nil
}

// copyFile streams the source through a helper temp file so large console
// files are not limited by the phone upload/download buffers.
func (f *ftpClient) copyFile(from, to string) error {
	tmp, err := os.CreateTemp("", "omnidash-ftp-copy-*")
	if err != nil {
		return err
	}
	tmpPath := tmp.Name()
	_ = tmp.Close()
	defer os.Remove(tmpPath)
	want := f.sizeOf(from)
	if err := f.retrToFile(from, tmpPath); err != nil {
		return err
	}
	// movePath deletes the original after this, so a copy cut short has to
	// be an error even where the console said it was fine.
	st, err := os.Stat(tmpPath)
	if err != nil {
		return err
	}
	if want >= 0 && st.Size() != want {
		return fmt.Errorf("%s came over as %d bytes of %d", path.Base(from), st.Size(), want)
	}
	if err := f.storFromFile(to, tmpPath); err != nil {
		return err
	}
	if got := f.sizeOf(to); got >= 0 && got != st.Size() {
		return fmt.Errorf("%s was written as %d bytes of %d", path.Base(to), got, st.Size())
	}
	return nil
}

func (f *ftpClient) copyDirInto(from, to string) error {
	entries, err := f.list(from)
	if err != nil {
		return err
	}
	for _, e := range entries {
		dst := ftpJoin(to, e.Name)
		existing, ok, err := f.statEntry(dst)
		if err != nil {
			return err
		}
		if e.Dir {
			if ok && !existing.Dir {
				return errFTPExists
			}
			if !ok {
				if err := f.simpleCmd("MKD", dst); err != nil {
					return err
				}
			}
			if err := f.copyDirInto(e.Path, dst); err != nil {
				return err
			}
			continue
		}
		if ok && existing.Dir {
			return errFTPExists
		}
		if err := f.copyFile(e.Path, dst); err != nil {
			return err
		}
	}
	return nil
}

// copyPath copies a file or folder into a new target path and fails if anything
// already exists there; Merge is the explicit overwrite path.
func (f *ftpClient) copyPath(from, to string) error {
	src, ok, err := f.statEntry(from)
	if err != nil {
		return err
	}
	if !ok {
		return errors.New("550 No such file or folder")
	}
	if _, ok, err := f.statEntry(to); err != nil {
		return err
	} else if ok {
		return errFTPExists
	}
	if !src.Dir {
		return f.copyFile(from, to)
	}
	if err := f.simpleCmd("MKD", to); err != nil {
		return err
	}
	return f.copyDirInto(from, to)
}

// mergePath merges folder contents into an existing destination folder.
func (f *ftpClient) mergePath(from, to string) error {
	src, ok, err := f.statEntry(from)
	if err != nil {
		return err
	}
	if !ok {
		return errors.New("550 No such file or folder")
	}
	if !src.Dir {
		return errors.New("merge source is not a folder")
	}
	existing, ok, err := f.statEntry(to)
	if err != nil {
		return err
	}
	if !ok {
		return errors.New("550 No such destination folder")
	}
	if !existing.Dir {
		return errFTPExists
	}
	return f.copyDirInto(from, to)
}

func (f *ftpClient) removePath(p string, dir bool) error {
	if !dir {
		return f.simpleCmd("DELE", p)
	}
	entries, err := f.list(p)
	if err != nil {
		return err
	}
	for _, e := range entries {
		if err := f.removePath(e.Path, e.Dir); err != nil {
			return err
		}
	}
	return f.simpleCmd("RMD", p)
}

// movePath renames when the console allows it (same drive) and falls back to
// copy + delete for cross-drive moves, where MoveFileA fails.
func (f *ftpClient) movePath(from, to string) error {
	src, ok, err := f.statEntry(from)
	if err != nil {
		return err
	}
	if !ok {
		return errors.New("550 No such file or folder")
	}
	if _, exists, err := f.statEntry(to); err != nil {
		return err
	} else if exists {
		return errFTPExists
	}
	if err := f.simpleCmd("RNFR", from); err != nil {
		return err
	}
	if err := f.simpleCmd("RNTO", to); err == nil {
		return nil
	}
	if _, exists, _ := f.statEntry(to); exists {
		return errFTPExists
	}
	if src.Dir {
		if err := f.simpleCmd("MKD", to); err != nil {
			return err
		}
		if err := f.copyDirInto(from, to); err != nil {
			return err
		}
	} else if err := f.copyFile(from, to); err != nil {
		return err
	}
	return f.removePath(from, src.Dir)
}

// --- HTTP handlers ---

type ftpBridge struct {
	cfg         dashFTPConfig
	consoleAddr func() string
}

func (b *ftpBridge) connect() (*ftpClient, error) {
	host := strings.TrimSpace(b.cfg.Host)
	if host == "" && b.consoleAddr != nil {
		host = b.consoleAddr()
	}
	if host == "" {
		return nil, errors.New("console offline")
	}
	user := b.cfg.User
	if user == "" {
		user = "xboxftp"
	}
	pass := b.cfg.Pass
	if pass == "" {
		pass = "xboxftp"
	}
	return dialFTP(host, b.cfg.Port, user, pass, 6*time.Second)
}

func writeFTPErr(w http.ResponseWriter, err error) {
	msg := err.Error()
	switch {
	case errors.Is(err, errFTPExists):
		writeDashErr(w, http.StatusConflict, "exists", "An item with that name already exists in the destination folder.")
	case errors.Is(err, errFTPInside):
		writeDashErr(w, http.StatusBadRequest, "inside_self", "A folder cannot be moved or copied into itself.")
	case msg == "console offline":
		writeDashErr(w, http.StatusConflict, "console_offline", "The console is not connected to the helper.")
	case strings.HasPrefix(msg, "connect:"):
		writeDashErr(w, http.StatusBadGateway, "ftp_unreachable", "Could not connect to the console's FTP server. Turn on FTP in Omni360 settings.")
	case strings.HasPrefix(msg, "auth failed"), strings.HasPrefix(msg, "user rejected"):
		writeDashErr(w, http.StatusBadGateway, "ftp_auth", "FTP rejected the username or password (default xboxftp/xboxftp).")
	case strings.Contains(msg, "too large"):
		writeDashErr(w, http.StatusRequestEntityTooLarge, "too_large", "The file is too large for this phone operation.")
	case strings.Contains(msg, "550"), strings.Contains(msg, "no such"), strings.Contains(msg, "No such"):
		writeDashErr(w, http.StatusNotFound, "not_found", "The file or folder was not found on the console.")
	default:
		writeDashErr(w, http.StatusBadGateway, "ftp_error", "FTP error: "+msg)
	}
}

func validateFTPPair(fromRaw, toRaw string) (string, string, string) {
	from, e1 := cleanFTPPath(fromRaw)
	to, e2 := cleanFTPPath(toRaw)
	if e1 != nil || e2 != nil {
		return "", "", "bad_path"
	}
	if isDriveRoot(from) || isDriveRoot(to) {
		return "", "", "protected_path"
	}
	if strings.EqualFold(from, to) || pathsInside(to, from) {
		return "", "", "inside_self"
	}
	return from, to, ""
}

func writeFTPPairErr(w http.ResponseWriter, code string) {
	switch code {
	case "protected_path":
		writeDashErr(w, http.StatusBadRequest, "protected_path", "Drive roots cannot be changed")
	case "inside_self":
		writeDashErr(w, http.StatusBadRequest, "inside_self", "Destination is inside the source folder")
	default:
		writeDashErr(w, http.StatusBadRequest, "bad_path", "bad path")
	}
}

func registerDashFTPRoutes(mux *http.ServeMux, auth dashAuth, b *ftpBridge) {

	mux.HandleFunc("/api/dash/ftp/list", dashGuard(auth, http.MethodGet, func(w http.ResponseWriter, r *http.Request) {
		p, err := cleanFTPPath(r.URL.Query().Get("path"))
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "bad_path", "bad path")
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		entries, err := f.list(p)
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "path": p, "entries": entries})
	}))

	mux.HandleFunc("/api/dash/ftp/download", dashGuard(auth, http.MethodGet, func(w http.ResponseWriter, r *http.Request) {
		p, err := cleanFTPPath(r.URL.Query().Get("path"))
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "bad_path", "bad path")
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		data, err := f.download(p, dashFTPMaxFileBytes)
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		w.Header().Set("Content-Type", "application/octet-stream")
		w.Header().Set("Content-Length", strconv.Itoa(len(data)))
		w.Header().Set("Content-Disposition", "attachment")
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write(data)
	}))

	mux.HandleFunc("/api/dash/ftp/upload", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		p, err := cleanFTPPath(r.URL.Query().Get("path"))
		if err != nil {
			writeDashErr(w, http.StatusBadRequest, "bad_path", "bad path")
			return
		}
		r.Body = http.MaxBytesReader(w, r.Body, dashFTPMaxUpBytes)
		data, err := io.ReadAll(r.Body)
		if err != nil || len(data) > dashFTPMaxUpBytes {
			writeDashErr(w, http.StatusRequestEntityTooLarge, "too_large", "Upload exceeds size limit")
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.upload(p, data); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true, "size": len(data)})
	}))

	mux.HandleFunc("/api/dash/ftp/mkdir", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Path string `json:"path"`
		}
		if !decodeDashBody(w, r, 8192, &in) {
			return
		}
		p, err := cleanFTPPath(in.Path)
		if err != nil || isDriveRoot(p) {
			writeDashErr(w, http.StatusBadRequest, "bad_path", "New folder must be inside a drive")
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.simpleCmd("MKD", p); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))

	mux.HandleFunc("/api/dash/ftp/delete", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			Path string `json:"path"`
			Dir  bool   `json:"dir"`
		}
		if !decodeDashBody(w, r, 8192, &in) {
			return
		}
		p, err := cleanFTPPath(in.Path)
		if err != nil || isDriveRoot(p) {
			writeDashErr(w, http.StatusBadRequest, "protected_path", "Drive roots cannot be deleted")
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.removePath(p, in.Dir); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))

	mux.HandleFunc("/api/dash/ftp/move", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			From string `json:"from"`
			To   string `json:"to"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		from, to, cerr := validateFTPPair(in.From, in.To)
		if cerr != "" {
			writeFTPPairErr(w, cerr)
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.movePath(from, to); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))

	mux.HandleFunc("/api/dash/ftp/copy", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			From string `json:"from"`
			To   string `json:"to"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		from, to, cerr := validateFTPPair(in.From, in.To)
		if cerr != "" {
			writeFTPPairErr(w, cerr)
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.copyPath(from, to); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))

	mux.HandleFunc("/api/dash/ftp/merge", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			From string `json:"from"`
			To   string `json:"to"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		from, to, cerr := validateFTPPair(in.From, in.To)
		if cerr != "" {
			writeFTPPairErr(w, cerr)
			return
		}
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.mergePath(from, to); err != nil {
			if err.Error() == "merge source is not a folder" {
				writeDashErr(w, http.StatusBadRequest, "bad_path", "Merge source must be a folder")
				return
			}
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))

	mux.HandleFunc("/api/dash/ftp/rename", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		var in struct {
			From string `json:"from"`
			To   string `json:"to"`
		}
		if !decodeDashBody(w, r, 16384, &in) {
			return
		}
		from, e1 := cleanFTPPath(in.From)
		to, e2 := cleanFTPPath(in.To)
		if e1 != nil || e2 != nil || isDriveRoot(from) || isDriveRoot(to) {
			writeDashErr(w, http.StatusBadRequest, "protected_path", "Cannot rename that path")
			return
		}
		// RNTO takes a path resolved against cwd, not relative to from's parent.
		f, err := b.connect()
		if err != nil {
			writeFTPErr(w, err)
			return
		}
		defer f.close()
		if err := f.simpleCmd("RNFR", from); err != nil {
			writeFTPErr(w, err)
			return
		}
		if err := f.simpleCmd("RNTO", to); err != nil {
			writeFTPErr(w, err)
			return
		}
		writeDashJSON(w, http.StatusOK, map[string]any{"ok": true})
	}))
}
