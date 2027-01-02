package main

import (
	"net"
	"net/http"
	"net/url"
	"strconv"
	"strings"

	"github.com/skip2/go-qrcode"
)

// QR pairing for the OmniDash Android app. A scanned code carries only the
// helper's LAN address and its dash token, in an omnidash:// deep link:
//
//	omnidash://pair?h=<host:port>&k=<dash token>
//
// The QR is rendered by the loopback-only server (127.0.0.1, opened from the
// tray or linked from the PC download page). The dash token is never put on an
// unauthenticated LAN route, and archive.org keys are never part of a QR.

func dashPairURI(hostport, token string) string {
	return "omnidash://pair?h=" + url.QueryEscape(hostport) + "&k=" + url.QueryEscape(token)
}

func isTailscaleCGNAT(ip net.IP) bool {
	v4 := ip.To4()
	return v4 != nil && v4[0] == 100 && v4[1] >= 64 && v4[1] <= 127
}

// lanIPv4Candidates lists this PC's usable IPv4 addresses, best default first:
// the address the OS routes traffic through, then private LAN ranges, then
// anything else (VPN/Tailscale last). Loopback is not in the general list but
// may be requested explicitly for `adb reverse` or a local emulator.
func lanIPv4Candidates() []string {
	seen := map[string]bool{}
	var primary, lan, other, tail []string

	add := func(s string, primaryOk bool) {
		ip := net.ParseIP(s).To4()
		if ip == nil || ip.IsLoopback() || ip.IsLinkLocalUnicast() || ip.IsUnspecified() || seen[s] {
			return
		}
		seen[s] = true
		switch {
		case primaryOk:
			primary = append(primary, s)
		case isTailscaleCGNAT(ip):
			tail = append(tail, s)
		case ip.IsPrivate():
			lan = append(lan, s)
		default:
			other = append(other, s)
		}
	}

	// A UDP "dial" sends no packets; it only asks the routing table which local
	// address traffic to that destination would leave from.
	if c, err := net.Dial("udp4", "192.0.2.1:9"); err == nil {
		if ua, ok := c.LocalAddr().(*net.UDPAddr); ok {
			add(ua.IP.String(), true)
		}
		c.Close()
	}

	if ifaces, err := net.Interfaces(); err == nil {
		for _, iface := range ifaces {
			if iface.Flags&net.FlagUp == 0 || iface.Flags&net.FlagLoopback != 0 {
				continue
			}
			addrs, err := iface.Addrs()
			if err != nil {
				continue
			}
			for _, a := range addrs {
				if ipnet, ok := a.(*net.IPNet); ok {
					add(ipnet.IP.String(), false)
				}
			}
		}
	}

	out := make([]string, 0, len(seen))
	for _, group := range [][]string{primary, lan, other, tail} {
		out = append(out, group...)
	}
	return out
}

func pickDashPairIP(want string, list []string) string {
	want = strings.TrimSpace(want)
	// Loopback is allowed for `adb reverse tcp:<port> tcp:<port>` and USB.
	if want == "127.0.0.1" {
		return want
	}
	for _, ip := range list {
		if ip == want {
			return ip
		}
	}
	if len(list) > 0 {
		return list[0]
	}
	return "127.0.0.1"
}

type dashPairInfo struct {
	OK       bool     `json:"ok"`
	IP       string   `json:"ip"`
	IPs      []string `json:"ips"`
	Port     int      `json:"port"`
	Hostport string   `json:"hostport"`
	URI      string   `json:"uri"`
	Token    string   `json:"token"`
}

func dashPairInfoFor(wantIP, dashToken string, port int) dashPairInfo {
	if port <= 0 {
		port = httpPort
	}
	list := lanIPv4Candidates()
	ip := pickDashPairIP(wantIP, list)
	hostport := ip + ":" + strconv.Itoa(port)
	return dashPairInfo{
		OK: true, IP: ip, IPs: list, Port: port,
		Hostport: hostport, URI: dashPairURI(hostport, dashToken), Token: dashToken,
	}
}

