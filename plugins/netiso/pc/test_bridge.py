# SPDX-License-Identifier: AGPL-3.0-only
"""PC bridge tests: fake Omni FTP plus optional real pinned NetISO integration."""
import ftplib
import io
import os
from pathlib import Path
import socket
import struct
import tempfile
import unittest
import OmniNetISO
from OmniNetISO import ROOT, git_blob_hash, lan_address, valid_tile_name, sync_tiles
from OmniNetISO import prepare_dependencies, select_tiles, restricted_server
from unittest import mock

class FakeFTP:
    def __init__(self):
        self.folders = {"/Hdd1"}
        self.files = {}
        self.current = "/Hdd1"
        self.writes = []
    def cwd(self, path):
        if path not in self.folders:
            raise ftplib.error_perm("550 folder missing")
        self.current = path
    def retrlines(self, command, callback):
        assert command == "LIST"
        parent = self.current + "/"
        for path in sorted(self.folders | set(self.files)):
            if path.startswith(parent) and "/" not in path[len(parent):]:
                callback(("%s 1 xbox xbox 42 Dec 22 00:00 " %
                          ("drwxr-xr-x" if path in self.folders else "-rw-r--r--")) + path[len(parent):])
    def mkd(self, path):
        assert path not in self.folders and path not in self.files
        self.folders.add(path)
    def storbinary(self, command, source):
        path = command.removeprefix("STOR ")
        assert path not in self.files, "Must not overwrite a file"
        self.writes.append(path)
        self.files[path] = source.read()
    def retrbinary(self, command, callback):
        callback(self.files[command.removeprefix("RETR ")])
    def rename(self, old, new):
        assert new not in self.files
        self.files[new] = self.files.pop(old)

