// SPDX-License-Identifier: AGPL-3.0-only
// Minimal SDK example plugin. It registers, claims one sample folder and
// refuses to launch anything, so it is safe to keep enabled.
#ifndef OMNI_EXAMPLE_PLUGIN_H
#define OMNI_EXAMPLE_PLUGIN_H
#include "../sdk/PluginHost.h"

namespace OmniPlugins
{
inline bool ClaimsExample(const Request &request)
{
    const char *sample = "Hdd1:\\ExamplePlugin\\Demo";
    const size_t length = strlen(sample);
    return request.folder && strlen(request.folder) == length &&
           StartsWithNoCase(request.folder, sample);
}

inline Decision PrepareExample(const Request &request, const Services &)
{
    if (!ClaimsExample(request))
        return Decide(NotHandled, 0);
    // This is where a real provider would check its own files and return
    // LaunchDefaultXex. The example never launches anything.
    return Decide(BlockLaunch,
                  "Example plugin: the sample folder is claimed, but the example plugin launches nothing.");
}

inline LaunchProvider ExampleProvider()
{
    LaunchProvider p = {
        LaunchProviderVersion, sizeof(LaunchProvider), "example", PrepareExample, NetworkNone
    };
    return p;
}

inline DiagnosticResult CheckExample()
{
    const Request sample = { "Hdd1:\\ExamplePlugin\\Demo" };
    const Request other = { "Hdd1:\\Games\\Example" };
    const Services services = { 0, 0 };
    const Decision decision = PrepareExample(sample, services);
    const bool passed = ClaimsExample(sample) && !ClaimsExample(other) &&
                        decision.action == BlockLaunch && decision.reason != 0;
    DiagnosticResult result = {passed, passed ?
        "PASS: Example plugin claimed its one folder and launched nothing." :
        "FAIL: Example plugin did not claim its folder or did not block."};
    return result;
}
}
#endif