// registerDashPairRoutes attaches /qr, /qr.png, /api/pair-info and disconnect
// to the loopback-only mux created by newPcMuxWithDash. Opening /qr is what
// enables the OmniDash LAN routes; disconnecting turns them off and removes the
// token so reconnecting gets a new one.
func registerDashPairRoutes(mux *http.ServeMux, allowed func(http.ResponseWriter, *http.Request) bool, q *pcQueue, access *dashAccess, port int) {
	if access == nil {
		return
	}
	serveable := func(w http.ResponseWriter, r *http.Request, method string) bool {
		if !allowed(w, r) {
			return false
		}
		if r.Method != method {
			http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
			return false
		}
		return true
	}

	mux.HandleFunc("/api/pair-info", func(w http.ResponseWriter, r *http.Request) {
		if !serveable(w, r, http.MethodGet) {
			return
		}
		token := access.token()
		if token == "" {
			http.NotFound(w, r)
			return
		}
		writeJSON(w, http.StatusOK, dashPairInfoFor(r.URL.Query().Get("ip"), token, port))
	})

	mux.HandleFunc("/qr.png", func(w http.ResponseWriter, r *http.Request) {
		if !serveable(w, r, http.MethodGet) {
			return
		}
		token := access.token()
		if token == "" {
			http.NotFound(w, r)
			return
		}
		info := dashPairInfoFor(r.URL.Query().Get("ip"), token, port)
		png, err := qrcode.Encode(info.URI, qrcode.Medium, 360)
		if err != nil {
			http.Error(w, "could not encode QR", http.StatusInternalServerError)
			return
		}
		w.Header().Set("Content-Type", "image/png")
		w.Header().Set("Content-Length", strconv.Itoa(len(png)))
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write(png)
	})

	mux.HandleFunc("/qr", func(w http.ResponseWriter, r *http.Request) {
		if !serveable(w, r, http.MethodGet) {
			return
		}
		access.connect()
		h := w.Header()
		h.Set("Content-Type", "text/html; charset=utf-8")
		h.Set("Cache-Control", "no-store")
		h.Set("Content-Length", strconv.Itoa(len(dashQRHTML)))
		h.Set("Referrer-Policy", "no-referrer")
		h.Set("X-Content-Type-Options", "nosniff")
		h.Set("Content-Security-Policy",
			"default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; img-src 'self' data:; base-uri 'none'; form-action 'none'; frame-ancestors 'none'")
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(dashQRHTML))
	})

	mux.HandleFunc("/api/pair-disconnect", func(w http.ResponseWriter, r *http.Request) {
		if !serveable(w, r, http.MethodPost) {
			return
		}
		access.disconnect()
		writeJSON(w, http.StatusOK, map[string]any{"ok": true})
	})
}

