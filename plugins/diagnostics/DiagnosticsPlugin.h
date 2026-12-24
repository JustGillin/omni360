// SPDX-License-Identifier: AGPL-3.0-only
// Safe, useful example plugin: proves the host callback and path validator
// work on the actual console without writing files, touching the kernel or
// requesting network access.
#ifndef OMNI_DIAGNOSTICS_PLUGIN_H
#define OMNI_DIAGNOSTICS_PLUGIN_H
#include "../sdk/PluginHost.h"

namespace OmniPlugins
{
inline DiagnosticResult CheckSdk()
{
    char path[PathCapacity];
    const bool passed =
        ChildFile("Hdd1:\\Games\\Example", "default.xex", path, sizeof(path)) &&
        strcmp(path, "Hdd1:\\Games\\Example\\default.xex") == 0 &&
        !ChildFile("Hdd1:\\Games\\..", "default.xex", path, sizeof(path)) &&
        !ChildFile("Hdd1:\\Games\\Example", "..\\default.xex", path, sizeof(path)) &&
        !IsLocalFolder("Hdd1:\\Games\\..\\Example") &&
        !IsLocalFolder("Dvd:\\Example");
    DiagnosticResult result = {passed, passed ?
        "PASS: SDK callback and five path safety checks passed. No console files changed." :
        "FAIL: SDK callback ran but a path safety check failed."};
    return result;
}
}
#endif
