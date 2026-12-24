// SPDX-License-Identifier: AGPL-3.0-only
// Compile-time registry. Adding a trusted source plugin means registering
// one descriptor here; the Settings UI iterates this metadata automatically.
#ifndef OMNI_PLUGIN_REGISTRY_H
#define OMNI_PLUGIN_REGISTRY_H
#include "sdk/PluginHost.h"
#include "netiso/NetIsoLaunchProvider.h"
#include "diagnostics/DiagnosticsPlugin.h"
#include "example/ExamplePlugin.h"

namespace OmniPlugins
{
enum BuiltinPlugin { PluginNetIso, PluginDiagnostics, PluginExample, BuiltinPluginCount };

inline const PluginDescriptor *BuiltInPlugins()
{
    static const PluginDescriptor descriptors[BuiltinPluginCount] = {
        { PluginSdkVersion, sizeof(PluginDescriptor), "netiso", "Network games (NetISO)",
          "Launch existing network tiles. Requires a working NetISO driver and PC server.",
          "plugin-netiso: ", false, ClaimsNetIso, NetIsoProvider, 0, NetworkNetIso, "NetISO" },
        { PluginSdkVersion, sizeof(PluginDescriptor), "diagnostics", "SDK diagnostics",
          "Run a safe SDK check. Does not write files or load kernel modules.",
          "plugin-diagnostics: ", false, 0, 0, CheckSdk, NetworkNone, 0 },
        { PluginSdkVersion, sizeof(PluginDescriptor), "example", "Example plugin (SDK sample)",
          "Claims one sample folder and launches nothing. Safe to leave enabled.",
          "plugin-example: ", false, ClaimsExample, ExampleProvider, CheckExample, NetworkNone, 0 }
    };
    return descriptors;
}

struct PluginState
{
    bool enabled[BuiltinPluginCount];
    PluginState()
    {
        const PluginDescriptor *d = BuiltInPlugins();
        for (int i = 0; i < BuiltinPluginCount; ++i)
            enabled[i] = ValidDescriptor(d[i]) && d[i].enabledByDefault;
    }
};

inline bool SetEnabled(PluginState &state, int index, const char *value)
{
    if (index < 0 || index >= BuiltinPluginCount) return false;
    const PluginDescriptor &d = BuiltInPlugins()[index];
    if (!ValidDescriptor(d)) return false;
    state.enabled[index] = ReadEnabledSetting(d, value);
    return true;
}

// Persistence callbacks so the host's settings.txt code and the tests use the
// same read/write rules. LoadPluginSettings is called at startup and after a
// toggle, so the enable state survives a relaunch.
typedef bool (*ReadPluginSetting)(const char *key, char *out, size_t outSize);
typedef bool (*WritePluginSetting)(const char *key, const char *value);

inline void LoadPluginSettings(PluginState &state, ReadPluginSetting read)
{
    const PluginDescriptor *d = BuiltInPlugins();
    for (int i = 0; i < BuiltinPluginCount; ++i)
    {
        // An invalid descriptor never reads settings or becomes enabled.
        if (!ValidDescriptor(d[i]))
        {
            state.enabled[i] = false;
            continue;
        }
        char value[32];
        value[0] = '\0';
        if (read) read(d[i].settingKey, value, sizeof(value));
        value[sizeof(value) - 1] = '\0';
        SetEnabled(state, i, value);
    }
}

// Saves the state's current switch for one plugin as "yes" or "off" (an
// unknown existing value reads as disabled, so writing "off" is explicit).
inline bool SavePluginEnabled(int index, const PluginState &state, WritePluginSetting write)
{
    if (index < 0 || index >= BuiltinPluginCount || !write) return false;
    const PluginDescriptor &d = BuiltInPlugins()[index];
    if (!ValidDescriptor(d)) return false;
    return write(d.settingKey, state.enabled[index] ? "yes" : "off");
}

inline LaunchPlan ResolveBuiltInLaunch(const Request &request, const Services &services,
                                     const PluginState &state)
{
    return ResolveManagedLaunch(request, services, BuiltInPlugins(), state.enabled, BuiltinPluginCount);
}
}
#endif
