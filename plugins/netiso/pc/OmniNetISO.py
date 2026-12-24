"""Omni360 NetISO Bridge – experimental PC-side launcher sync.

SPDX-License-Identifier: AGPL-3.0-only
Uses the independently distributed GPL-3.0 NetISO Manager modules and launcher.
No console plugin installation, Aurora scripts, or game downloads.
"""
import argparse
import ftplib
import getpass
import hashlib
import io
import ipaddress
import json
import os
from pathlib import Path
import queue
import socket
import sys
import threading
import urllib.request

VERSION = "0.3.0-preview"
REVISION = "5b841810c6694a5e1c0a1e50f775198269fd6766"
UPSTREAM = "https://raw.githubusercontent.com/HB-Agadir/NetISO-Manager/" + REVISION + "/app/"
DEPENDENCIES = {
    "netiso_god.py": "2f41b7415467c8c8220918b15e4b531f51005bd7",
    "netiso_i18n.py": "a6612c519931d54aa31dc9869f4f58863d7605a1",
    "netiso_iso.py": "3d4b1d34084210cd114d483313e28d6edfbd47b5",
    "netiso_server.py": "fb6ed2fc9efa91628a85f8b610516c68d8d07d76",
    "netiso_stfs.py": "b15b59977d09e48ac216940f5ded683037229785",
    "netiso_xdvdfs.py": "bbf8164807780fda44b95ac67c311f6cd0f42922",
    "stub.xex": "4a8ea919a9de4c200a2417f87286d4748ca74d1b"
}
ROOT = "/Hdd1/NetISO"
MAX_TILE_BYTES = 1024 * 1024
DEFAULT_FTP_USER = "xboxftp"
DEFAULT_FTP_PASSWORD = "xboxftp"
LAN_NETWORKS = tuple(ipaddress.ip_network(x) for x in
                     ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16"))

class BridgeError(Exception):
    """An error whose text is one plain sentence for the user."""

def git_blob_hash(data):
    return hashlib.sha1(("blob %d\0" % len(data)).encode("ascii") + data).hexdigest()

def lan_address(value):
    try:
        address = ipaddress.IPv4Address(value.strip())
    except ValueError as exc:
        raise ValueError("That is not an IPv4 address; enter the Xbox address like 192.168.1.50.") from exc
    if not any(address in net for net in LAN_NETWORKS):
        raise ValueError("That is not a private home network address; enter the Xbox address like 192.168.1.50.")
    return str(address)

def local_address(console):
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
            sock.connect((console, 4323))
            return lan_address(sock.getsockname()[0])
    except ValueError:
        raise
    except OSError as exc:
        raise BridgeError("This PC has no network route to the Xbox; check both are on the same home network.") from exc

def prepare_dependencies(folder, log, allow_download=True):
    folder = Path(folder).resolve()
    folder.mkdir(parents=True, exist_ok=True)
    for name, expected in DEPENDENCIES.items():
        target = folder / name
        if target.is_file():
            data = target.read_bytes()
            if git_blob_hash(data) == expected:
                continue
            # A user-provided Windows git checkout may have CRLF line endings.
            if name.endswith(".py") and git_blob_hash(data.replace(b"\r\n", b"\n")) == expected:
                continue
            raise ValueError("Unexpected dependency contents: " + str(target))
        if not allow_download:
            raise ValueError("Missing dependency: " + str(target))
        log("Fetching and verifying " + name)
        with urllib.request.urlopen(UPSTREAM + name, timeout=20) as response:
            data = response.read(MAX_TILE_BYTES + 1)
        if len(data) > MAX_TILE_BYTES or git_blob_hash(data) != expected:
            raise ValueError("Dependency did not match the pinned upstream revision: " + name)
        temporary = folder / (name + ".download")
        temporary.write_bytes(data)
        os.replace(temporary, target)
    # Import exactly these pinned module paths, not a same-name module found
    # elsewhere on sys.path. No dependency in this directory is user-written.
    sys.dont_write_bytecode = True
    sys.path.insert(0, str(folder))
    import netiso_iso
    import netiso_server
    for module in (netiso_iso, netiso_server):
        if Path(module.__file__).resolve().parent != folder:
            raise ValueError("Conflicting NetISO dependency already loaded.")
    return netiso_iso, netiso_server, (folder / "stub.xex").read_bytes()

def valid_tile_name(name):
    # FATX-compatible, flat ASCII directory component and safe FTP argument.
    return (isinstance(name, str) and 0 < len(name) <= 42
            and name not in (".", "..") and not name.endswith((" ", "."))
            and all(32 <= ord(c) < 127 and c not in '\\/:*?"<>|' for c in name))

def list_entries(ftp, path):
    """Strict LIST parsing for Omni360's documented Unix-style FTP listing."""
    ftp.cwd(path)
    lines = []
    ftp.retrlines("LIST", lines.append)
    result = {}
    for line in lines:
        if line.startswith("total "):
            continue
        parts = line.split(None, 8)
        if len(parts) != 9 or parts[0][0] not in "-d":
            raise RuntimeError("Unrecognised FTP directory listing; refusing to modify it.")
        name = parts[8]
        if name in (".", ".."):
            continue
        key = name.lower()
        if key in result:
            raise RuntimeError("Conflicting directory entry names.")
        result[key] = (name, parts[0][0] == "d")
    return result

def read_verified(ftp, path, expected):
    result = bytearray()
    def append(data):
        if len(result) + len(data) > len(expected):
            raise ValueError("Unexpected file length: " + path)
        result.extend(data)
    ftp.retrbinary("RETR " + path, append)
    return bytes(result) == expected

def write_new(ftp, path, data):
    if not data or len(data) > MAX_TILE_BYTES:
        raise ValueError("Unexpected tile file size.")
    ftp.storbinary("STOR " + path, io.BytesIO(data))
    if not read_verified(ftp, path, data):
        raise RuntimeError("Upload verification failed: " + path)

def ensure_root(ftp):
    entries = list_entries(ftp, "/Hdd1")
    if "netiso" not in entries:
        ftp.mkd(ROOT)
    elif not entries["netiso"][1]:
        raise RuntimeError("Hdd1:/NetISO exists but is not a directory.")
    return list_entries(ftp, ROOT)

def publish_stub(ftp, path, data):
    # A scan never sees a partial executable as a valid default.xex.
    write_new(ftp, path + "/launcher.tmp", data)
    ftp.rename(path + "/launcher.tmp", path + "/default.xex")

def sync_tiles(ftp, tile_files, log):
    """Create/reuse exact launcher tiles; never delete or replace existing files.

    Returns only names safely synced to the console. The network server must
    serve exactly that accepted subset, preventing a conflicting older tile
    from silently mounting a different game.
    """
    tile_files = list(tile_files)
    seen = set()
    for name, files in tile_files:
        if not valid_tile_name(name) or name.lower() in seen:
            raise ValueError("Invalid or duplicate tile name: " + repr(name))
        seen.add(name.lower())
        if set(files) != {"default.xex", "netiso.cfg"}:
            raise ValueError("Unexpected files in launcher tile.")
        if any(not v or len(v) > MAX_TILE_BYTES for v in files.values()):
            raise ValueError("Unexpected tile file size.")
    root_entries = ensure_root(ftp)
    accepted = set()
    for name, files in tile_files:
        key = name.lower()
        existing = root_entries.get(key)
        path = ROOT + "/" + (existing[0] if existing else name)
        if existing:
            if not existing[1]:
                log("Skipped conflicting file: " + name)
                continue
            entries = list_entries(ftp, path)
            if not entries:
                # A pre-existing empty folder may be user-owned.
                log("Skipped pre-existing empty folder: " + name)
                continue
            allowed = {"default.xex", "netiso.cfg", "netiso_stub.log", "launcher.tmp"}
            if set(entries) - allowed or any(is_dir for _, is_dir in entries.values()):
                log("Skipped non-launcher folder: " + name)
                continue
            # Only resume a partial upload if its config is already identical.
            if "netiso.cfg" not in entries:
                log("Skipped folder with no NetISO config: " + name)
                continue
            identical = True
            for filename in ("netiso.cfg", "default.xex"):
                if filename in entries:
                    try:
                        if not read_verified(ftp, path + "/" + entries[filename][0], files[filename]):
                            identical = False
                    except ValueError:
                        identical = False
                        # RETR may have been aborted; don't issue additional FTP commands.
                        raise RuntimeError("Unexpected existing file size; sync stopped safely.")
            if not identical:
                log("Skipped changed launcher (leave original untouched): " + name)
                continue
            if "launcher.tmp" in entries:
                if "default.xex" in entries:
                    log("Skipped ambiguous launcher folder: " + name)
                    continue
                if not read_verified(ftp, path + "/" + entries["launcher.tmp"][0], files["default.xex"]):
                    log("Skipped incomplete temporary launcher: " + name)
                    continue
                ftp.rename(path + "/" + entries["launcher.tmp"][0], path + "/default.xex")
            elif "default.xex" not in entries:
                publish_stub(ftp, path, files["default.xex"])
            log("Verified: " + name)
        else:
            ftp.mkd(path)
            # Config first, so an interrupted upload cannot expose a launcher
            # with no config. Use a temp name for XEX and verify before rename.
            write_new(ftp, path + "/netiso.cfg", files["netiso.cfg"])
            publish_stub(ftp, path, files["default.xex"])
            log("Added: " + name)
        accepted.add(name)
    stale = set(root_entries) - seen
    if stale:
        log("%d existing folder(s) not in this scan were left untouched." % len(stale))
    return accepted

def select_tiles(iso, roots, log):
    tiles, errors = iso.scan(roots, True, True)
    for path, error in errors:
        log("Skipped %s: %s" % (path, error))
    supported = []
    for tile in tiles:
        # First preview only: disc images and extracted default.xex folders.
        if all(game.is_folder or (not game.is_god and not game.is_xbla
                                  and game.path.lower().endswith(".iso"))
               for game in tile.games):
            supported.append(tile)
    return supported

def prepare_games(roots, cache, log, source=None):
    """Prepare pinned modules and scan only the given folder(s)."""
    roots = [str(Path(p).expanduser().resolve()) for p in roots]
    if not roots or not all(Path(p).is_dir() for p in roots):
        raise BridgeError("The game folder is gone; choose the folder that holds your games again.")
    try:
        iso, net, stub = prepare_dependencies(source or cache, log, allow_download=not source)
    except ValueError as exc:
        raise BridgeError("The NetISO Manager files are wrong or missing; check Internet access or clear the OmniNetISO cache folder and try again.") from exc
    except OSError as exc:
        raise BridgeError("The bridge could not download the NetISO Manager files; check this PC has Internet access and try again.") from exc
    return iso, net, stub, select_tiles(iso, roots, log)

def list_games(roots, cache, log, source=None):
    return prepare_games(roots, cache, log, source)[3]

def open_ftp(console, user, password):
    """Connect and log in, with one plain error sentence for each failure."""
    ftp = ftplib.FTP(timeout=10)
    try:
        ftp.connect(console, 21)
    except (socket.timeout, TimeoutError) as exc:
        ftp.close()
        raise BridgeError("The Xbox did not answer; check it is on, Omni360 is open with FTP on, and the IP is right.") from exc
    except ConnectionRefusedError as exc:
        ftp.close()
        raise BridgeError("The Xbox refused the FTP connection; turn on the FTP server in Omni360 Settings and check the IP.") from exc
    except OSError as exc:
        ftp.close()
        raise BridgeError("The PC cannot reach the Xbox; check both are on the same home network and the IP is right.") from exc
    try:
        ftp.login(user, password)
    except ftplib.Error as exc:
        ftp.close()
        raise BridgeError("The Xbox refused the FTP login; check the FTP username and password in Omni360 Settings (default is xboxftp).") from exc
    except (OSError, EOFError) as exc:
        ftp.close()
        raise BridgeError("The FTP login did not finish; check the Xbox FTP server is on and try again.") from exc
    try:
        ftp.set_pasv(True)
    except OSError:
        pass
    return ftp

def restricted_server(module, bind, console, log):
    """Reuse the upstream NetISO protocol but accept the selected Xbox only."""
    class Server(module.NetIsoServer):
        def start(self):
            self.accepted_count = 0
            listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            try:
                listener.bind((bind, self.port))
                listener.listen(4)
            except OSError as exc:
                listener.close()
                raise BridgeError("The PC could not open port 4323; close any other NetISO server and allow Python on Private networks in Windows Firewall.") from exc
            self._listener = listener
            threading.Thread(target=self._accept_loop, args=(listener,), daemon=True).start()
            self._on_event("server", "Listening on %s:%d for %s only" %
                           (bind, self.port, console))
        def _accept_loop(self, listener):
            while True:
                try:
                    conn, address = listener.accept()
                except OSError:
                    return
                if address[0] != console:
                    conn.close()
                    continue
                conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                with self._lock:
                    self._clients.add(conn)
                self.accepted_count += 1
                threading.Thread(target=self._serve, args=(conn, address[0]), daemon=True).start()
    return Server(lambda kind, msg: log(str(msg)) if kind != "trace" else None)

def start_bridge(roots, console, user, password, cache, log, sync=True, source=None, on_tiles=None):
    console = lan_address(console)
    bind = local_address(console)
    iso, net, stub, tiles = prepare_games(roots, cache, log, source)
    if not tiles:
        raise BridgeError("No Xbox 360 ISO files or game folders were found; pick the folder that holds your games.")
    if on_tiles is not None:
        on_tiles([t.name for t in tiles])
    log("Found %d game tile(s)." % len(tiles))
    if sync:
        if not user or not password:
            raise BridgeError("Enter the FTP username and password from Omni360 (the default for both is xboxftp).")
        ftp = open_ftp(console, user, password)
        try:
            accepted = sync_tiles(ftp, [(t.name, iso.tile_files(
                stub, t, "Start Omni NetISO on your PC.", 0)) for t in tiles], log)
        except ftplib.Error as exc:
            raise BridgeError("The FTP sync with the Xbox failed; check the FTP server in Omni360 is on and try again.") from exc
        except OSError as exc:
            raise BridgeError("The connection to the Xbox dropped during sync; check the home network and try again.") from exc
        finally:
            try:
                ftp.quit()
            except Exception:
                ftp.close()
        tiles = [t for t in tiles if t.name in accepted]
    else:
        log("Serve-only mode: existing console launchers must match this exact catalog; FTP verification skipped.")
    if not tiles:
        raise BridgeError("No launcher tile could be verified on the Xbox; check the FTP account can write to Hdd1 and try again.")
    server = restricted_server(net, bind, console, log)
    server.set_tiles(tiles)
    server.start()
    log("Server ready. Keep this window open while playing.")
    log("PC address for your existing NetISO console plugin: " + bind)
    log("In Omni360 add Hdd1:\\NetISO to library folders and rescan.")
    return server

def self_test(source=None, log=print):
    """Loopback check: start the server, mount/read a synthetic disc, stop."""
    import struct
    import tempfile
    log("PC self-test: starting a loopback NetISO server (no Xbox needed).")
    try:
        iso, net, stub = prepare_dependencies(source or default_cache(), log, allow_download=not source)
    except ValueError as exc:
        raise BridgeError("The NetISO Manager files are wrong or missing; check Internet access or clear the OmniNetISO cache folder and try again.") from exc
    except OSError as exc:
        raise BridgeError("The bridge could not download the NetISO Manager files; check this PC has Internet access and try again.") from exc
    with tempfile.TemporaryDirectory() as directory:
        game = Path(directory) / "Synthetic Demo"
        game.mkdir()
        # Synthetic XEX metadata only, never a real executable or game.
        xex = bytearray(64)
        xex[:4] = b"XEX2"
        struct.pack_into(">III", xex, 0x14, 1, iso.XEX_EXECUTION_INFO, 0x20)
        struct.pack_into(">IIIIBBBB", xex, 0x20, 0x12345678, 0, 0, 0x1234ABCD, 0, 0, 1, 1)
        (game / "default.xex").write_bytes(xex)
        (game / "data.bin").write_bytes(b"synthetic data " * 300)
        tiles = select_tiles(iso, [directory], log)
        if len(tiles) != 1:
            raise BridgeError("The PC self-test could not find its own synthetic game.")
        tile = tiles[0]
        files = iso.tile_files(stub, tile, "PC not reachable", 0)
        if files["default.xex"][:4] != b"XEX2":
            raise BridgeError("The PC self-test could not stamp its synthetic launcher.")
        server = restricted_server(net, "127.0.0.1", "127.0.0.1", log)
        server.port = 0
        server.set_tiles(tiles)
        server.start()
        try:
            port = server._listener.getsockname()[1]
            with socket.create_connection(("127.0.0.1", port), timeout=3) as client:
                def exact(size):
                    return net._recv_exact(client, size)
                def command(code, index=0, offset=0, length=0, payload=b""):
                    client.sendall(net.HEADER.pack(net.MAGIC, code, index, offset, length) + payload)
                command(net.CMD_PING)
                if exact(8) != b"ISVRokOK":
                    raise BridgeError("The PC self-test server did not answer its ping.")
                command(net.CMD_GET_NAME, length=64)
                if exact(64).rstrip(b"\x00").decode() != tile.name:
                    raise BridgeError("The PC self-test server returned the wrong tile name.")
                mount = ("\\" + tile.name + "\\Mount").encode()
                command(net.CMD_MOUNT, length=len(mount), payload=mount)
                if struct.unpack(">I", exact(4))[0] != 1:
                    raise BridgeError("The PC self-test server refused its synthetic mount.")
                command(net.CMD_GET_SIZE)
                sectors, sector_size = struct.unpack(">II", exact(8))
                if sectors <= 0 or sector_size != 2048:
                    raise BridgeError("The PC self-test server reported a bad disc size.")
                command(net.CMD_READ, offset=32 * 2048, length=2048)
                got = exact(2048)
                disc = tile.game().open()
                try:
                    expected = disc.read(32 * 2048, 2048)
                finally:
                    disc.close()
                if got != expected:
                    raise BridgeError("The PC self-test disc read did not match its synthetic data.")
        except OSError as exc:
            raise BridgeError("The PC self-test could not connect to its own loopback server.") from exc
        finally:
            server.stop()
    message = "PASS: loopback server started, accepted a synthetic client, mounted and read the disc, then stopped. No Xbox was used."
    log(message)
    return message

def default_cache():
    return Path(os.environ.get("LOCALAPPDATA", str(Path.home() / ".cache"))) / "OmniNetISO" / REVISION

def settings_path():
    return default_cache().parent / "settings.json"

def load_settings():
    try:
        data = json.loads(settings_path().read_text(encoding="utf-8"))
        return data if isinstance(data, dict) else {}
    except (OSError, ValueError):
        return {}

def save_settings(folder, console, user, sync):
    # Only non-secret preferences; a password is never passed or written.
    path = settings_path()
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_suffix(".tmp")
    temporary.write_text(json.dumps({"folder": folder, "console": console,
                                     "user": user, "sync": sync}), encoding="utf-8")
    os.replace(temporary, path)

def gui():
    import tkinter as tk
    from tkinter import filedialog, ttk
    root = tk.Tk()
    root.title("Omni NetISO " + VERSION)
    root.geometry("620x520")
    root.columnconfigure(1, weight=1)
    settings = load_settings()
    folder = tk.StringVar(value=settings.get("folder", ""))
    console = tk.StringVar(value=settings.get("console", ""))
    password = tk.StringVar()
    user = settings.get("user", DEFAULT_FTP_USER) or DEFAULT_FTP_USER
    status = tk.StringVar(value="Choose the folder that holds your Xbox 360 games.")
    found_text = tk.StringVar(value="Games found: 0")
    events = queue.Queue()
    server = [None]
    busy = [False]
    probing = [False]
    generation = [0]
    connected = [False]

    def log(message):
        events.put(("log", message))

    def remember():
        try:
            save_settings(folder.get().strip(), console.get().strip(), user, True)
        except OSError as exc:
            log("Could not save folder and IP: " + str(exc))

    def friendly(exc):
        if isinstance(exc, BridgeError):
            return str(exc)
        if isinstance(exc, ValueError):
            return str(exc)
        return "The bridge stopped; see the log below for the exact error."

    def choose():
        initial = folder.get().strip()
        path = filedialog.askdirectory(initialdir=initial if Path(initial).is_dir() else None)
        if path:
            folder.set(path)
            probe_games()

    def probe_games():
        raw = folder.get().strip()
        generation[0] += 1
        mine = generation[0]
        games_list.delete(0, "end")
        found_text.set("Games found: 0")
        remember()
        if not raw:
            status.set("Choose the folder that holds your Xbox 360 games.")
            return
        if not Path(raw).expanduser().is_dir():
            status.set("The game folder is gone; choose the folder that holds your games again.")
            return
        probing[0] = True
        start_button.configure(state="disabled")
        status.set("Looking for games in that folder...")
        def worker():
            try:
                tiles = list_games([raw], default_cache(), log)
                events.put(("scan_done", (mine, raw, [t.name for t in tiles])))
            except Exception as exc:
                events.put(("scan_error", (mine, raw, friendly(exc))))
        threading.Thread(target=worker, daemon=True).start()

    def start():
        if busy[0] or server[0] or probing[0]:
            return
        raw_folder = folder.get().strip()
        raw_console = console.get().strip()
        if not raw_folder or not raw_console:
            status.set("Choose the folder that holds your games and enter the Xbox private IP.")
            return
        if not Path(raw_folder).expanduser().is_dir():
            status.set("The game folder is gone; choose the folder that holds your games again.")
            return
        try:
            checked_console = lan_address(raw_console)
        except ValueError as exc:
            status.set(str(exc))
            return
        console.set(checked_console)
        remember()
        password_value = password.get() or DEFAULT_FTP_PASSWORD
        args = ([raw_folder], checked_console, user, password_value, default_cache())
        busy[0] = True
        start_button.configure(text="Starting...", state="disabled")
        status.set("Looking for games and contacting the Xbox...")
        def worker():
            try:
                events.put(("ready", start_bridge(*args, log, sync=True,
                    on_tiles=lambda names: events.put(("games", names)))))
            except Exception as exc:
                events.put(("error", friendly(exc)))
        threading.Thread(target=worker, daemon=True).start()

    def stop():
        if server[0]:
            server[0].stop()
            server[0] = None
        connected[0] = False
        busy[0] = False
        start_button.configure(text="Start", state="normal")
        status.set("Server stopped. Press Start to run it again.")

    def start_or_stop():
        if server[0]:
            stop()
        else:
            start()

    def watch_connection(elapsed=0):
        if not server[0]:
            return
        if getattr(server[0], "accepted_count", 0) > 0:
            if not connected[0]:
                connected[0] = True
                status.set("Xbox connected; keep this window open while you play.")
            root.after(2000, watch_connection, elapsed + 2)
            return
        if elapsed >= 15 and not connected[0]:
            status.set("No game has connected yet; if the Xbox times out, allow Python on Private networks in Windows Firewall and check the Xbox IP.")
        root.after(2000, watch_connection, elapsed + 2)

    ttk.Label(root, text="Games folder").grid(row=0, column=0, sticky="w", padx=12, pady=8)
    folder_entry = ttk.Entry(root, textvariable=folder)
    folder_entry.grid(row=0, column=1, sticky="ew", padx=5)
    ttk.Button(root, text="Browse", command=choose).grid(row=0, column=2, padx=12)
    ttk.Label(root, text="Xbox IP").grid(row=1, column=0, sticky="w", padx=12, pady=8)
    ttk.Entry(root, textvariable=console).grid(row=1, column=1, columnspan=2, sticky="ew", padx=12)
    ttk.Label(root, text="Xbox FTP password").grid(row=2, column=0, sticky="w", padx=12, pady=8)
    ttk.Entry(root, textvariable=password, show="*").grid(row=2, column=1, columnspan=2, sticky="ew", padx=12)
    ttk.Label(root, text="Leave the password empty for the default xboxftp.",
              foreground="#555555").grid(row=3, column=1, columnspan=2, sticky="w", padx=12)
    ttk.Label(root, textvariable=found_text).grid(row=4, column=0, columnspan=3, sticky="w", padx=12, pady=(10, 2))
    games_frame = ttk.Frame(root)
    games_frame.grid(row=5, column=0, columnspan=3, sticky="nsew", padx=12)
    games_frame.columnconfigure(0, weight=1)
    root.rowconfigure(5, weight=1)
    games_list = tk.Listbox(games_frame, height=8, activestyle="none")
    games_list.grid(row=0, column=0, sticky="nsew")
    games_scroll = ttk.Scrollbar(games_frame, orient="vertical", command=games_list.yview)
    games_scroll.grid(row=0, column=1, sticky="ns")
    games_list.configure(yscrollcommand=games_scroll.set)
    status_label = ttk.Label(root, textvariable=status, wraplength=580)
    status_label.grid(row=6, column=0, columnspan=3, sticky="w", padx=12, pady=8)
    start_button = ttk.Button(root, text="Start", command=start_or_stop)
    start_button.grid(row=7, column=1, sticky="ew", padx=12, pady=(0, 8))
    logbox = tk.Text(root, height=5, wrap="word", state="disabled")
    logbox.grid(row=8, column=0, columnspan=3, sticky="nsew", padx=12, pady=(0, 10))

    folder_entry.bind("<Return>", lambda event: probe_games())

    def pump():
        while True:
            try:
                event, value = events.get_nowait()
            except queue.Empty:
                break
            if event == "scan_done":
                mine, raw, names = value
                if mine != generation[0] or raw != folder.get().strip():
                    continue
                probing[0] = False
                if not server[0] and not busy[0]:
                    start_button.configure(state="normal")
                games_list.delete(0, "end")
                for name in names:
                    games_list.insert("end", name)
                found_text.set("Games found: %d" % len(names))
                if names:
                    if not server[0] and not busy[0]:
                        if console.get().strip():
                            status.set("Found %d game(s). Press Start." % len(names))
                        else:
                            status.set("Found %d game(s). Enter the Xbox IP and press Start." % len(names))
                else:
                    status.set("No Xbox 360 ISO files or game folders were found; pick the folder that holds your games.")
            elif event == "scan_error":
                mine, raw, message = value
                if mine != generation[0] or raw != folder.get().strip():
                    continue
                probing[0] = False
                if not server[0] and not busy[0]:
                    start_button.configure(state="normal")
                status.set(message)
                logbox.configure(state="normal")
                logbox.insert("end", message + "\n")
                logbox.configure(state="disabled")
            elif event == "games":
                games_list.delete(0, "end")
                for name in value:
                    games_list.insert("end", name)
                found_text.set("Games found: %d" % len(value))
            elif event == "ready":
                server[0] = value
                busy[0] = False
                probing[0] = False
                connected[0] = False
                start_button.configure(text="Stop", state="normal")
                status.set("Server is running; on the Xbox, open Omni360 and launch a game.")
                root.after(2000, watch_connection)
            elif event == "error":
                busy[0] = False
                start_button.configure(text="Start", state="normal")
                status.set(value)
                logbox.configure(state="normal")
                logbox.insert("end", value + "\n")
                logbox.configure(state="disabled")
            elif event == "log":
                logbox.configure(state="normal")
                logbox.insert("end", str(value) + "\n")
                logbox.see("end")
                logbox.configure(state="disabled")
        root.after(120, pump)

    def close():
        if busy[0] or probing[0]:
            status.set("Wait for the current check to finish before closing.")
            return
        if server[0]:
            server[0].stop()
        root.destroy()

    root.protocol("WM_DELETE_WINDOW", close)
    root.after(120, pump)
    if folder.get().strip():
        probe_games()
    elif console.get().strip():
        status.set("Choose the folder that holds your Xbox 360 games.")
    root.mainloop()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", action="version", version=VERSION)
    parser.add_argument("--root", action="append", help="game folder; repeat for multiple roots")
    parser.add_argument("--console", help="private LAN IPv4 address of your Xbox")
    parser.add_argument("--ftp-user", default=DEFAULT_FTP_USER)
    parser.add_argument("--serve-only", action="store_true", help="do not sync existing tiles")
    parser.add_argument("--self-test", action="store_true", help="test the server on loopback with no Xbox and exit")
    parser.add_argument("--netiso-source", help="app folder of the pinned upstream source (optional offline mode)")
    args = parser.parse_args()
    if args.self_test:
        try:
            self_test(args.netiso_source, print)
        except (BridgeError, ValueError, RuntimeError) as exc:
            print("FAIL: PC self-test failed: " + str(exc))
            sys.exit(1)
        return
    if not args.root and not args.console:
        gui()
        return
    if not args.root or not args.console:
        parser.error("--root and --console are both required")
    password = ""
    if not args.serve_only:
        password = getpass.getpass("Omni360 FTP password (default xboxftp): ") or DEFAULT_FTP_PASSWORD
    try:
        server = start_bridge(args.root, args.console, args.ftp_user, password, default_cache(),
                              print, sync=not args.serve_only, source=args.netiso_source)
    except (BridgeError, ValueError, RuntimeError) as exc:
        print("ERROR: " + str(exc))
        sys.exit(1)
    try:
        threading.Event().wait()
    except KeyboardInterrupt:
        server.stop()

if __name__ == "__main__":
    main()
