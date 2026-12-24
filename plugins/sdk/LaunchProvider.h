// SPDX-License-Identifier: AGPL-3.0-only
// Omni360 source-level launch provider contract, v2.
// This is NOT a native XEX ABI. Providers are compiled into the dashboard.
// The host owns all file launching; providers cannot supply executable paths.
#ifndef OMNI_PLUGIN_LAUNCH_PROVIDER_H
#define OMNI_PLUGIN_LAUNCH_PROVIDER_H

#include <stddef.h>
#include <string.h>

namespace OmniPlugins
{
enum { LaunchProviderVersion = 2, PathCapacity = 600 };

// Explicit provider identity. Local plugins use NetworkNone; a network
// provider names what kind of remote catalog it manages so the host can show
// offline state, keep its tiles out of local storage accounting and reject a
// descriptor/provider mismatch.
enum NetworkIdentity
{
    NetworkNone = 0,
    NetworkNetIso,
    NetworkIdentityCount
};

enum Action
{
    NotHandled = 0,
    LaunchDefaultXex,
    BlockLaunch
};

struct Request
{
    const char *folder; // trusted, local library folder
};

struct Services
{
    bool (*isFile)(const char *path);
    // Optional reachability check for network providers. NULL means unknown:
    // the host has no address to probe yet, so the tile is treated as online.
    bool (*networkReachable)(unsigned networkIdentity);
};

struct Decision
{
    unsigned action;
    const char *reason; // static string for diagnostic log, or NULL
};

typedef Decision (*Prepare)(const Request &, const Services &);

struct LaunchProvider
{
    unsigned version;
    size_t size;
    const char *id; // unique, static, e.g. netiso
    Prepare prepare;
    unsigned networkIdentity; // NetworkIdentity; must match the descriptor
};

struct LaunchPlan
{
    Action action;
    const char *provider;
    const char *reason;
    char executable[PathCapacity];
    unsigned networkIdentity; // NetworkIdentity of the claiming provider
    bool offline;             // true only for a BlockLaunch caused by offline state
};

inline Decision Decide(unsigned action, const char *reason)
{
    Decision d = { action, reason };
    return d;
}

inline char AsciiLower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

inline bool StartsWithNoCase(const char *s, const char *prefix)
{
    if (!s || !prefix)
        return false;
    while (*prefix)
    {
        if (!*s || AsciiLower(*s++) != AsciiLower(*prefix++))
            return false;
    }
    return true;
}

inline bool ValidNetworkIdentity(unsigned identity)
{
    return identity < NetworkIdentityCount;
}

// Only the console-owned local drives understood by Launch.cpp are allowed.
// Reject traversal, empty components and shell/device/wildcard syntax.
inline bool IsLocalFolder(const char *folder)
{
    if (!folder || strlen(folder) >= PathCapacity)
        return false;
    if (!StartsWithNoCase(folder, "Hdd1:\\") &&
        !StartsWithNoCase(folder, "Usb0:\\") &&
        !StartsWithNoCase(folder, "Usb1:\\") &&
        !StartsWithNoCase(folder, "Usb2:\\"))
        return false;

    const char *component = folder + 6;
    if (!*component)
        return false;
    for (const char *p = component;; ++p)
    {
        const char c = *p;
        if (c == '\0' || c == '\\')
        {
            size_t n = (size_t)(p - component);
            if (n == 0 || (n == 1 && component[0] == '.') ||
                (n == 2 && component[0] == '.' && component[1] == '.') ||
                p[-1] == ' ' || p[-1] == '.')
                return false;
            if (c == '\0')
                return true;
            component = p + 1;
        }
        else if ((unsigned char)c < 32 || c == ':' || c == '/' ||
                 c == '*' || c == '?' || c == '"' || c == '<' ||
                 c == '>' || c == '|')
            return false;
    }
}

inline bool ChildFile(const char *folder, const char *leaf, char *out, size_t capacity)
{
    if (!out || !capacity)
        return false;
    out[0] = '\0';
    if (!IsLocalFolder(folder) || !leaf || !*leaf ||
        strcmp(leaf, ".") == 0 || strcmp(leaf, "..") == 0)
        return false;
    for (const char *p = leaf; *p; ++p)
    {
        if ((unsigned char)*p < 32 || strchr("\\/:*?\"<>|", *p))
            return false;
    }
    size_t folderLen = strlen(folder), leafLen = strlen(leaf);
    if (leaf[leafLen - 1] == ' ' || leaf[leafLen - 1] == '.' ||
        folderLen + leafLen + 2 > capacity)
        return false;
    memcpy(out, folder, folderLen);
    out[folderLen] = '\\';
    memcpy(out + folderLen + 1, leaf, leafLen + 1);
    return true;
}

inline LaunchPlan ResolveLaunch(const Request &request, const Services &services,
                                const LaunchProvider *providers, size_t count)
{
    LaunchPlan plan;
    memset(&plan, 0, sizeof(plan));
    plan.action = NotHandled;
    if (!providers || !request.folder)
        return plan;

    for (size_t i = 0; i < count; ++i)
    {
        const LaunchProvider &p = providers[i];
        if (p.version != LaunchProviderVersion || p.size != sizeof(LaunchProvider) ||
            !p.id || !*p.id || !p.prepare || !ValidNetworkIdentity(p.networkIdentity))
            continue;
        const Decision decision = p.prepare(request, services);
        if (decision.action == NotHandled)
            continue;
        if (plan.provider)
        {
            plan.action = BlockLaunch;
            plan.reason = "multiple providers claimed the same folder";
            plan.executable[0] = '\0';
            return plan;
        }
        plan.provider = p.id;
        plan.reason = decision.reason;
        plan.action = decision.action == LaunchDefaultXex ? LaunchDefaultXex : BlockLaunch;
        plan.networkIdentity = p.networkIdentity;
        plan.offline = false;
    }
    if (plan.action == LaunchDefaultXex &&
        (!ChildFile(request.folder, "default.xex", plan.executable, sizeof(plan.executable)) ||
         !services.isFile || !services.isFile(plan.executable)))
    {
        plan.action = BlockLaunch;
        plan.reason = "local default.xex is missing or invalid";
        plan.executable[0] = '\0';
    }
    return plan;
}
}
#endif
