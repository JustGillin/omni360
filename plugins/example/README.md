# Example plugin (SDK sample)

`ExamplePlugin.h` is a minimal Omni360 source plugin. It registers in the
compile-time registry, claims exactly one sample folder
(`Hdd1:\ExamplePlugin\Demo`, case-insensitive), and always returns `BlockLaunch`
with a clear message. It never launches a program and does not read or write
files. It is safe to leave enabled.

## Add a third-party plugin in three steps

1. Copy your header into `plugins/` (this example is already at
   `plugins/example/ExamplePlugin.h`).
2. Register it in `plugins/PluginRegistry.h`:
   - Add it to the `BuiltinPlugin` enum:
     `enum BuiltinPlugin { PluginNetIso, PluginDiagnostics, PluginExample, YourPlugin, BuiltinPluginCount };`
   - Add one `PluginDescriptor` row to `BuiltInPlugins()`:
     ```cpp
     { PluginSdkVersion, sizeof(PluginDescriptor), "yourplugin", "Your plugin",
       "One line shown in Settings > Plugins.", "plugin-yourplugin: ", false,
       ClaimsYourFolder, YourProvider, YourDiagnostic, NetworkNone, 0 }
     ```
     Use `NetworkNone, 0` for a local plugin. For a network provider use
     `NetworkNetIso, "NetISO"`-style identity, `ClaimsFolder` and a matching
     `LaunchProvider.networkIdentity`.
3. Rebuild with Visual Studio 2010 + the authorized Xbox 360 XDK (see
   `COMPILING.md` and `docs/plugins.md`). Run the host tests without an Xbox:
   ```sh
   g++ -std=c++98 -Wall -Wextra -Werror -pedantic plugins/tests/launch_provider_test.cpp -o launch_provider_test
   g++ -std=c++98 -Wall -Wextra -Werror -pedantic plugins/tests/plugin_host_test.cpp -o plugin_host_test
   ./launch_provider_test && ./plugin_host_test
   ```

## What it proves

- The descriptor passes `ValidDescriptor` and appears in Settings > Plugins,
  off by default. `Run test` runs `CheckExample` and returns PASS.
- Selecting a game whose folder is `Hdd1:\ExamplePlugin\Demo` is blocked with
  the provider's message; the host logs one line and does not start anything.
- A real provider would check its own files in `PrepareExample` and return
  `Decide(LaunchDefaultXex, 0)` only when its tile is valid; the host still owns
  `default.xex` construction and launch. Never return an executable path from a
  provider.
