// SPDX-License-Identifier: AGPL-3.0-only
// NetISO adapter for existing NetISO Manager launcher tiles.
// Does not install, modify, mount or redistribute the third-party kernel plugin.
#ifndef OMNI_PLUGIN_NETISO_LAUNCH_PROVIDER_H
#define OMNI_PLUGIN_NETISO_LAUNCH_PROVIDER_H

#include "../sdk/LaunchProvider.h"

namespace OmniPlugins
{
inline bool ClaimsNetIso(const Request &request)
{
    const char *root = "Hdd1:\\NetISO\\";
    return StartsWithNoCase(request.folder, root) ||
           (StartsWithNoCase(request.folder, "Hdd1:\\NetISO") &&
            strlen(request.folder) == strlen(root) - 1);
}

inline Decision PrepareNetIso(const Request &request, const Services &services)
{
    const char *root = "Hdd1:\\NetISO\\";
    if (StartsWithNoCase(request.folder, "Hdd1:\\NetISO") &&
        strlen(request.folder) == strlen(root) - 1)
        return Decide(BlockLaunch, "NetISO root is not a tile");
    if (!StartsWithNoCase(request.folder, root))
        return Decide(NotHandled, 0);

    // NetISO Manager puts one launcher directory directly under this root.
    // Do not interpret its configuration as a path or command. The existing
    // launcher owns the network mount, errors and return to dashboard.
    const char *tile = request.folder + strlen(root);
    if (!IsLocalFolder(request.folder) || strchr(tile, '\\'))
        return Decide(BlockLaunch, "invalid NetISO tile folder");

    char config[PathCapacity];
    if (!ChildFile(request.folder, "netiso.cfg", config, sizeof(config)) ||
        !services.isFile || !services.isFile(config))
        return Decide(BlockLaunch, "NetISO tile is missing netiso.cfg");
    return Decide(LaunchDefaultXex, 0);
}

inline LaunchProvider NetIsoProvider()
{
    LaunchProvider p = {
        LaunchProviderVersion, sizeof(LaunchProvider), "netiso", PrepareNetIso, NetworkNetIso
    };
    return p;
}
}
#endif
