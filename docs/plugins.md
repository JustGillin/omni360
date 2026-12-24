# Plugins (preview)

Omni360 has a source-level plugin host and a Settings → Plugins page. Plugins are compiled-in C++ code registered at build time. This is not a runtime plugin loader, a native XEX ABI or a sandbox: only trusted source reviewed and built with the app is included.

## What you see

Settings → Plugins lists three built-in entries, each with a check box. All are off by default, including on fresh settings:

- **Network games (NetISO)** lets Omni360 launch existing NetISO launcher tiles that live directly under `Hdd1:\NetISO`.
- **SDK diagnostics** turns on **Run test** for a read-only SDK check. It writes no files and loads no kernel code.
- **Example plugin (SDK sample)** claims one sample folder (`Hdd1:\ExamplePlugin\Demo`) and refuses to launch anything, so it is safe to leave enabled.

The switches are saved in `settings.txt` as `plugin-netiso:`, `plugin-diagnostics:` and `plugin-example:` (`yes` or `off`) and are read again at startup. Turning a plugin on or off rewrites only that line; other lines in `settings.txt` are kept as they are.

## SDK v2

`plugins/sdk/PluginHost.h` and `plugins/sdk/LaunchProvider.h` are C++98 headers. `plugins/PluginRegistry.h` lists the built-in descriptors and is included by `src/main.cpp` and `src/Launch.cpp`.

A descriptor carries a version, size, unique id, name and description, a `settings.txt` key, default-enable state, optional `claims`/provider callbacks, an optional synchronous diagnostic, and an explicit network identity (`NetworkNone` for local plugins, `NetworkNetIso` for the NetISO provider). The `LaunchProvider` must agree with its descriptor's network identity.

The host owns launching:

- `claims` is cheap and runs even when the plugin is off, so a disabled plugin still reserves its folder.
- A disabled plugin never runs its provider and is never probed.
- When enabled, the provider either falls through, blocks with a plain message, or asks the host to start the tile's `default.xex`. Providers never supply an executable path.
- Conflicts and identity mismatches block.
- Optional network reachability comes from a host callback. The callback reads a cached answer, so the UI and launch path never wait on the network.
- Managed folders are checked at the library, Files, Home, Store play path and app launches, so disabling NetISO also blocks a tile started from Files or an app shortcut.

To add a plugin, copy a header under `plugins/`, add one row in `plugins/PluginRegistry.h` and rebuild. See [the example plugin README](../plugins/example/README.md).

## NetISO adapter

`plugins/netiso/NetIsoLaunchProvider.h` does not mount or stream a disc, install anything, or change anything by itself. It only recognises existing launcher tiles made by [NetISO Manager](https://github.com/HB-Agadir/NetISO-Manager) and lets Omni360 start the tile's own launcher:

- Only a direct child folder of `Hdd1:\NetISO` that contains both `netiso.cfg` and `default.xex` is accepted. The root itself, deeper folders and ordinary games are not claimed.
- With the plugin off, selecting a tile shows a plain blocked message and starts nothing.
- A tile missing `netiso.cfg`, or a malformed tile folder, is blocked with a message written to the log.
- Omni360 never installs or edits the NetISO driver, `launch.ini`, DashLaunch slots or Aurora's database.
- Network tiles are left out of Storage totals and the Storage page's removal list. When the library has both a local copy and a network tile of the same release (or the same title ID with no media/disc ID), the local copy wins.
- Optional offline check: put `netiso-pc: <PC private IPv4>` on its own line in `settings.txt`. A low-priority worker checks TCP port 4323 every few seconds. When the PC does not answer, the tile's name shows `(NetISO offline)` and launching it is blocked with a plain message before any file check. With no line, the tile is treated as online and the launcher shows its own message after launch.
- NetISO itself needs a separately installed, working driver and PC server. RGH/JTAG is the documented setup; BadAvatar/XeUnshackle is not verified. Keep an independent working dashboard and back up console settings before testing.

## PC bridge

`plugins/netiso/pc/` holds an optional Python/Tkinter helper that makes launcher tiles for your own backups and serves them on the private LAN. It reuses pinned NetISO Manager modules and has a loopback self-test and desktop tests. See [the PC bridge README](../plugins/netiso/pc/README.md). It is a PC tool, not part of the XEX.

## Files

- `plugins/sdk/PluginHost.h`, `plugins/sdk/LaunchProvider.h`: SDK v2 headers and contract.
- `plugins/PluginRegistry.h`: built-in descriptor table and settings load/save helpers.
- `plugins/netiso/NetIsoLaunchProvider.h`: NetISO tile adapter.
- `plugins/diagnostics/DiagnosticsPlugin.h`: SDK diagnostics check.
- `plugins/example/`: minimal example plugin.
- `plugins/tests/`: host-side tests (`launch_provider_test.cpp`, `plugin_host_test.cpp`).
- `plugins/netiso/pc/`: PC tile bridge, its tests and README.
- `src/Launch.cpp`, `src/Launch.h`: provider preflight and NetISO probe.
- `src/main.cpp`: Settings → Plugins page, toggle persistence, offline label, Storage exclusion, local-copy preference and launch guards.

## Test on a PC (no Xbox needed)

From the repository root, with g++ (C++98):

```sh
g++ -std=c++98 -Wall -Wextra -Werror -pedantic plugins/tests/launch_provider_test.cpp -o launch_provider_test
g++ -std=c++98 -Wall -Wextra -Werror -pedantic plugins/tests/plugin_host_test.cpp -o plugin_host_test
./launch_provider_test && ./plugin_host_test
```

With MSVC, for example in a Developer Command Prompt:

```bat
cl /nologo /W4 /EHsc plugins\tests\launch_provider_test.cpp
launch_provider_test.exe
cl /nologo /W4 /EHsc plugins\tests\plugin_host_test.cpp
plugin_host_test.exe
```

PC bridge tests:

```sh
cd plugins/netiso/pc
python -m py_compile OmniNetISO.py test_bridge.py
python -m unittest -v test_bridge
python OmniNetISO.py --self-test
```

On 2026-12-24 the host tests passed with MSVC 19.44 (`Launch provider tests passed`, `Plugin host and diagnostic tests passed`). The 14 desktop bridge tests passed with Python 3.12 (`test_bridge`: 12 pass and 2 integration tests skipped without a source folder; 14/14 with `NETISO_TEST_SOURCE` set to the pinned NetISO Manager folder), and the loopback self-test passed with the pinned download and with `--netiso-source`.

## Hardware and build status

Tested on a real Xbox 360 on 2026-12-24, on an earlier build of this work (not this branch):

- The dashboard started.
- Settings → Plugins showed the **Network games (NetISO)** toggle.
- The toggle could be switched on and off.

Not tested yet:

- Starting a NetISO tile from the library, the disabled-plugin block on a tile, and the `(NetISO offline)` label and block.
- SDK diagnostics (`Run test`), the Example plugin, toggle persistence after exit and relaunch, and a local game launch.
- Storage totals and removal exclusion, local-copy preference, server-off behavior, and the PC bridge against a console.
- NetISO driver setup on the console.

No XEX was built from this branch. The PC used for this work has no Visual Studio 2010 and no Xbox 360 XDK, so this is source only. Build with Visual Studio 2010 and the authorized Xbox 360 XDK as described in [COMPILING.md](../COMPILING.md).
