// SPDX-License-Identifier: AGPL-3.0-only
// Source-level extension SDK v2: metadata, enable policy, network identity,
// launch and diagnostics. Descriptors and callbacks are compiled-in trusted
// code, not a loadable XEX ABI.
#ifndef OMNI_PLUGIN_HOST_H
#define OMNI_PLUGIN_HOST_H
#include "LaunchProvider.h"

namespace OmniPlugins
{
enum { PluginSdkVersion = 2 };

typedef bool (*ClaimsFolder)(const Request &);
typedef LaunchProvider (*ProviderFactory)();

struct DiagnosticResult
{
    bool passed;
    const char *message; // static text, consumed synchronously by the host
};
typedef DiagnosticResult (*DiagnosticAction)();

struct PluginDescriptor
{
    unsigned version;
    size_t size;
    const char *id;
    const char *name;
    const char *description;
    const char *settingKey;
    bool enabledByDefault;
    ClaimsFolder claims;
    ProviderFactory launchProvider;
    DiagnosticAction diagnostic;
    unsigned networkIdentity; // NetworkIdentity: NetworkNone for local plugins
    const char *networkName;  // static display name, required for network plugins
};

inline bool ValidDescriptor(const PluginDescriptor &d)
{
    if (!(d.version == PluginSdkVersion && d.size == sizeof(PluginDescriptor) &&
          d.id && *d.id && d.name && *d.name && d.settingKey && *d.settingKey &&
          ValidNetworkIdentity(d.networkIdentity) &&
          (d.networkIdentity == NetworkNone || (d.networkName && *d.networkName))))
        return false;
    if (d.networkIdentity != NetworkNone && (!d.claims || !d.launchProvider))
        return false;
    return ((d.claims && d.launchProvider) || (!d.claims && !d.launchProvider)) &&
           (d.launchProvider || d.diagnostic);
}

inline bool ReadEnabledSetting(const PluginDescriptor &d, const char *value)
{
    if (!ValidDescriptor(d)) return false;
    if (!value || !*value) return d.enabledByDefault;
    return strcmp(value, "yes") == 0 || strcmp(value, "on") == 0 || strcmp(value, "1") == 0;
}

inline LaunchPlan EmptyPlan()
{
    LaunchPlan p;
    memset(&p, 0, sizeof(p));
    p.action = NotHandled;
    return p;
}

inline LaunchPlan BlockedPlan(const char *provider, const char *reason)
{
    LaunchPlan p = EmptyPlan();
    p.action = BlockLaunch;
    p.provider = provider;
    p.reason = reason;
    return p;
}

inline LaunchPlan OfflinePlan(const char *provider, const char *reason)
{
    LaunchPlan p = BlockedPlan(provider, reason);
    p.offline = true;
    return p;
}

inline LaunchPlan WithNetworkIdentity(LaunchPlan plan, const PluginDescriptor &d)
{
    plan.networkIdentity = d.networkIdentity;
    return plan;
}

// Disabled providers still reserve their own folders: otherwise a normal
// executable fallback would silently run the very plugin that was disabled.
// No provider prepare callback is invoked for a disabled plugin, and no
// network probe is made for it. A reachable network check runs before the
// provider touches local tile files; when offline, the launch is blocked with
// a clear message and offline=true, and nothing is launched.
inline LaunchPlan ResolveManagedLaunch(const Request &request, const Services &services,
                                      const PluginDescriptor *plugins, const bool *enabled, size_t count)
{
    if (!plugins || !enabled || !request.folder) return EmptyPlan();
    size_t selected = count;
    for (size_t i = 0; i < count; ++i)
    {
        const PluginDescriptor &d = plugins[i];
        if (!ValidDescriptor(d) || !d.claims || !d.claims(request)) continue;
        if (selected != count)
            return BlockedPlan(d.id, "multiple plugins claimed this folder");
        selected = i;
    }
    if (selected == count) return EmptyPlan();
    const PluginDescriptor &d = plugins[selected];
    if (!enabled[selected])
        return WithNetworkIdentity(BlockedPlan(d.id, "Plugin disabled. Enable it in Settings > Plugins."), d);
    if (d.networkIdentity != NetworkNone && services.networkReachable &&
        !services.networkReachable(d.networkIdentity))
        return WithNetworkIdentity(OfflinePlan(d.id,
            "Network games are offline. Start the PC server and check the PC is on the same home network."), d);
    LaunchProvider p = d.launchProvider();
    if (p.version != LaunchProviderVersion || p.size != sizeof(LaunchProvider) ||
        !p.id || strcmp(p.id, d.id) != 0 || !p.prepare)
        return WithNetworkIdentity(BlockedPlan(d.id, "Plugin has an incompatible launch-provider contract."), d);
    if (p.networkIdentity != d.networkIdentity)
        return WithNetworkIdentity(BlockedPlan(d.id, "Plugin has an incompatible network-provider identity."), d);
    LaunchPlan plan = ResolveLaunch(request, services, &p, 1);
    if (plan.action == NotHandled)
        return WithNetworkIdentity(BlockedPlan(d.id, "Plugin did not prepare its claimed folder."), d);
    return WithNetworkIdentity(plan, d);
}

inline bool ManagedFolder(const Request &request, const PluginDescriptor *plugins, size_t count)
{
    if (!plugins || !request.folder) return false;
    for (size_t i = 0; i < count; ++i)
        if (ValidDescriptor(plugins[i]) && plugins[i].claims && plugins[i].claims(request))
            return true;
    return false;
}

// Explicit network-provider identity helpers. These use descriptor metadata
// only (never file reads), so they are safe in library naming, storage
// accounting and deletion decisions.
inline bool IsNetworkPlugin(const PluginDescriptor &d)
{
    return ValidDescriptor(d) && d.networkIdentity != NetworkNone;
}

inline bool NetworkIdentityForFolder(const Request &request, const PluginDescriptor *plugins, size_t count,
                                     unsigned *identity, const char **name)
{
    if (!plugins || !request.folder) return false;
    for (size_t i = 0; i < count; ++i)
    {
        const PluginDescriptor &d = plugins[i];
        if (!IsNetworkPlugin(d) || !d.claims || !d.claims(request)) continue;
        if (identity) *identity = d.networkIdentity;
        if (name) *name = d.networkName;
        return true;
    }
    return false;
}

inline bool NetworkManagedFolder(const Request &request, const PluginDescriptor *plugins, size_t count)
{
    return NetworkIdentityForFolder(request, plugins, count, 0, 0);
}

inline bool NetworkReachable(const Services &services, unsigned networkIdentity)
{
    if (networkIdentity == NetworkNone || !services.networkReachable)
        return true;
    return services.networkReachable(networkIdentity);
}

// Library duplicate handling between a network tile and a local copy of the
// same release. A local copy always wins; two entries of the same kind are
// left to the normal duplicate rules. A media ID or disc number of zero is
// "not known" and can still match the other side: a local folder game with
// no media ID still replaces a network tile with the same title ID, so the
// two do not appear as colliding tiles.
enum CopyPreference
{
    CopyKeepBoth = 0,
    CopyKeepListed,
    CopyReplaceListedWithCandidate
};

struct CopySlot
{
    unsigned long titleId;
    unsigned long mediaId;
    unsigned char discNumber;
    bool network;
};

inline bool SameOrUnknown(unsigned long a, unsigned long b)
{
    return a == 0 || b == 0 || a == b;
}

inline CopyPreference PreferLocalNetworkCopy(const CopySlot &listed, const CopySlot &candidate)
{
    if (listed.titleId == 0 || candidate.titleId == 0 || listed.titleId != candidate.titleId)
        return CopyKeepBoth;
    if (listed.network == candidate.network)
        return CopyKeepBoth;
    if (!SameOrUnknown(listed.mediaId, candidate.mediaId) ||
        !SameOrUnknown(listed.discNumber, candidate.discNumber))
        return CopyKeepBoth;
    return listed.network ? CopyReplaceListedWithCandidate : CopyKeepListed;
}

inline DiagnosticResult RunDiagnostic(const PluginDescriptor &plugin, bool enabled)
{
    DiagnosticResult result = {false, "Plugin is disabled or has no compatible diagnostic action."};
    if (enabled && ValidDescriptor(plugin) && plugin.diagnostic) return plugin.diagnostic();
    return result;
}
}
#endif
