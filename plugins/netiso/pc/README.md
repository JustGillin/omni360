# Omni NetISO 0.3.0-preview

**PC bridge preview; not a complete console release.** A private LAN utility for making your own Xbox 360 ISO images and extracted game folders appear in Omni360 as existing NetISO launcher tiles. The full game stays on the PC, NAS-mounted drive or server. It reuses the existing NetISO Manager launcher and streaming protocol rather than reimplementing the disc driver.

## Windows quick start

1. Install Python 3.10+ from [python.org](https://www.python.org/downloads/windows/) with tkinter (the normal Windows installer includes it).
2. Save [OmniNetISO.py](OmniNetISO.py) and [START-OMNI-NETISO.cmd](START-OMNI-NETISO.cmd) into the same folder, then double-click the CMD. The GUI also starts by opening the Python script with Python.
3. Click **Browse** and pick the folder that holds your personally owned game backups (a local disk or mapped NAS drive). The bridge scans only that folder, including its subfolders, and lists the games it found.
4. Enter your Xbox's private IPv4 address once, for example `192.168.1.50`. The folder and IP are remembered between runs; the password is never saved.
5. Leave **Xbox FTP password** empty for the default `xboxftp`, or type the password set in Omni360 Settings. Press **Start**.
6. The bridge checks that the folder exists and that the Xbox address is a private LAN IPv4 address. On first use it downloads the independently maintained NetISO Manager source modules and existing launcher from a pinned GitHub revision, verifying each file before use. It sends only the small launcher and configuration for each title to `Hdd1:\NetISO`. In Omni360, add `Hdd1:\NetISO` as a library scan folder and rescan. Keep the bridge open while playing (the single button changes to **Stop**).

The window has only these fields: **Games folder** (with **Browse**), **Xbox IP**, **Xbox FTP password**, the list of games found, one status line, and one **Start** / **Stop** button. It shows a plain sentence with the next step when something is wrong: the saved folder is gone, the address is not private, the Xbox does not answer, the FTP connection or login is refused, port 4323 is busy, the NetISO files cannot be downloaded, or no game has connected yet (which usually means Windows Firewall on the PC needs Python allowed on Private networks).

You must **already have a compatible, working NetISO console driver configured to the PC's IP**. The bridge displays the PC address to use. Refer to the separate [NetISO Manager project](https://github.com/HB-Agadir/NetISO-Manager) for its driver requirements and documentation. Do not install its plugin blindly on a new softmod or overwrite existing DashLaunch slots. This bridge does not install or redistribute the driver, write `launch.ini`, touch Aurora's database, or change firewall settings. If Windows asks about firewall access, use only the private network, not public networks; do not forward port 4323 on your router. FTP sends its password unencrypted, so use your trusted LAN only.

## Check this PC first (no Xbox needed)

Double-click **TEST-OMNI-NETISO.cmd**, or run:

```sh
python OmniNetISO.py --self-test
```

It starts the same restricted server on `127.0.0.1` with a temporary synthetic game (metadata only, not a playable title), connects a synthetic client, mounts and reads a sector, stops the server, and prints a `PASS:` line or `FAIL:` with one plain sentence. It needs no Xbox, changes no firewall rule and leaves no files behind. On first use it downloads the pinned NetISO Manager files with hash checks. Use `--netiso-source <app folder>` to run offline from an existing pinned copy.

For a first hardware test, try it with a **single known-good, owned game** and a separately established working NetISO configuration. Omni360's NetISO provider only lets the existing tile launcher start; it does not mount the disc itself. No NetISO hardware test has been run for this preview yet.

## BadAvatar / XeUnshackle: what is known and what is not

- **Known from upstream documentation:** [NetISO Manager](https://github.com/HB-Agadir/NetISO-Manager) says it is for an RGH or JTAG console with DashLaunch and Aurora 0.7b, and lists the cOz `NetISO.xex` 1.0 plugin as a requirement. Its only reported test is one Trinity console on dashboard 17559 with Aurora 0.7b.2. Its launcher acts only on version 1.0 of that plugin.
- **Known about XeUnshackle:** [XeUnshackle](https://github.com/Byrom90/XeUnshackle) applies the same hypervisor and kernel patch set that RGH/JTAG NAND images use and loads DashLaunch from memory. It supports `launch.ini` plugin slots, and ABadAvatar is only an automatic entry point for BadUpdate.
- **Also listed by a community wiki:** the ConsoleMods wiki page for cOz's NetISO lists DashLaunch with RGH/JTAG **or XeUnshackle** as its requirement, and warns that the plugin may conflict with other plugins such as `xbdm.xex` and that some games fail to load.
- **Not verified:** NetISO Manager's own launcher and server have no published test on BadUpdate, ABadAvatar or XeUnshackle. No console test of NetISO with Omni360 has been run yet. Do not treat the wiki list as proof for this launcher.
- **What must be tested on the console:** that the NetISO 1.0 plugin loads in a free DashLaunch plugin slot, that a stamped tile mounts a disc and plays with live reads from the PC, that the Guide button still returns to the dashboard, and that a local game still starts. Do not install DashLaunch or any plugin into the NAND on a BadUpdate/XeUnshackle console; it can brick a retail NAND. This bridge never installs drivers or edits `launch.ini`. Keep a known-good dashboard and a backup of console settings before testing.

## Headless Linux/Windows server

```sh
python OmniNetISO.py --root "/path/to/games" --console 192.168.1.50
```

Repeat `--root` for multiple folders. The program asks for the FTP password without displaying or saving it. Pass `--ftp-user` if yours differs. An existing pinned NetISO Manager source `app` folder can be supplied as `--netiso-source` for offline dependency setup. Serve-only mode skips tile verification; only use it with an unchanged catalog whose launchers were already successfully synced.

## Scope and validation

- Supports ISO and extracted-disc folders initially, not XBLA/GOD network mounting.
- Binds the server to the local interface used to reach the selected Xbox and accepts connections from that IP only.
- Never deletes existing folders or overwrites an existing launcher. Conflicting files are skipped; stale tiles remain on the Xbox and do not launch games not served by the current catalog. A partial verified temporary launcher can resume on the next sync. Invalid or ambiguous folders require manual review.
- Reads game data on the PC as the console requests it; not remote video streaming. No independent native NAS/SMB driver on the Xbox.
- 14 desktop tests: 12 bridge tests (including checks that saved preferences never contain a password and that FTP failures give plain messages) and 2 protocol integration tests that run when `NETISO_TEST_SOURCE` points at the pinned upstream `app` folder (scan/stamp/sync/serve, and the loopback self-test). The integration tests use real pinned upstream modules, synthetic game metadata, stamped XEX generation, simulated Omni360 FTP, and a real localhost NetISO mount and disc read. The Windows GUI was smoke-tested with a synthetic game folder; **Start** was not pressed and no physical Xbox has been tested. Do not treat the synthetic XEX as a playable title.

Run the desktop tests with `python -m unittest -v test_bridge` from this folder. For the protocol integration test, set the environment variable `NETISO_TEST_SOURCE` to the pinned upstream source app folder. The dependency revision and file hashes are recorded in the Python source. The source remains AGPL-3.0; upstream NetISO Manager remains GPL-3.0.
