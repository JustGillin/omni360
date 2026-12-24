# Omni plugin SDK v2 (experimental)

This is a compile-time, C++98, trusted source SDK, not a runtime plugin loader
or ABI for third-party XEXs. See `PluginHost.h` and `LaunchProvider.h`.
A plugin defines a `PluginDescriptor` with version, sizeof, unique id, display
strings, unique settings key (including `": "`), default enable state, optional
paired claims/provider functions, optional synchronous diagnostic callback, and
an explicit network identity. Register it in `../PluginRegistry.h` and add to
`BuiltinPlugin`. Metadata drives Settings > Plugins. Plugins are default
disabled; the `yes`/`off` switch persists in `settings.txt` and is reloaded at
startup by `LoadPluginSettings`/`SavePluginEnabled`.

## Launch provider contract (v2)

- `claims` is pure and cheap; it runs even while a provider is disabled so a
  disabled plugin still reserves its folders. `prepare` is not invoked while
  disabled and a disabled network provider is never probed.
- `LaunchProvider` and `PluginDescriptor` both carry `networkIdentity`
  (`NetworkNone`, `NetworkNetIso`) and must agree; a mismatch blocks with
  "incompatible network-provider identity". Network descriptors also carry a
  static `networkName` (for example `"NetISO"`).
- `Services.networkReachable` is optional. When a network provider is enabled
  and the callback returns false, the host returns `BlockLaunch` with
  `offline = true` and a plain offline message before any local file read. The
  callback is NULL when unknown (treated as online).
- Block on conflicts or incompatible providers; fall through only when
  unclaimed. The host owns `default.xex` construction and launch; providers
  cannot supply executable paths.
- `PreferLocalNetworkCopy` encodes the library rule: when a local copy and a
  network tile are the same release (title ID, media ID, disc number), the
  local copy always wins.
- `IsNetworkPlugin`, `NetworkIdentityForFolder` and `NetworkManagedFolder` let
  the library show offline state and keep network tiles out of local storage
  totals and removal accounting.
- Diagnostic results contain a bool and static message and run only when the
  plugin is enabled.

See `../example/ExamplePlugin.h` and `../example/README.md` for a minimal plugin
and the three-step add procedure; `../netiso/NetIsoLaunchProvider.h` for the
launcher adapter; `../diagnostics/DiagnosticsPlugin.h` for a read-only
diagnostic. Do not load native binaries from untrusted manifests. Native code
must be reviewed and rebuilt with the authorized Xbox 360 toolchain. See
`docs/plugins.md` for the Settings > Plugins page, the NetISO adapter, tests and
the current hardware status.
