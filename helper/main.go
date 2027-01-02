// Omni360 Helper: downloads Store games on a PC for the console.
//
// The console stays in charge. It asks the helper to fetch an archive.org
// file (sending the user's archive.org key header with the request), and
// then reads that file from the helper in byte ranges over plain HTTP. These
// are the same ranges it would otherwise ask archive.org for. The helper
// fetches with many connections into a cache file and answers each range as
// soon as those bytes are on disk, so the console's copy runs alongside the
// PC's download instead of after it. Unzipping, checking and installing all
// stay on the console.
//
// Finding the helper: every few seconds it broadcasts
// "OMNI360-HELPER 2 <http port> <id> <name>" on UDP port 36060, so Omni360
// can find it without anyone typing an address. Everything but /hello and
// /pair needs a paired console's token (?t=) - see pairing.go. The 2 is the
// protocol's version; version.go has what the console does with it.
//
// HTTP, on port 36061:
//
//	GET  /hello?p=P&v=V[&mem_free=M&mem_total=M&temp_cpu=C&temp_gpu=C&temp_mem=C&temp_case=C]
//	                                    -> "omni360-helper 2 <id> <version>"
//	GET  /api/guide/live?t=TOKEN...     GuidePlugin outbound telemetry poll + queued power command
//	GET  /api/dash/status?k=TOKEN       OmniDash app: helper, console, queue and keys_saved
//	POST /api/dash/power?k=TOKEN        OmniDash app: queue restart or poweroff (game or dashboard with pwv>=2)
//	GET  /api/dash/screenshot?k=TOKEN   OmniDash app: PNG from XBDM's screenshot command
//	GET  /api/dash/catalog?k=TOKEN      OmniDash app: Store catalog search/filter
//	GET  /api/dash/queue?k=TOKEN        OmniDash app: full PC download queue
//	POST /api/dash/queue/add?k=TOKEN    OmniDash app: queue a Store game on the PC
//	POST /api/dash/queue/retry?k=TOKEN  OmniDash app: retry a failed PC download
//	POST /api/dash/queue/remove?k=TOKEN OmniDash app: remove a PC queue job
//	POST /api/dash/keys?k=TOKEN         OmniDash app: save archive.org keys on the PC
//	GET  /api/dash/cover?k=TOKEN&id=N   OmniDash app: scaled cover as raw RGBA
//	GET  /api/dash/ftp/list?k=TOKEN&path=P
//	POST /api/dash/ftp/{upload,mkdir,delete,rename}?k=TOKEN
//	GET  /api/dash/ftp/download?k=TOKEN&path=P
//	GET  /api/dash/games?k=TOKEN        OmniDash app: installed games from console
//	GET  /api/dash/game_icon?k=TOKEN&idx=N
//	GET  /api/dash/marks?k=TOKEN        OmniDash app: marks and collections
//	POST /api/dash/marks/update?k=TOKEN
//	POST /api/dash/marks/reload?k=TOKEN (restarts Omni360 via SITE EXEC, never hardware)
//	GET  /api/dash/library/diagnose?k=TOKEN
//	GET  /api/dash/queue/diagnose?k=TOKEN
//	POST /api/dash/update/helper?k=TOKEN OmniDash app: check and install the
//	                                    helper's signed self-update now
//	                                    The /api/dash/* routes stay off until the user
//	                                    picks Connect phone with QR; disconnecting turns
//	                                    them off and clears the token.
//	GET  /pair/request                  -> "<request id> <code>"; asks on the PC
//	GET  /pair/wait?r=ID                -> "<token> <id>" once allowed
//	POST /fetch?item=I&file=F           start (or keep) a download; the
//	                                    request's Authorization: LOW header is
//	                                    passed to archive.org but never saved
//	GET  /file/<item>/<file>           the file; Range supported; waits for
//	                                    bytes not downloaded yet
//	GET  /status?item=I&file=F          "<size> <bytes done>"
//	POST /forget?item=I&file=F          drop the cached copy
//	GET  /speed?bytes=N                 N bytes from memory, for the
//	                                    console's speed test
//	GET  /pc/queue                      JSON list of games queued on the PC
//	                                    page that this console can install
//	GET  /pc/done?item=I&file=F         the console installed one: remove it
//	                                    from the page and drop its cached file
//	POST /pc/console/status             Omni360's live activity, queue and speed
//	GET  /pc/local/queue                JSON list of local games prepared on
//	                                    this PC (ISO converted to GOD, or a
//	                                    GOD / folder / XBLA package)
//	GET  /pc/local/file/<id>/<rel>      one prepared file; Range supported
//	GET  /pc/local/done?id=ID           the console installed one: drop it
//	GET  /pc/local/stopped?id=ID&why=W  it stopped copying one: kept, and not
//	                                    sent again until the page asks
//
// Separately, a page on 127.0.0.1 (opened from the tray, or by the link that
// -terminal prints) lets the user queue Store games while the console is off
// (issue #157). It downloads into the same cache with archive.org keys saved on the PC; see pcfirst.go. When a
// paired console starts, it asks /pc/queue and installs the games itself.
// The same loopback server also serves /qr (dash_pair.go), the OmniDash QR
// pairing page opened from the tray by "Connect phone with QR". Opening that
// page turns the /api/dash/* routes on; Disconnect phone turns them off again.
package main