class BridgeTests(unittest.TestCase):
    def test_private_address(self):
        self.assertEqual(lan_address("192.168.1.42"), "192.168.1.42")
        for address in ("8.8.8.8", "127.0.0.1", "0.0.0.0", "::1"):
            with self.assertRaises(ValueError):
                lan_address(address)
        with self.assertRaises(ValueError) as ctx:
            lan_address("8.8.8.8")
        self.assertIn("private home network", str(ctx.exception))
    def test_missing_folder_has_plain_message(self):
        with tempfile.TemporaryDirectory() as directory:
            missing = str(Path(directory) / "gone")
            with self.assertRaises(OmniNetISO.BridgeError) as ctx:
                OmniNetISO.list_games([missing], directory, print)
            self.assertIn("gone", str(ctx.exception))
    def test_ftp_failures_have_plain_messages(self):
        def attempt(connect_error, login_error):
            class FakeFTP:
                def __init__(self, timeout=10):
                    pass
                def connect(self, host, port):
                    if connect_error is not None:
                        raise connect_error
                def login(self, user, password):
                    if login_error is not None:
                        raise login_error
                def set_pasv(self, value):
                    pass
                def close(self):
                    pass
                def quit(self):
                    pass
            with mock.patch.object(OmniNetISO.ftplib, "FTP", FakeFTP):
                try:
                    OmniNetISO.open_ftp("192.168.1.42", "xboxftp", "xboxftp")
                    return None
                except OmniNetISO.BridgeError as exc:
                    return str(exc)
        self.assertIn("did not answer", attempt(socket.timeout("timed out"), None))
        self.assertIn("refused the FTP connection", attempt(ConnectionRefusedError(), None))
        self.assertIn("refused the FTP login",
                      attempt(None, ftplib.error_perm("530 Login incorrect")))
        self.assertIn("cannot reach", attempt(OSError("no route"), None))
        self.assertIsNone(attempt(None, None))
    def test_settings_never_store_password(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "settings.json"
            with mock.patch.object(OmniNetISO, "settings_path", return_value=path):
                OmniNetISO.save_settings("D:\\Games", "192.168.1.42", "xboxftp", True)
                loaded = OmniNetISO.load_settings()
            self.assertEqual(loaded, {"folder": "D:\\Games", "console": "192.168.1.42",
                                      "user": "xboxftp", "sync": True})
            self.assertNotIn("password", path.read_text(encoding="utf-8").lower())
    def test_safe_names(self):
        self.assertTrue(valid_tile_name("Example (Disc 2)"))
        for name in ("../Game", "a/b", "a\\b", ".", "..", "", "a\nb", "a.", "a*"):
            self.assertFalse(valid_tile_name(name))
    def test_create_verify_and_repeat(self):
        ftp = FakeFTP()
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        self.assertEqual(sync_tiles(ftp, [("Example", files)], print), {"Example"})
        self.assertEqual(ftp.files[ROOT + "/Example/default.xex"], files["default.xex"])
        self.assertNotIn(ROOT + "/Example/launcher.tmp", ftp.files)
        self.assertEqual(len(ftp.writes), 2)
        self.assertEqual(sync_tiles(ftp, [("Example", files)], print), {"Example"})
        self.assertEqual(len(ftp.writes), 2)
    def test_conflict_never_replaced(self):
        ftp = FakeFTP()
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        sync_tiles(ftp, [("Example", files)], print)
        conflict = {"default.xex": b"XEX2diff", "netiso.cfg": b"Example\r\n"}
        self.assertEqual(sync_tiles(ftp, [("Example", conflict)], print), set())
        self.assertEqual(ftp.files[ROOT + "/Example/default.xex"], files["default.xex"])
        self.assertEqual(len(ftp.writes), 2)
    def test_stale_left_untouched(self):
        ftp = FakeFTP()
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        sync_tiles(ftp, [("Example", files)], print)
        self.assertEqual(sync_tiles(ftp, [], print), set())
        self.assertIn(ROOT + "/Example/default.xex", ftp.files)
    def test_resume_verified_temp(self):
        ftp = FakeFTP()
        ftp.folders.update({ROOT, ROOT + "/Example"})
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        ftp.files[ROOT + "/Example/netiso.cfg"] = files["netiso.cfg"]
        ftp.files[ROOT + "/Example/launcher.tmp"] = files["default.xex"]
        self.assertEqual(sync_tiles(ftp, [("Example", files)], print), {"Example"})
        self.assertIn(ROOT + "/Example/default.xex", ftp.files)
        self.assertEqual(len(ftp.writes), 0)
    def test_preflight_rejects_duplicate_before_writes(self):
        ftp = FakeFTP()
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        with self.assertRaises(ValueError):
            sync_tiles(ftp, [("Example", files), ("example", files)], print)
        self.assertEqual(len(ftp.writes), 0)
        self.assertNotIn(ROOT, ftp.folders)
    def test_unrelated_folder_is_untouched(self):
        ftp = FakeFTP()
        ftp.folders.update({ROOT, ROOT + "/Example", ROOT + "/Example/assets"})
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        self.assertEqual(sync_tiles(ftp, [("Example", files)], print), set())
        self.assertEqual(len(ftp.writes), 0)
    def test_empty_folder_is_untouched(self):
        ftp = FakeFTP()
        ftp.folders.update({ROOT, ROOT + "/Example"})
        files = {"default.xex": b"XEX2data", "netiso.cfg": b"Example\r\n"}
        self.assertEqual(sync_tiles(ftp, [("Example", files)], print), set())
        self.assertEqual(len(ftp.writes), 0)

@unittest.skipUnless(os.environ.get("NETISO_TEST_SOURCE"), "set NETISO_TEST_SOURCE for real protocol test")
class IntegrationTests(unittest.TestCase):
    def test_scan_stamp_sync_and_serve(self):
        iso, net, stub = prepare_dependencies(os.environ["NETISO_TEST_SOURCE"], print, False)
        with tempfile.TemporaryDirectory() as directory:
            game = Path(directory) / "Synthetic Demo"
            game.mkdir()
            # Synthetic XEX metadata only, never a real executable/game.
            xex = bytearray(64)
            xex[:4] = b"XEX2"
            struct.pack_into(">III", xex, 0x14, 1, iso.XEX_EXECUTION_INFO, 0x20)
            struct.pack_into(">IIIIBBBB", xex, 0x20, 0x12345678, 0, 0, 0x1234ABCD, 0, 0, 1, 1)
            (game / "default.xex").write_bytes(xex)
            (game / "data.bin").write_bytes(b"synthetic data")
            tiles = select_tiles(iso, [directory], print)
            self.assertEqual(len(tiles), 1)
            t = tiles[0]
            files = iso.tile_files(stub, t, "PC not reachable", 0)
            self.assertEqual(files["default.xex"][:4], b"XEX2")
            ftp = FakeFTP()
            self.assertEqual(sync_tiles(ftp, [(t.name, files)], print), {t.name})
            server = restricted_server(net, "127.0.0.1", "127.0.0.1", print)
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
                    self.assertEqual(exact(8), b"ISVRokOK")
                    command(net.CMD_GET_NAME, length=64)
                    self.assertEqual(exact(64).rstrip(b"\0").decode(), t.name)
                    mount = ("\\" + t.name + "\\Mount").encode()
                    command(net.CMD_MOUNT, length=len(mount), payload=mount)
                    self.assertEqual(struct.unpack(">I", exact(4))[0], 1)
                    command(net.CMD_GET_SIZE)
                    sectors, sector_size = struct.unpack(">II", exact(8))
                    self.assertGreater(sectors, 0)
                    self.assertEqual(sector_size, 2048)
                    command(net.CMD_READ, offset=32 * 2048, length=2048)
                    disc = t.game().open()
                    try:
                        self.assertEqual(exact(2048), disc.read(32 * 2048, 2048))
                    finally:
                        disc.close()
            finally:
                server.stop()
    def test_loopback_self_test(self):
        message = OmniNetISO.self_test(os.environ["NETISO_TEST_SOURCE"], lambda text: None)
        self.assertTrue(message.startswith("PASS:"))

if __name__ == "__main__":
    unittest.main()