const dashQRHTML = `<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Omni360 Helper - OmniDash QR</title>
<style>
  * { box-sizing: border-box; }
  [hidden] { display: none !important; }
  body { margin: 0; background: #161616; color: #F2F1EC; font: 15px/1.55 Inter, "Segoe UI", system-ui, -apple-system, sans-serif; }
  main { max-width: 900px; margin: 0 auto; padding: 36px 20px 56px; }
  .brand { display: inline-flex; align-items: center; gap: 8px; color: #74D874; font-weight: 700; letter-spacing: .02em; font-size: 13px; }
  .brand::before { content: ""; width: 10px; height: 10px; border-radius: 50%; background: #74D874; }
  h1 { font-size: 30px; line-height: 1.15; margin: 8px 0 10px; font-weight: 700; letter-spacing: -.5px; }
  .lead { color: #96978F; margin: 0 0 22px; max-width: 68ch; }
  .card { background: #1D1E1C; border: 1px solid #2F322E; border-radius: 18px; padding: 24px; display: grid; grid-template-columns: auto 1fr; gap: 28px; align-items: start; }
  @media (max-width: 700px) { .card { grid-template-columns: 1fr; justify-items: center; } }
  .qrbox { background: #F2F1EC; padding: 14px; border-radius: 22px; width: 244px; height: 244px; display: flex; align-items: center; justify-content: center; }
  .qrbox img { width: 216px; height: 216px; display: block; }
  .side { min-width: 0; width: 100%; display: grid; gap: 14px; }
  label { display: grid; gap: 6px; font-size: 12px; color: #96978F; }
  select, input { width: 100%; background: #121312; color: #F2F1EC; border: 1px solid #2F322E; border-radius: 12px; padding: 10px 13px; font: inherit; }
  select { border-radius: 999px; padding: 10px 16px; }
  .row { display: flex; gap: 8px; align-items: center; }
  .mono { flex: 1; font-family: Consolas, ui-monospace, monospace; font-size: 13px; background: #121312; border: 1px solid #2F322E; border-radius: 12px; padding: 10px 13px; overflow-wrap: anywhere; }
  .btn { display: inline-flex; align-items: center; justify-content: center; border-radius: 999px; border: 1px solid #2F322E; background: #242622; color: #F2F1EC; padding: 9px 16px; cursor: pointer; text-decoration: none; font: inherit; white-space: nowrap; font-size: 13px; font-weight: 600; }
  .btn:hover { background: #2B2E29; }
  .btn:focus-visible, a:focus-visible, select:focus-visible { outline: 2px solid #F2F1EC; outline-offset: 2px; }
  .btn.primary { background: #F2F1EC; color: #161616; border-color: #F2F1EC; font-weight: 650; }
  .btn.primary:hover { background: #FFFFFF; border-color: #FFFFFF; }
  .btn.danger { color: #FF7066; }
  .steps { margin: 20px 0 0; color: #96978F; font-size: 13px; line-height: 1.7; }
  .steps b { color: #F2F1EC; font-weight: 600; }
  .foot { margin-top: 20px; font-size: 13px; display: flex; flex-wrap: wrap; align-items: center; gap: 14px; }
  a { color: #74D874; }
  #disconnectMsg { margin: 20px 0 0; color: #F2F1EC; }
</style>
</head>
<body>
<main>
  <span class="brand">Omni360 Helper · OmniDash</span>
  <h1>Connect phone with QR</h1>
  <p class="lead">Scan the code with the OmniDash app on its welcome screen or in Settings, or with your phone's camera app. The address and token fill in automatically.</p>

  <div class="card" id="pairCard">
    <div class="qrbox"><img id="qrimg" alt="QR" width="216" height="216"></div>
    <div class="side">
      <label>Network interface (this PC's IP address)
        <select id="ipsel"></select>
      </label>
      <label>Helper address</label>
      <div class="row">
        <div class="mono" id="hostport">…</div>
        <button class="btn" id="copyHost" type="button">Copy</button>
      </div>
      <label>Dash token</label>
      <div class="row">
        <div class="mono" id="tokview">••••••••</div>
        <button class="btn" id="showTok" type="button">Show</button>
        <button class="btn" id="copyTok" type="button">Copy</button>
      </div>
      <div class="row">
        <a id="deeplink" class="btn primary" href="#">Open in OmniDash</a>
      </div>
    </div>
  </div>

  <div class="steps" id="steps">
    <div><b>1.</b> Your phone must be on the same Wi-Fi as this PC.</div>
    <div><b>2.</b> In OmniDash, choose <b>Scan QR code</b> on the welcome screen or in Settings.</div>
    <div><b>3.</b> The app checks the connection and opens Home automatically.</div>
  </div>

  <p id="disconnectMsg" hidden>Phone disconnected. The dash token was changed. Open Connect phone with QR again to pair another phone.</p>

  <p class="foot">
    <button class="btn danger" id="disconnectBtn" type="button">Disconnect phone</button>
    <a id="backlink" href="#">&larr; Download games on this PC</a>
  </p>
</main>
<script>
(function () {
  'use strict';
  var token = new URLSearchParams(location.search).get('k') || '';
  var shown = false;
  var info = null;
  var disconnected = false;
  var qrImg = document.getElementById('qrimg');
  var ipSel = document.getElementById('ipsel');
  var hostportEl = document.getElementById('hostport');
  var tokEl = document.getElementById('tokview');
  var link = document.getElementById('deeplink');
  var pairCard = document.getElementById('pairCard');
  var steps = document.getElementById('steps');
  var disconnectBtn = document.getElementById('disconnectBtn');
  var disconnectMsg = document.getElementById('disconnectMsg');
  document.getElementById('backlink').href = '/?k=' + encodeURIComponent(token);

  function renderToken() { tokEl.textContent = shown ? (info ? info.token : '') : '••••••••'; }
  document.getElementById('showTok').addEventListener('click', function () {
    shown = !shown;
    this.textContent = shown ? 'Hide' : 'Show';
    renderToken();
  });

  function copy(text) {
    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).catch(function () {});
    }
  }
  document.getElementById('copyHost').addEventListener('click', function () { if (info) copy(info.hostport); });
  document.getElementById('copyTok').addEventListener('click', function () { if (info) copy(info.token); });

  disconnectBtn.addEventListener('click', async function () {
    if (!window.confirm('Disconnect the phone and change the dash token?')) return;
    try {
      var res = await fetch('/api/pair-disconnect?k=' + encodeURIComponent(token), { method: 'POST' });
      if (!res.ok) return;
      disconnected = true;
      info = null;
      pairCard.hidden = true;
      steps.hidden = true;
      disconnectBtn.hidden = true;
      disconnectMsg.hidden = false;
    } catch (e) { /* keep the current view */ }
  });

  ipSel.addEventListener('change', function () { load(ipSel.value); });

  async function load(wantIp) {
    if (disconnected) return;
    try {
      var res = await fetch('/api/pair-info?k=' + encodeURIComponent(token) + '&ip=' + encodeURIComponent(wantIp || ''));
      if (!res.ok) return;
      var d = await res.json();
      var ipChanged = !info || info.ip !== d.ip;
      info = d;
      hostportEl.textContent = d.hostport;
      link.href = d.uri;
      renderToken();
      var opts = d.ips.slice();
      if (opts.indexOf(d.ip) < 0) opts.unshift(d.ip);
      ipSel.innerHTML = '';
      for (var i = 0; i < opts.length; i++) {
        var o = document.createElement('option');
        o.value = opts[i];
        o.textContent = opts[i] + (opts[i] === '127.0.0.1' ? ' (USB / adb reverse)' : '');
        ipSel.appendChild(o);
      }
      ipSel.value = d.ip;
      if (ipChanged || wantIp) {
        qrImg.src = '/qr.png?k=' + encodeURIComponent(token) + '&ip=' + encodeURIComponent(d.ip);
      }
    } catch (e) { /* keep last state */ }
  }
  load('');
  setInterval(function () { load(ipSel.value); }, 5000);
})();
</script>
</body>
</html>
`