import (
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"syscall"
	"time"

	"fyne.io/systray"
)

const announcePort = 36060

var httpPort = 36061

// app is the running helper: what the tray and the updater work with.
type app struct {
	store        *store
	pair         *pairing
	settings     *settings
	updates      *updater
	srv          *http.Server
	dataDir      string // pairing.json, settings.json, the log
	downloadsDir string // the downloads themselves
	logPath      string
	pinned       bool   // -cache was given: the tray can't change the folder
	pcURL        string // local page for downloading games on the PC first
	pcQRURL      string // loopback-only QR pairing page for the OmniDash app
	pc           *pcQueue
	local        *localQueue
	dashAccess   *dashAccess // OmniDash LAN routes, off until Connect phone with QR
	terminal     bool        // -terminal was given: no tray
}

func main() {
	beDpiAware() // before the tray makes any window
	cacheDir := flag.String("cache", "", "where downloads are kept (default: the folder chosen in the tray, or the data folder)")
	dataDir := flag.String("data", defaultDataDir(), "where pairing, settings and the log are kept")
	conns := flag.Int("connections", 8, "connections to Internet Archive, shared by every download")
	cacheGB := flag.Int64("cache-gb", 50, "how much the downloads folder may hold, in GB")
	flag.IntVar(&httpPort, "port", httpPort, "HTTP port the console reads from")
	dashTokenFlag := flag.String("dash-token", "", "token the OmniDash app uses after Connect phone with QR (default: generated on connect)")
	ftpHostFlag := flag.String("ftp-host", "", "console FTP host for the OmniDash app (default: the paired console's address)")
	ftpPortFlag := flag.Int("ftp-port", 21, "console FTP port for the OmniDash app")
	ftpUserFlag := flag.String("ftp-user", "xboxftp", "console FTP username for the OmniDash app (default xboxftp, as Omni360)")
	ftpPassFlag := flag.String("ftp-pass", "xboxftp", "console FTP password for the OmniDash app (default xboxftp, as Omni360)")
	showVersion := flag.Bool("version", false, "print the version and quit")
	terminal := flag.Bool("terminal", false, "answer pairing in this terminal, with no tray or dialogs (Linux only)")
	flag.Parse()
	if *showVersion {
		fmt.Printf("Omni360 Helper %s (protocol %d)\n", helperVersion, protocol)
		return
	}
	if *terminal && runtime.GOOS != "linux" {
		log.Fatal("-terminal works on Linux only")
	}

	if err := os.MkdirAll(*dataDir, 0o755); err != nil {
		log.Fatalf("can't make the data folder %s: %v", *dataDir, err)
	}
	// The log goes to a file in the data folder as well, for "Open log" when
	// there's no console window.
	logPath := filepath.Join(*dataDir, "helper.log")
	if f, err := os.OpenFile(logPath, os.O_CREATE|os.O_WRONLY|os.O_TRUNC, 0o644); err == nil {
		log.SetOutput(fileFirst{f})
	}

	a := &app{dataDir: *dataDir, logPath: logPath, settings: loadSettings(*dataDir), updates: newUpdater(), terminal: *terminal}
	a.downloadsDir = *dataDir
	switch {
	case *cacheDir != "":
		a.downloadsDir, a.pinned = *cacheDir, true
	case a.settings.Downloads != "":
		a.downloadsDir = a.settings.Downloads
	}
	if err := os.MkdirAll(a.downloadsDir, 0o755); err != nil {
		// A drive that's gone - unplugged, or a letter that moved. Better to
		// keep working from the data folder than not start; the tray shows
		// where downloads are.
		log.Printf("can't use the downloads folder %s (%v) - using %s for now", a.downloadsDir, err, *dataDir)
		a.downloadsDir = *dataDir
	}
	if clean := a.settings.CleanUp; clean != "" && !sameFolder(clean, a.downloadsDir) {
		go emptyDownloads(clean, func() {
			a.settings.mu.Lock()
			if a.settings.CleanUp == clean {
				a.settings.CleanUp = ""
				a.settings.save()
			}
			a.settings.mu.Unlock()
		})
	}
	go removeOldProgram()

	a.store = newStore(a.downloadsDir, *conns, *cacheGB<<30)
	a.pair = loadPairing(*dataDir)
	a.pc = newPcQueue(a.store, a.dataDir)
	if a.terminal {
		a.pair.ask = askInTerminal
	}
	a.local = newLocalQueue(a.dataDir)

	name, _ := os.Hostname()
	go announce(name, a.pair.ID)

	a.dashAccess = newDashAccess(*dataDir, *dashTokenFlag)
	mux := http.NewServeMux()
	registerHandlers(mux, a.store, a.pair, a.pc, a.local, a.dashAccess)
	ftpCfg := dashFTPConfig{Host: *ftpHostFlag, Port: *ftpPortFlag, User: *ftpUserFlag, Pass: *ftpPassFlag}
	registerDashExtra(mux, a.pc, a.dashAccess, ftpCfg, a.dataDir, func() string { return a.pair.consoleStatus().Address })
	registerGuideLiveRoutes(mux, a.pair, a.dashAccess, func() string { return a.pair.consoleStatus().Address })
	registerDashHelperUpdateRoute(mux, a.dashAccess, a.updates, a)
	a.srv = &http.Server{
		Handler:           logRequests(mux),
		ReadHeaderTimeout: 30 * time.Second,
	}

	log.Printf("Omni360 Helper %s on port %d, downloads in %s", helperVersion, httpPort, a.downloadsDir)
	ln, err := listen(fmt.Sprintf(":%d", httpPort))
	if err != nil {
		log.Fatal(err)
	}
	listenHint(httpPort)
	go func() {
		if err := a.srv.Serve(ln); err != http.ErrServerClosed {
			log.Fatal(err)
		}
	}()
	go a.updates.checkLoop(a)
	startPcPage(a)
	if a.terminal {
		runTerminal(a)
	}
	runTray(a)
}

// startPcPage serves the "Download games on this PC" page on loopback only,
// and resumes anything queued there before this run.
func startPcPage(a *app) {
	q := a.pc
	go q.run()
	if a.local != nil {
		go a.local.run()
		a.local.wakeUp()
	}

	token := randomHex(16)
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		log.Printf("download page couldn't start: %v", err)
		return
	}
	base := "http://" + ln.Addr().String()
	a.pcURL = base + "/?k=" + token
	a.pcQRURL = base + "/qr?k=" + token
	pagePairing, pageStore = a.pair, a.store
	srv := &http.Server{Handler: newPcMuxWithDash(q, a.local, token, a.dashAccess, httpPort), ReadHeaderTimeout: 10 * time.Second}
	go func() {
		if err := srv.Serve(ln); err != nil && err != http.ErrServerClosed {
			log.Printf("download page stopped: %v", err)
		}
	}()
	log.Printf("download page ready on %s", ln.Addr().String())
}

// listen opens the HTTP port, waiting a little for it: after an update or a
// change of folder, the helper that started this one may not have let go of
// it yet.
func listen(addr string) (net.Listener, error) {
	var err error
	for i := 0; i < 30; i++ {
		var ln net.Listener
		if ln, err = net.Listen("tcp", addr); err == nil {
			return ln, nil
		}
		time.Sleep(500 * time.Millisecond)
	}
	return nil, fmt.Errorf("can't listen on %s - is another Omni360 Helper running? %w", addr, err)
}

// restart starts cmd - this program again, or its update - and quits this
// one once it has.
func (a *app) restart(cmd *exec.Cmd) error {
	if a.terminal {
		// In place, so the new one keeps the terminal. The port closes with
		// this program.
		log.Printf("restarting")
		return syscall.Exec(cmd.Path, cmd.Args, os.Environ())
	}
	return restartImpl(a, cmd)
}

// restartImpl is a var so tests can observe a verified update swap without
// quitting the test runner or touching a tray icon.
var restartImpl = func(a *app, cmd *exec.Cmd) error {
	if err := cmd.Start(); err != nil {
		return err
	}
	log.Printf("restarting")
	a.srv.Close() // the port is the new one's
	systray.Quit()
	return nil
}

// fileFirst writes the log to the file, and to the console too when there is
// one. io.MultiWriter stopped at the first error, and a release build has no
// console, so nothing reached the file at all.
type fileFirst struct{ f *os.File }

func (w fileFirst) Write(p []byte) (int, error) {
	n, err := w.f.Write(p)
	os.Stderr.Write(p) // no console: fails, and that's fine
	return n, err
}

// defaultDataDir is where the helper has always kept its files, and where
// downloads go until another folder is chosen.
func defaultDataDir() string {
	if dir, err := os.UserCacheDir(); err == nil {
		return filepath.Join(dir, "Omni360Helper")
	}
	return "Omni360Helper"
}

// announce broadcasts the helper's port on the LAN every 3 seconds.
//
// 255.255.255.255 alone isn't enough: Windows sends it out of one network
// adapter only, and a PC with more than one - Wi-Fi and Ethernet, Hyper-V's
// or WSL's virtual switch, a VPN - can send it everywhere but where the
// Xbox is. So it also goes to each adapter's own subnet broadcast
// (192.168.68.255 and so on), from that adapter's address, which always
// leaves through that adapter. Re-read each round, so an adapter that comes
// up later - Wi-Fi joining after start - is covered.
func announce(name, id string) {
	msg := []byte(fmt.Sprintf("OMNI360-HELPER %d %d %s %s", protocol, httpPort, id, name))
	send := func(from net.IP, to net.IP) {
		var local *net.UDPAddr
		if from != nil {
			local = &net.UDPAddr{IP: from}
		}
		if conn, err := net.DialUDP("udp4", local, &net.UDPAddr{IP: to, Port: announcePort}); err == nil {
			conn.Write(msg)
			conn.Close()
		}
	}
	for {
		send(nil, net.IPv4bcast)
		for _, b := range subnetBroadcasts() {
			send(b.from, b.to)
		}
		time.Sleep(3 * time.Second)
	}
}

type broadcastTarget struct{ from, to net.IP }

// subnetBroadcasts lists each up IPv4 adapter's address and its subnet's
// broadcast address, leaving out loopback and link-local (169.254.x.x) ones,
// which no Xbox is reachable on.
func subnetBroadcasts() []broadcastTarget {
	var targets []broadcastTarget
	ifaces, err := net.Interfaces()
	if err != nil {
		return nil
	}
	for _, iface := range ifaces {
		if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagLoopback != 0 || iface.Flags&net.FlagBroadcast == 0 {
			continue
		}
		addrs, err := iface.Addrs()
		if err != nil {
			continue
		}
		for _, a := range addrs {
			ipnet, ok := a.(*net.IPNet)
			if !ok {
				continue
			}
			ip := ipnet.IP.To4()
			if ip == nil || ip.IsLinkLocalUnicast() || len(ipnet.Mask) != net.IPv4len {
				continue
			}
			bcast := make(net.IP, net.IPv4len)
			for i := range ip {
				bcast[i] = ip[i] | ^ipnet.Mask[i]
			}
			targets = append(targets, broadcastTarget{from: ip, to: bcast})
		}
	}
	return targets
}

func logRequests(h http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		// The console's status comes every 3 seconds, and the Guide plugin's
		// and the phone's about as often: megabytes a day of lines saying
		// nothing, in a log only cleared when the helper starts.
		switch r.URL.Path {
		case "/pc/console/status", "/api/guide/live", "/api/dash/status":
		default:
			log.Printf("%s %s %s %s", r.RemoteAddr, r.Method, r.URL.Path, r.Header.Get("Range"))
		}
		h.ServeHTTP(w, r)
	})
}
