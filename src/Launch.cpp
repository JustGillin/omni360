/*
FILE : Launch.cpp
PROJECT : Omni360
DESCRIPTION : Starting games and other apps. See Launch.h.
*/

#include "Launch.h"
#include "OutputConsole.h" // dprintf

#include <xtl.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <string>
#include "driveMount.h" // mount, for the disc's drive
#include "Trainers.h"   // StartTrainerFor
#include "GameInstaller.h" // FolderGameLaunchName
#include "LibraryCache.h"  // FinishLibraryCacheWrite, before leaving
#include "GameMarks.h"     // LaunchFileFor, issue #70
#include "FolderGames.h"   // FolderGameExecutable: a port's own .xex, issue #124
#include "../plugins/PluginRegistry.h" // source-level launch extensions

// NTSTATUSes, which xtl.h doesn't define.
extern "C" LONG XexGetModuleHandle(PSZ moduleName, PHANDLE outHandle);
extern "C" LONG XexGetProcedureAddress(HANDLE module, DWORD ordinal, PVOID *outAddress);

// Ends this title and starts the executable a package holds - xexName at its
// root - as the dashboard does for Games on Demand and arcade games. Not in
// the XDK, and xapilib has no import for it, so it's found in xam.xex by its
// ordinal: 0x257, by Xenia's table of xam's exports - which has
// XamContentLaunchImage at 0x263, as xapilib does. Two arguments, as Xenia
// has it.
typedef DWORD (*XamContentLaunchImageFromFileInternalFn)(LPCSTR packagePath, LPCSTR xexName);
#define XAM_CONTENT_LAUNCH_IMAGE_FROM_FILE_INTERNAL 0x257

static XamContentLaunchImageFromFileInternalFn FindLaunchFromFile()
{
    HANDLE xam = NULL;
    PVOID address = NULL;
    if (XexGetModuleHandle("xam.xex", &xam) < 0 || xam == NULL ||
        XexGetProcedureAddress(xam, XAM_CONTENT_LAUNCH_IMAGE_FROM_FILE_INTERNAL, &address) < 0)
        return NULL;
    return (XamContentLaunchImageFromFileInternalFn)address;
}

// The drives main.cpp mounts, by the devices behind them. A path handed to
// the loader is read after this title has ended, when its drive names are
// gone with it, so it goes by the device.
static const char *const kDrives[][2] = {
    { "Hdd1:", "\\Device\\Harddisk0\\Partition1" },
    { "Usb0:", "\\Device\\Mass0" },
    { "Usb1:", "\\Device\\Mass1" },
    { "Usb2:", "\\Device\\Mass2" },
};

// path by its device, into out. False if its drive isn't one of those.
static bool DevicePath(const char *path, char *out, size_t outSize)
{
    for (int i = 0; i < sizeof(kDrives) / sizeof(kDrives[0]); ++i)
    {
        const size_t len = strlen(kDrives[i][0]);
        if (_strnicmp(path, kDrives[i][0], len) == 0)
        {
            _snprintf(out, outSize, "%s%s", kDrives[i][1], path + len);
            out[outSize - 1] = '\0';
            return true;
        }
    }
    dprintf("[launch] %s isn't on a drive the loader can be given\n", path);
    return false;
}

static bool IsFile(const char *path)
{
    const DWORD attributes = GetFileAttributesA(path);
    return attributes != (DWORD)-1 && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool EndsWith(const char *s, const char *suffix)
{
    const size_t n = strlen(s), m = strlen(suffix);
    return n >= m && _stricmp(s + n - m, suffix) == 0;
}

static void LaunchExecutable(const char *path)
{
    char device[600];
    if (!DevicePath(path, device, sizeof(device)))
        return;
    dprintf("[launch] %s\n", device);
    FinishLibraryCacheWrite(5000);
    LogFlush();
    XLaunchNewImage(device, 0);
    dprintf("[launch] the loader refused %s\n", device);
}

static void LaunchPackage(const char *path, const char *xexName)
{
    char device[600];
    if (!DevicePath(path, device, sizeof(device)))
        return;
    const XamContentLaunchImageFromFileInternalFn launch = FindLaunchFromFile();
    if (launch == NULL)
    {
        dprintf("[launch] xam.xex has no export %X to launch packages with\n", XAM_CONTENT_LAUNCH_IMAGE_FROM_FILE_INTERNAL);
        return;
    }
    dprintf("[launch] %s, its %s\n", device, xexName);
    FinishLibraryCacheWrite(5000);
    LogFlush();
    const DWORD result = launch(device, xexName);
    dprintf("[launch] the loader refused %s: %08lX\n", device, result);
}

// A loose executable by its drive's name - "Hdd1:\Emulators\RetroArch\
// default.xex" - as a disc only starts by "dvd:\default.xex". The drive names
// main.cpp mounts are the kernel's, not this title's, so they're still there
// for the loader once Omni360 has ended; mounted again first all the same.
// Returns only if the loader refused it.
static void LaunchByDriveName(const char *path)
{
    for (int i = 0; i < sizeof(kDrives) / sizeof(kDrives[0]); ++i)
    {
        const size_t len = strlen(kDrives[i][0]);
        if (_strnicmp(path, kDrives[i][0], len) == 0)
        {
            mount(kDrives[i][0], (char *)kDrives[i][1]);
            dprintf("[launch] %s\n", path);
            FinishLibraryCacheWrite(5000);
            LogFlush();
            XLaunchNewImage(path, 0);
            dprintf("[launch] the loader refused %s\n", path);
            return;
        }
    }
}

// An indie game isn't a program of its own: it's content the console's XNA
// launcher runs - a system file, updated by the Indie Games title's update
// (584E07D2\000B0000\tu32000100_00000000), which is why the update's number
// names its folder. The launcher learns which game from its launch data, as
// Aurora was seen to pass it (read from the launcher's memory over XBDM,
// 2026-11-24): this magic, the package's file name in lower case, and the
// content device it's on - 1, the hard drive.
//
// It has to be booted as a dashboard boots a disc - XamLoaderLaunchTitleEx,
// its folder as the mount - for the update to be applied: XLaunchNewImage
// starts the launcher as it shipped, which reads the same launch data and
// goes straight back to the Xbox Dashboard.
#define XNA_LAUNCHER_FOLDER "\\Device\\Harddisk0\\SystemExtPartition\\32000100"
#define XNA_LAUNCHER_PATH   XNA_LAUNCHER_FOLDER "\\Xna_TitleLauncher.xex"
#define XNA_LAUNCH_MAGIC    0xCAFEBABEUL

struct XnaLaunchData
{
    DWORD magic;       // XNA_LAUNCH_MAGIC
    char fileName[44]; // the package's, lower case: its content ID in hex
    DWORD deviceId;    // the content device: 1 for the hard drive
};

// XamLoaderLaunchTitleEx - see LaunchDisc.
typedef VOID (*XamLoaderLaunchTitleFn)(LPCSTR launchPath, LPCSTR mountPath, LPCSTR commandLine, DWORD flags);
static XamLoaderLaunchTitleFn FindLoaderLaunchTitle();

// Which indie game is starting, for the Guide plugin counting time played:
// every one runs as the XNA launcher, so it can't tell them apart itself.
// Its library key, in hex; the plugin reads it and deletes it.
#define PLAY_TIME_INDIE_FILE "PlayTimeIndie.txt"

static void LaunchIndieGame(const InstalledGame &game)
{
    const char *slash = strrchr(game.packagePath, '\\');
    const char *file = slash != NULL ? slash + 1 : game.packagePath;

    XnaLaunchData data;
    memset(&data, 0, sizeof(data));
    data.magic = XNA_LAUNCH_MAGIC;
    for (size_t i = 0; file[i] != '\0' && i < sizeof(data.fileName) - 1; ++i)
        data.fileName[i] = (char)tolower((unsigned char)file[i]);
    data.deviceId = 1;
    if (_strnicmp(game.packagePath, "Hdd1:", 5) != 0)
        dprintf("[launch] %s isn't on the hard drive - the XNA launcher may not find it\n", game.packagePath);

    const DWORD set = XSetLaunchData(&data, sizeof(data));
    const XamLoaderLaunchTitleFn launchTitle = FindLoaderLaunchTitle();
    if (set != ERROR_SUCCESS || launchTitle == NULL)
    {
        dprintf("[launch] can't start the XNA launcher: launch data %08lX, XamLoaderLaunchTitleEx %s\n", set,
                launchTitle != NULL ? "found" : "missing");
        return;
    }
    char folder[512], indieFile[600];
    OwnDataFolder(folder, sizeof(folder), false);
    OwnDataPath(PLAY_TIME_INDIE_FILE, indieFile, sizeof(indieFile), false);
    CreateDirectoryA(folder, NULL);
    FILE *which = NULL;
    if (fopen_s(&which, indieFile, "wb") == 0 && which != NULL)
    {
        fprintf(which, "%08lX\n", game.titleId);
        fclose(which);
    }
    dprintf("[launch] indie game %s, through the XNA launcher\n", data.fileName);
    FinishLibraryCacheWrite(5000);
    LogFlush();
    launchTitle(XNA_LAUNCHER_PATH, XNA_LAUNCHER_FOLDER, NULL, 0);
    DeleteFileA(indieFile);
    dprintf("[launch] the loader refused the XNA launcher\n");
}

// Settings is the sole owner of persisted plugin switches. Only the
// synchronous dashboard launch path reads this in-memory snapshot.
static OmniPlugins::PluginState g_pluginState;

void ConfigureLaunchPlugins(const OmniPlugins::PluginState &state)
{
    g_pluginState = state;
}

// The NetISO PC server's private address, from settings.txt's "netiso-pc: ".
// Empty means unknown: the tile is treated as online and the launcher's own
// "PC not reachable" message handles it after launch.
//
// The check runs on its own low-priority worker thread. The UI and the launch
// path only read the last cached answer, so a slow, bad or non-responding
// address can never hold a frame or delay a launch.
#define NETISO_PROBE_PORT 4323
#define NETISO_PROBE_WAIT_MS 250
#define NETISO_PROBE_INTERVAL_MS 3000
#ifndef XBOX_SO_BYPASS_SECURITY
#define XBOX_SO_BYPASS_SECURITY 0x5801
#endif
static char g_netIsoHost[64];
static CRITICAL_SECTION g_netIsoProbeLock;
static bool g_netIsoProbeLockReady = false;
static HANDLE g_netIsoProbeEvent = NULL;
static HANDLE g_netIsoProbeThread = NULL;
static volatile LONG g_netIsoProbeOpen = 1; // 1 = online/unknown, 0 = offline

static int ProbeTcpPort(const char *host, int port);

static DWORD WINAPI NetIsoProbeWorker(LPVOID)
{
    for (;;)
    {
        char host[sizeof(g_netIsoHost)];
        EnterCriticalSection(&g_netIsoProbeLock);
        memcpy(host, g_netIsoHost, sizeof(host));
        host[sizeof(host) - 1] = '\0';
        LeaveCriticalSection(&g_netIsoProbeLock);
        if (host[0] != '\0')
        {
            const int state = ProbeTcpPort(host, NETISO_PROBE_PORT);
            // -1 means the socket layer is not ready yet: keep the last
            // answer instead of reporting a false offline state.
            if (state >= 0)
                InterlockedExchange(&g_netIsoProbeOpen, state);
        }
        else
            InterlockedExchange(&g_netIsoProbeOpen, 1);
        WaitForSingleObject(g_netIsoProbeEvent, NETISO_PROBE_INTERVAL_MS);
    }
    return 0;
}

static void EnsureNetIsoProbe()
{
    if (!g_netIsoProbeLockReady)
    {
        InitializeCriticalSection(&g_netIsoProbeLock);
        g_netIsoProbeLockReady = true;
    }
    if (g_netIsoProbeEvent == NULL)
        g_netIsoProbeEvent = CreateEvent(NULL, FALSE, FALSE, NULL);
}

void ConfigureNetIsoProbe(const char *host)
{
    char clean[sizeof(g_netIsoHost)];
    clean[0] = '\0';
    if (host)
    {
        while (*host == ' ')
            ++host;
        size_t n = 0;
        while (host[n] != '\0' && host[n] != ' ' && host[n] != '\r' && host[n] != '\n' &&
               n < sizeof(clean) - 1)
        {
            clean[n] = host[n];
            ++n;
        }
        clean[n] = '\0';
    }
    EnsureNetIsoProbe();
    EnterCriticalSection(&g_netIsoProbeLock);
    memcpy(g_netIsoHost, clean, sizeof(g_netIsoHost));
    // Unknown again until the worker answers for the new address.
    InterlockedExchange(&g_netIsoProbeOpen, 1);
    LeaveCriticalSection(&g_netIsoProbeLock);
    if (g_netIsoProbeThread == NULL && g_netIsoProbeEvent != NULL)
        g_netIsoProbeThread = CreateThread(NULL, 64 * 1024, NetIsoProbeWorker, NULL, 0, NULL);
    if (g_netIsoProbeThread == NULL)
        dprintf("[plugins] NetISO probe worker could not start; probe stays non-blocking\n");
    if (g_netIsoProbeEvent != NULL)
        SetEvent(g_netIsoProbeEvent);
}

// 1 = open, 0 = bad address/closed/timeout, -1 = socket not available yet.
static int ProbeTcpPort(const char *host, int port)
{
    const unsigned long address = inet_addr(host);
    if (address == 0 || address == 0xFFFFFFFFUL)
        return 0;
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return -1;
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons((unsigned short)port);
    to.sin_addr.s_addr = address;
    bool open = false;
    if (connect(s, (sockaddr *)&to, sizeof(to)) == 0)
        open = true;
    else if (WSAGetLastError() == WSAEWOULDBLOCK)
    {
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_SET(s, &writable);
        FD_ZERO(&failed);
        FD_SET(s, &failed);
        timeval wait;
        wait.tv_sec = 0;
        wait.tv_usec = NETISO_PROBE_WAIT_MS * 1000;
        const int ready = select(0, NULL, &writable, &failed, &wait);
        open = ready > 0 && FD_ISSET(s, &writable) && !FD_ISSET(s, &failed);
    }
    closesocket(s);
    return open ? 1 : 0;
}

// The host's reachability callback for network providers. It only reads the
// cached answer from the worker thread, so it never waits on the network.
// Unknown host or other identities report online.
static bool NetworkReachableProbe(unsigned networkIdentity)
{
    if (networkIdentity != OmniPlugins::NetworkNetIso)
        return true;
    return InterlockedCompareExchange(&g_netIsoProbeOpen, 0, 0) != 0;
}

static OmniPlugins::Services PluginServices()
{
    OmniPlugins::Services services;
    memset(&services, 0, sizeof(services));
    services.isFile = IsFile;
    services.networkReachable = NetworkReachableProbe;
    return services;
}

static const OmniPlugins::PluginDescriptor *PluginForFolder(const char *folder)
{
    if (!folder)
        return NULL;
    const OmniPlugins::Request request = { folder };
    const OmniPlugins::PluginDescriptor *plugins = OmniPlugins::BuiltInPlugins();
    for (int i = 0; i < OmniPlugins::BuiltinPluginCount; ++i)
        if (OmniPlugins::ValidDescriptor(plugins[i]) && plugins[i].claims && plugins[i].claims(request))
            return &plugins[i];
    return NULL;
}

bool IsPluginManagedGame(const InstalledGame &game)
{
    const OmniPlugins::Request request = { game.packagePath };
    return game.folder && OmniPlugins::ManagedFolder(
        request, OmniPlugins::BuiltInPlugins(), OmniPlugins::BuiltinPluginCount);
}

const char *PluginNetworkName(const InstalledGame &game)
{
    if (!game.folder)
        return NULL;
    const OmniPlugins::PluginDescriptor *d = PluginForFolder(game.packagePath);
    if (!d || d->networkIdentity == OmniPlugins::NetworkNone)
        return NULL;
    return d->networkName;
}

bool IsPluginNetworkGame(const InstalledGame &game)
{
    return PluginNetworkName(game) != NULL;
}

bool IsPluginNetworkFolder(const char *folder)
{
    if (!folder)
        return false;
    const OmniPlugins::Request request = { folder };
    return OmniPlugins::NetworkManagedFolder(
        request, OmniPlugins::BuiltInPlugins(), OmniPlugins::BuiltinPluginCount);
}

bool PluginGameOffline(const InstalledGame &game)
{
    if (!game.folder)
        return false;
    const OmniPlugins::PluginDescriptor *d = PluginForFolder(game.packagePath);
    if (!d || d->networkIdentity == OmniPlugins::NetworkNone)
        return false;
    return !NetworkReachableProbe(d->networkIdentity);
}

static OmniPlugins::LaunchPlan PreparePluginLaunch(const InstalledGame &game)
{
    if (!game.folder) return OmniPlugins::EmptyPlan();
    const OmniPlugins::Request request = { game.packagePath };
    const OmniPlugins::Services services = PluginServices();
    return OmniPlugins::ResolveBuiltInLaunch(request, services, g_pluginState);
}

const char *PluginLaunchBlockReason(const InstalledGame &game)
{
    const OmniPlugins::LaunchPlan plan = PreparePluginLaunch(game);
    return plan.action == OmniPlugins::BlockLaunch ? plan.reason : NULL;
}

// The folder that holds a file path, for the provider preflight below.
static bool ParentFolderOfFile(const char *file, char *out, size_t outSize)
{
    if (!file || !out || outSize < 8)
        return false;
    out[0] = '\0';
    const char *slash = strrchr(file, '\\');
    if (!slash || slash == file)
        return false;
    const size_t len = (size_t)(slash - file);
    // Need "D:\X" at least: a root folder is not a game folder.
    if (len < 4 || len >= outSize || file[len - 1] == ':')
        return false;
    memcpy(out, file, len);
    out[len] = '\0';
    return true;
}

static OmniPlugins::LaunchPlan PreparePathPluginLaunch(const char *file)
{
    char folder[OmniPlugins::PathCapacity];
    if (!ParentFolderOfFile(file, folder, sizeof(folder)))
        return OmniPlugins::EmptyPlan();
    const OmniPlugins::Request request = { folder };
    const OmniPlugins::Services services = PluginServices();
    return OmniPlugins::ResolveBuiltInLaunch(request, services, g_pluginState);
}

const char *PluginLaunchBlockReasonForPath(const char *file)
{
    const OmniPlugins::LaunchPlan plan = PreparePathPluginLaunch(file);
    if (plan.action == OmniPlugins::BlockLaunch)
        return plan.reason;
    if (plan.action == OmniPlugins::LaunchDefaultXex && strcmp(file, plan.executable) != 0)
        return "NetISO tile can only start through its default.xex launcher.";
    return NULL;
}

void LaunchInstalledGame(const InstalledGame &game)
{
    if (IsIndieGame(INDIE_GAMES_TITLE_ID, game.contentType) && !game.folder)
    {
        LaunchIndieGame(game);
        return;
    }
    // External launcher folders have their own start contract. In particular,
    // do not attach a trainer to a stamped NetISO launcher or replace its
    // default.xex with a game-specific executable override.
    if (game.folder)
    {
        const OmniPlugins::LaunchPlan plan = PreparePluginLaunch(game);
        if (plan.action == OmniPlugins::BlockLaunch)
        {
            dprintf("[launch] plugin %s blocked launch: %s\n",
                    plan.provider ? plan.provider : "unknown",
                    plan.reason ? plan.reason : "unknown reason");
            LogFlush();
            return;
        }
        if (plan.action == OmniPlugins::LaunchDefaultXex)
        {
            dprintf("[launch] provider %s: %s\n", plan.provider, plan.executable);
            LaunchByDriveName(plan.executable);
            LaunchExecutable(plan.executable);
            return;
        }
    }
    StartTrainerFor(game.titleId, game.displayName);
    if (game.folder)
    {
        // Whichever the scan found it by - or, for a game whose install disc
        // was merged into it (Watch_Dogs), the executable that skips the
        // install step.
        // The file picked in its options' Start from file comes first (#70).
        char exe[600];
        const char *picked = LaunchFileFor(game.titleId, game.packagePath);
        const char *special = picked != NULL ? picked : FolderGameLaunchName(game.titleId);
        exe[0] = '\0';
        if (special != NULL)
        {
            _snprintf(exe, sizeof(exe), "%s\\%s", game.packagePath, special);
            exe[sizeof(exe) - 1] = '\0';
            if (!IsFile(exe))
                exe[0] = '\0';
            else
                dprintf("[launch] %08lX starts through %s\n", game.titleId, special);
        }
        // default.xex, default.xbe, or a port's own .xex (issue #124).
        if (exe[0] == '\0' && !FolderGameExecutable(game.packagePath, exe, sizeof(exe)))
        {
            _snprintf(exe, sizeof(exe), "%s\\default.xex", game.packagePath);
            exe[sizeof(exe) - 1] = '\0';
        }
        // By its drive's name first, then its device's path - the order an
        // app goes in, and for the same reason: a game kept as a folder that
        // Omni360 didn't install went back to the stock dashboard when the
        // device's path was all it was given.
        LaunchByDriveName(exe);
        LaunchExecutable(exe);
        return;
    }

    // An Original Xbox game's package holds the disc's default.xbe.
    LaunchPackage(game.packagePath, game.contentType == 0x00005000 ? "default.xbe" : "default.xex");
}

void LaunchApp(const char *path)
{
    if (EndsWith(path, ".xex") || EndsWith(path, ".xbe"))
    {
        // A program inside a provider-managed folder (Hdd1:\NetISO tiles)
        // follows the same guard as a library launch, so Files and the app
        // launcher cannot start a tile while its plugin is disabled.
        const OmniPlugins::LaunchPlan plan = PreparePathPluginLaunch(path);
        if (plan.action == OmniPlugins::BlockLaunch)
        {
            dprintf("[launch] plugin %s blocked launch: %s\n",
                    plan.provider ? plan.provider : "unknown",
                    plan.reason ? plan.reason : "unknown reason");
            LogFlush();
            return;
        }
        if (plan.action == OmniPlugins::LaunchDefaultXex)
        {
            if (strcmp(path, plan.executable) != 0)
            {
                dprintf("[launch] plugin %s blocked launch: %s is not the tile launcher\n",
                        plan.provider ? plan.provider : "unknown", path);
                LogFlush();
                return;
            }
            dprintf("[launch] provider %s: %s\n", plan.provider, plan.executable);
            LaunchByDriveName(plan.executable);
            LaunchExecutable(plan.executable);
            return;
        }
        // An app like RetroArch is a launcher that starts its cores through
        // game:\ - which went back to the stock dashboard when it was started
        // by its device's path. By its drive's name first, then that.
        LaunchByDriveName(path);
        LaunchExecutable(path);
    }
    else
    {
        LaunchPackage(path, "default.xex");
    }
}

// Ends this title and boots another from a device mounted as its root - as
// a dashboard boots a disc. Not in the XDK; xam's export 0x1A5 by Xenia's
// table, with the arguments xkelib gives it. Its sibling 0x1A4,
// XamLoaderLaunchTitle(path, flags), took "\Device\Cdrom0\default.xex" and
// booted the stock dashboard instead.
#define XAM_LOADER_LAUNCH_TITLE 0x1A5

static XamLoaderLaunchTitleFn FindLoaderLaunchTitle()
{
    HANDLE xam = NULL;
    PVOID address = NULL;
    if (XexGetModuleHandle("xam.xex", &xam) < 0 || xam == NULL ||
        XexGetProcedureAddress(xam, XAM_LOADER_LAUNCH_TITLE, &address) < 0)
        return NULL;
    return (XamLoaderLaunchTitleFn)address;
}

void LaunchDisc(bool original, bool asDisc)
{
    // A compilation disc, booted as the dashboard boots one. XLaunchNewImage
    // below starts its default.xex, but as an executable run by path: the
    // Arcade compilation discs' menus came up that way and crashed starting
    // any of their games, where Aurora launching the same disc worked (issue
    // #11). Only for those: on a disc the console won't boot itself, this call
    // never returns and the screen stays black (Darksiders, 2026-11-26).
    if (!original && asDisc)
    {
        const XamLoaderLaunchTitleFn launchTitle = FindLoaderLaunchTitle();
        if (launchTitle != NULL)
        {
            dprintf("[launch] the disc, through XamLoaderLaunchTitleEx\n");
            // "game:\default.xex" here got "The game couldn't start" - looked
            // for in Omni360's own folder, it seems - so by the device.
            FinishLibraryCacheWrite(5000);
            LogFlush();
            launchTitle("\\Device\\Cdrom0\\default.xex", "\\Device\\Cdrom0", NULL, 0);
            dprintf("[launch] XamLoaderLaunchTitleEx returned - trying dvd:\\default.xex\n");
        }
        else
            dprintf("[launch] xam.xex has no export %X - trying dvd:\\default.xex\n", XAM_LOADER_LAUNCH_TITLE);
    }

    // By a drive named for it, as FreeStyle Dash starts discs. Neither the
    // device's own path ("\Device\Cdrom0\default.xex" - back to the
    // dashboard) nor one from the root as the XDK documents ("default.xex" -
    // looked for beside Omni360, so "The game couldn't start") works.
    mount("Dvd:", "\\Device\\Cdrom0");
    const char *exe = original ? "dvd:\\default.xbe" : "dvd:\\default.xex";
    dprintf("[launch] %s\n", exe);
    FinishLibraryCacheWrite(5000);
    LogFlush();
    XLaunchNewImage(exe, 0);
    dprintf("[launch] the loader refused %s\n", exe);
}

void LaunchXboxDashboard()
{
    dprintf("[launch] the Xbox Dashboard\n");
    FinishLibraryCacheWrite(5000);
    LogFlush();
    XLaunchNewImage("\\SystemRoot\\dash.xex", 0);
    dprintf("[launch] the loader refused the Xbox Dashboard\n");
}

// ---------------------------------------------------------------------------
// Where DashLaunch goes when Omni360 ends
// ---------------------------------------------------------------------------

#define OMNI360_TITLE_ID 0xFFFF0360UL // XboxTLS2.vcxproj's TitleID

// DashLaunch's names for drives - and the kernel's - as the drives main.cpp
// mounts. Its "Usb:" is the first port.
static const char *const kDashLaunchDrives[][2] = {
    { "Hdd:", "Hdd1:" },
    { "Hdd1:", "Hdd1:" },
    { "Usb:", "Usb0:" },
    { "Usb0:", "Usb0:" },
    { "Usb1:", "Usb1:" },
    { "Usb2:", "Usb2:" },
    { "\\Device\\Harddisk0\\Partition1", "Hdd1:" },
    { "\\Device\\Mass0", "Usb0:" },
    { "\\Device\\Mass1", "Usb1:" },
    { "\\Device\\Mass2", "Usb2:" },
};

static unsigned long ReadBigEndian32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) | ((unsigned long)p[2] << 8) | p[3];
}

// The title ID in an XEX's execution info (optional header 0x00040006); 0
// if it can't be read.
static unsigned long XexFileTitleId(const char *path)
{
    FILE *f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
        return 0;
    unsigned long titleId = 0;
    unsigned char head[24];
    if (fread(head, 1, sizeof(head), f) == sizeof(head) && memcmp(head, "XEX2", 4) == 0)
    {
        const unsigned long fieldCount = ReadBigEndian32(head + 20);
        for (unsigned long i = 0; i < fieldCount && i < 0x400; ++i)
        {
            unsigned char field[8];
            if (fread(field, 1, sizeof(field), f) != sizeof(field))
                break;
            if (ReadBigEndian32(field) != 0x00040006UL)
                continue;
            unsigned char info[16];
            if (fseek(f, (long)ReadBigEndian32(field + 4), SEEK_SET) == 0 &&
                fread(info, 1, sizeof(info), f) == sizeof(info))
                titleId = ReadBigEndian32(info + 12);
            break;
        }
    }
    fclose(f);
    return titleId;
}

// Where DashLaunch looks for launch.ini, in its order.
static const char *const kIniPaths[] = { "Usb0:\\launch.ini", "Usb1:\\launch.ini", "Usb2:\\launch.ini",
                                         "Hdd1:\\launch.ini" };

// A value from the first launch.ini DashLaunch would find - the USB ports'
// roots, then the hard drive's: key = value under [section]. False, with out
// empty, if there's no launch.ini or the key isn't in it; iniFound says
// whether there was a launch.ini at all.
static bool ReadLaunchIniValue(const char *section, const char *key, char *out, size_t outSize, bool *iniFound)
{
    out[0] = '\0';
    if (iniFound != NULL)
        *iniFound = false;
    const size_t sectionLen = strlen(section), keyLen = strlen(key);
    for (int i = 0; i < sizeof(kIniPaths) / sizeof(kIniPaths[0]); ++i)
    {
        FILE *f = NULL;
        if (fopen_s(&f, kIniPaths[i], "r") != 0 || f == NULL)
            continue;
        if (iniFound != NULL)
            *iniFound = true;
        char line[512];
        bool inSection = false, found = false;
        while (!found && fgets(line, sizeof(line), f) != NULL)
        {
            char *s = line;
            while (*s == ' ' || *s == '\t')
                ++s;
            char *end = s + strlen(s);
            while (end > s && (end[-1] == '\r' || end[-1] == '\n' || end[-1] == ' ' || end[-1] == '\t'))
                *--end = '\0';
            if (*s == '[')
            {
                inSection = _strnicmp(s + 1, section, sectionLen) == 0 && s[1 + sectionLen] == ']';
                continue;
            }
            if (!inSection || _strnicmp(s, key, keyLen) != 0)
                continue;
            char *value = s + keyLen;
            while (*value == ' ' || *value == '\t')
                ++value;
            if (*value != '=')
                continue; // a longer key that starts the same
            ++value;
            while (*value == ' ' || *value == '\t')
                ++value;
            // A comment after the value: "liveblock = true ; blocks Live".
            char *comment = strpbrk(value, ";#");
            if (comment != NULL)
            {
                *comment = '\0';
                char *tail = comment;
                while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t'))
                    *--tail = '\0';
            }
            _snprintf(out, outSize, "%s", value);
            out[outSize - 1] = '\0';
            found = true;
        }
        fclose(f);
        dprintf("[launch] %s: [%s] %s = \"%s\"%s\n", kIniPaths[i], section, key, out, found ? "" : " (not set)");
        return found; // DashLaunch uses the first one it finds
    }
    return false;
}

// The first launch.ini DashLaunch reads, or NULL if there's none.
static const char *FirstLaunchIni()
{
    for (int i = 0; i < sizeof(kIniPaths) / sizeof(kIniPaths[0]); ++i)
        if (GetFileAttributesA(kIniPaths[i]) != (DWORD)-1)
            return kIniPaths[i];
    return NULL;
}

// key = value under [section] in the first launch.ini DashLaunch reads: the
// key's line changed where it's there, added under the section's heading
// where it isn't, the section added at the end where that isn't either. A
// NULL value takes the key's line out. The file as it was is kept beside it
// as launch.ini.omni360.bak, the first time only. With create, a console
// with no launch.ini gets one on Hdd1:.
static bool SetLaunchIniValue(const char *section, const char *key, const char *value, bool create)
{
    const char *path = FirstLaunchIni();
    std::string text;
    if (path == NULL)
    {
        if (!create || value == NULL)
            return false;
        path = "Hdd1:\\launch.ini";
    }
    else
    {
        FILE *f = NULL;
        if (fopen_s(&f, path, "rb") != 0 || f == NULL)
            return false;
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size < 0 || size > 256 * 1024)
        {
            fclose(f);
            return false;
        }
        text.assign((size_t)size, '\0');
        const bool read = size == 0 || fread(&text[0], 1, (size_t)size, f) == (size_t)size;
        fclose(f);
        if (!read)
            return false;
    }

    const char *newline = text.find("\r\n") != std::string::npos || text.empty() ? "\r\n" : "\n";
    const std::string setting = value != NULL ? std::string(key) + " = " + value : std::string();
    const size_t keyLen = strlen(key), sectionLen = strlen(section);

    bool inSection = false, done = false;
    size_t sectionLineEnd = std::string::npos;
    for (size_t at = 0; at < text.size() && !done;)
    {
        size_t end = text.find('\n', at);
        const size_t next = end == std::string::npos ? text.size() : end + 1;
        if (end == std::string::npos)
            end = text.size();
        size_t s = at;
        while (s < end && (text[s] == ' ' || text[s] == '\t'))
            ++s;
        if (s < end && text[s] == '[')
        {
            inSection = end - s > sectionLen + 1 && _strnicmp(text.c_str() + s + 1, section, sectionLen) == 0 &&
                        text[s + 1 + sectionLen] == ']';
            if (inSection)
                sectionLineEnd = next;
        }
        else if (inSection && end - s > keyLen && _strnicmp(text.c_str() + s, key, keyLen) == 0)
        {
            size_t v = s + keyLen;
            while (v < end && (text[v] == ' ' || text[v] == '\t'))
                ++v;
            if (v < end && text[v] == '=')
            {
                if (value == NULL)
                    text.erase(at, next - at); // the whole line, its newline too
                else
                {
                    size_t lineEnd = end;
                    if (lineEnd > at && text[lineEnd - 1] == '\r')
                        --lineEnd;
                    text.replace(s, lineEnd - s, setting);
                }
                done = true;
            }
        }
        at = next;
    }
    if (!done && value == NULL)
        return true; // not there: nothing to take out
    if (!done && sectionLineEnd != std::string::npos)
        text.insert(sectionLineEnd, setting + newline);
    else if (!done)
    {
        if (!text.empty() && text[text.size() - 1] != '\n')
            text += newline;
        text += std::string("[") + section + "]" + newline + setting + newline;
    }

    char backup[64], temp[64];
    _snprintf(backup, sizeof(backup), "%s.omni360.bak", path);
    backup[sizeof(backup) - 1] = '\0';
    _snprintf(temp, sizeof(temp), "%s.tmp", path);
    temp[sizeof(temp) - 1] = '\0';
    const bool existed = GetFileAttributesA(path) != (DWORD)-1;
    if (existed && GetFileAttributesA(backup) == (DWORD)-1)
        CopyFileA(path, backup, TRUE);
    FILE *f = NULL;
    if (fopen_s(&f, temp, "wb") != 0 || f == NULL)
        return false;
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    if (!ok || (existed && remove(path) != 0) || rename(temp, path) != 0)
    {
        dprintf("[launch] couldn't write %s\n", path);
        remove(temp);
        return false;
    }
    if (value != NULL)
        dprintf("[launch] %s: [%s] %s = %s\n", path, section, key, value);
    else
        dprintf("[launch] %s: [%s] %s taken out\n", path, section, key);
    return true;
}

bool TurnOnDashLaunchSetting(const char *key)
{
    return SetLaunchIniValue("Settings", key, "true", false);
}

// The privilege bits from an XEX's header: its system flags, optional header
// 0x00030000, held in the entry itself. False if it isn't an XEX2.
static bool ReadXexSystemFlags(const char *path, DWORD *flags)
{
    *flags = 0;
    FILE *f = NULL;
    if (fopen_s(&f, path, "rb") != 0 || f == NULL)
        return false;
    unsigned char head[0x18];
    bool ok = fread(head, 1, sizeof(head), f) == sizeof(head) && memcmp(head, "XEX2", 4) == 0;
    if (ok)
    {
        const unsigned long count = ReadBigEndian32(head + 0x14);
        for (unsigned long i = 0; i < count && i < 64; ++i)
        {
            unsigned char entry[8];
            if (fread(entry, 1, sizeof(entry), f) != sizeof(entry))
                break;
            if (ReadBigEndian32(entry) == 0x00030000UL)
            {
                *flags = ReadBigEndian32(entry + 4);
                break;
            }
        }
    }
    fclose(f);
    return ok;
}

#define XEX_PRIVILEGE_INSECURE_SOCKETS_BIT 0x40 // privilege 6

bool AppMayBeRefusedSockets(const char *path)
{
    if (!EndsWith(path, ".xex") || !DashLaunchLoaded() || DashLaunchSetting("sockpatch") == DASHLAUNCH_SETTING_ON)
        return false;
    HANDLE nova = NULL;
    if (XexGetModuleHandle("Nova.xex", &nova) >= 0 && nova != NULL)
        return false;
    DWORD flags = 0;
    if (!ReadXexSystemFlags(path, &flags) || (flags & XEX_PRIVILEGE_INSECURE_SOCKETS_BIT) != 0)
        return false;
    dprintf("[launch] %s lacks the insecure sockets privilege (flags %08lX), sockpatch is off\n", path, flags);
    return true;
}

bool DashLaunchLoaded()
{
    HANDLE dashLaunch = NULL;
    return XexGetModuleHandle("launch.xex", &dashLaunch) >= 0 && dashLaunch != NULL;
}

// The kernel's record of a loaded module (LDR_DATA_TABLE_ENTRY), as far as
// its full path: FullDllName, a counted UTF-16 string, sits after the three
// list links and the image's header, base and size.
struct LoadedModuleRecord
{
    LIST_ENTRY links[3];
    PVOID ntHeaders;     // 0x18
    PVOID imageBase;     // 0x1C
    DWORD sizeOfNtImage; // 0x20
    USHORT fullNameLength;    // 0x24, in bytes
    USHORT fullNameMaxLength; // 0x26
    PWSTR fullName;           // 0x28
};

// This module's own path, as the kernel names it (a device path, on a drive
// that can be named in an ASCII path).
static bool OwnModulePath(char *out, size_t outSize)
{
    out[0] = '\0';
    // A NULL name is the title's own executable; default.xex, as it's
    // shipped, in case the kernel doesn't take NULL.
    HANDLE self = NULL;
    if (XexGetModuleHandle(NULL, &self) < 0 || self == NULL)
    {
        self = NULL;
        if (XexGetModuleHandle("default.xex", &self) < 0 || self == NULL)
            return false;
    }
    const LoadedModuleRecord *record = (const LoadedModuleRecord *)self;
    if (record->fullName == NULL || record->fullNameLength == 0)
        return false;
    const size_t chars = record->fullNameLength / sizeof(WCHAR);
    if (chars + 1 > outSize)
        return false;
    for (size_t i = 0; i < chars; ++i)
    {
        const WCHAR c = record->fullName[i];
        if (c == 0 || c > 0x7E)
            return false; // a path DashLaunch reads is ASCII
        out[i] = (char)c;
    }
    out[chars] = '\0';
    return true;
}

// The drives Omni360 can run from, by the kernel's device path or the drive
// alias: where files go ("Hdd1:"), and the device DashLaunch starts from.
static const char *const kOwnDrives[][3] = {
    { "\\Device\\Harddisk0\\Partition1", "Hdd1:", "\\Device\\Harddisk0\\Partition1" },
    { "\\Device\\Mass0", "Usb0:", "\\Device\\Mass0" },
    { "\\Device\\Mass1", "Usb1:", "\\Device\\Mass1" },
    { "\\Device\\Mass2", "Usb2:", "\\Device\\Mass2" },
    { "Hdd:", "Hdd1:", "\\Device\\Harddisk0\\Partition1" },
    { "Hdd1:", "Hdd1:", "\\Device\\Harddisk0\\Partition1" },
    { "Usb:", "Usb0:", "\\Device\\Mass0" },
    { "Usb0:", "Usb0:", "\\Device\\Mass0" },
    { "Usb1:", "Usb1:", "\\Device\\Mass1" },
    { "Usb2:", "Usb2:", "\\Device\\Mass2" },
};

void OwnDataFolder(char *out, size_t outSize, bool device)
{
    char own[512] = "";
    OwnModulePath(own, sizeof(own));
    const char *alias = "Hdd1:";
    const char *deviceRoot = "\\Device\\Harddisk0\\Partition1";
    for (int i = 0; i < sizeof(kOwnDrives) / sizeof(kOwnDrives[0]); ++i)
    {
        const size_t len = strlen(kOwnDrives[i][0]);
        if (_strnicmp(own, kOwnDrives[i][0], len) == 0 && (own[len] == '\\' || own[len] == '\0'))
        {
            alias = kOwnDrives[i][1];
            deviceRoot = kOwnDrives[i][2];
            break;
        }
    }
    _snprintf(out, outSize, "%s\\Omni360", device ? deviceRoot : alias);
    out[outSize - 1] = '\0';
}

void OwnDataPath(const char *name, char *out, size_t outSize, bool device)
{
    char folder[512];
    OwnDataFolder(folder, sizeof(folder), device);
    _snprintf(out, outSize, "%s\\%s", folder, name);
    out[outSize - 1] = '\0';
}

bool OwnXexPath(char *out, size_t outSize)
{
    if (!OwnModulePath(out, outSize))
    {
        out[0] = '\0';
        return false;
    }
    // Only a path on a drive DashLaunch can start from - not a disc, or
    // "game:" with no device behind it.
    for (int i = 0; i < sizeof(kDashLaunchDrives) / sizeof(kDashLaunchDrives[0]); ++i)
    {
        const size_t len = strlen(kDashLaunchDrives[i][0]);
        if (_strnicmp(out, kDashLaunchDrives[i][0], len) == 0 && (out[len] == '\\' || out[len] == '\0'))
        {
            dprintf("[launch] Omni360 runs from %s\n", out);
            // In the names launch.ini is usually written with, as people
            // write it by hand and the Setup Guide shows: "Hdd:\..." rather
            // than the device path.
            static const char *const kShort[][2] = { { "\\Device\\Harddisk0\\Partition1", "Hdd:" },
                                                     { "\\Device\\Mass0", "Usb:" },
                                                     { "\\Device\\Mass1", "Usb1:" },
                                                     { "\\Device\\Mass2", "Usb2:" } };
            for (int k = 0; k < sizeof(kShort) / sizeof(kShort[0]); ++k)
            {
                const size_t kl = strlen(kShort[k][0]);
                if (_strnicmp(out, kShort[k][0], kl) == 0 && out[kl] == '\\')
                {
                    std::string shorter = std::string(kShort[k][1]) + (out + kl);
                    _snprintf(out, outSize, "%s", shorter.c_str());
                    out[outSize - 1] = '\0';
                    break;
                }
            }
            return true;
        }
    }
    dprintf("[launch] Omni360 runs from %s - not a drive DashLaunch starts from\n", out);
    out[0] = '\0';
    return false;
}

// launch.ini's Default=. Empty if there's none.
static void ReadDashLaunchDefault(char *out, size_t outSize)
{
    ReadLaunchIniValue("Paths", "Default", out, outSize, NULL);
}

bool DashLaunchDefault(char *out, size_t outSize)
{
    ReadDashLaunchDefault(out, outSize);
    return out[0] != '\0';
}

bool SetDashLaunchDefault(const char *path)
{
    return SetLaunchIniValue("Paths", "Default", path, true);
}

DashLaunchSettingState DashLaunchSetting(const char *key)
{
    HANDLE dashLaunch = NULL;
    if (XexGetModuleHandle("launch.xex", &dashLaunch) < 0 || dashLaunch == NULL)
        return DASHLAUNCH_SETTING_NO_DASHLAUNCH;
    char value[64];
    bool iniFound = false;
    if (!ReadLaunchIniValue("Settings", key, value, sizeof(value), &iniFound))
        return iniFound ? DASHLAUNCH_SETTING_OFF : DASHLAUNCH_SETTING_NO_INI; // DashLaunch's defaults are off
    return (_stricmp(value, "true") == 0 || _stricmp(value, "yes") == 0 || strcmp(value, "1") == 0)
               ? DASHLAUNCH_SETTING_ON
               : DASHLAUNCH_SETTING_OFF;
}

bool LivestrongOn()
{
    static int on = -1;
    if (on < 0)
        on = DashLaunchSetting("livestrong") == DASHLAUNCH_SETTING_ON ? 1 : 0;
    return on == 1;
}

bool DefaultDashboardIsOmni360()
{
    // Only DashLaunch reads launch.ini. Without it - a console on another
    // exploit - nothing redirects the end of a title, so there's no
    // default to find.
    HANDLE dashLaunch = NULL;
    if (XexGetModuleHandle("launch.xex", &dashLaunch) < 0 || dashLaunch == NULL)
    {
        dprintf("[launch] DashLaunch isn't loaded: Exit stays\n");
        return false;
    }

    char value[512];
    ReadDashLaunchDefault(value, sizeof(value));
    if (value[0] == '\0')
        return false;
    for (int i = 0; i < sizeof(kDashLaunchDrives) / sizeof(kDashLaunchDrives[0]); ++i)
    {
        const size_t len = strlen(kDashLaunchDrives[i][0]);
        if (_strnicmp(value, kDashLaunchDrives[i][0], len) != 0)
            continue;
        char path[600];
        _snprintf(path, sizeof(path), "%s%s", kDashLaunchDrives[i][1], value + len);
        path[sizeof(path) - 1] = '\0';
        const unsigned long titleId = XexFileTitleId(path);
        dprintf("[launch] the default, %s, is title %08lX\n", path, titleId);
        return titleId == OMNI360_TITLE_ID;
    }
    return false;
}

// ---------------------------------------------------------------------------
// The Guide plugin
// ---------------------------------------------------------------------------
//
// Loaded by DashLaunch, which every console running Omni360 has: launch.xex
// exports "start a system module" (ordinal 2 - DL_ORDINALS_STARTSYSMOD),
// returning the kernel loader's NTSTATUS. Two ways that didn't work first:
// - the kernel's XexLoadImage from this title's thread: access denied
//   (C0000022);
// - XexLoadImageFromMemory on a system thread of our own: the thread was
//   made but never ran, and outlived Omni360 pointing into its memory.
// DashLaunch's code stays loaded, so nothing is left pointing at ours.
//
// It wants a device path, and game: is only this title's name for its
// folder, so the plugin is copied to a place whose device is known first.

typedef DWORD (*DLaunchStartSysModuleFn)(char *modulePath);
#define DL_ORDINAL_START_SYS_MODULE 2

#define GUIDE_PLUGIN_SECTION "guide" // the plugin, inside Omni360's own XEX (XboxTLS2.vcxproj)
#define GUIDE_PLUGIN_NAME   "Omni360Guide.xex"
// Markers beside it, for the plugin (GuidePlugin/main.cpp's names): leave the
// Guide alone, and the Avatar Editor was opened from here.
#define GUIDE_PLUGIN_NO_GUIDE "Omni360Guide.noguide"
#define AVATAR_RETURN_FILE    "AvatarReturn"

struct GuidePluginLoad
{
    DLaunchStartSysModuleFn start;
    char path[128];
    volatile LONG status;
    volatile LONG done;
};

// On a thread of this title's: if DashLaunch never answers, the thread goes
// when Omni360 does, rather than being left behind in the system.
static DWORD WINAPI GuidePluginLoadEntry(LPVOID parameter)
{
    GuidePluginLoad *job = (GuidePluginLoad *)parameter;
    const DWORD status = job->start(job->path);
    InterlockedExchange(&job->status, (LONG)status);
    InterlockedExchange(&job->done, 1);
    return 0;
}

// The plugin, from inside Omni360's XEX, to the folder beside Omni360's own
// files - unless the one there is the same already, so it isn't rewritten
// every start.
static bool WriteGuidePlugin()
{
    PVOID data = NULL;
    ULONG size = 0;
    if (!XGetModuleSection(GetModuleHandle(NULL), GUIDE_PLUGIN_SECTION, &data, &size) || data == NULL || size == 0)
    {
        dprintf("[guide] this build has no plugin inside it\n");
        return false;
    }

    char folder[512], copy[600];
    OwnDataFolder(folder, sizeof(folder), false);
    OwnDataPath(GUIDE_PLUGIN_NAME, copy, sizeof(copy), false);
    FILE *in = NULL;
    if (fopen_s(&in, copy, "rb") == 0 && in != NULL)
    {
        // The same bytes? Then it's this version, written before.
        bool same = true;
        unsigned char buffer[16 * 1024];
        ULONG at = 0;
        size_t got;
        while (same && (got = fread(buffer, 1, sizeof(buffer), in)) > 0)
        {
            same = at + got <= size && memcmp(buffer, (const unsigned char *)data + at, got) == 0;
            at += (ULONG)got;
        }
        fclose(in);
        if (same && at == size)
            return true;
    }

    CreateDirectoryA(folder, NULL);
    FILE *out = NULL;
    if (fopen_s(&out, copy, "wb") != 0 || out == NULL)
    {
        dprintf("[guide] couldn't write %s\n", copy);
        return false;
    }
    const bool ok = fwrite(data, 1, size, out) == size && fclose(out) == 0;
    if (!ok)
        dprintf("[guide] couldn't write the plugin to %s\n", copy);
    else
        dprintf("[guide] wrote the plugin to %s (%lu bytes)\n", copy, (unsigned long)size);
    return ok;
}

// DashLaunch's StartSysModule on devicePath, on a thread of this title's, for
// up to 5 s. False if DashLaunch isn't there or didn't answer; else its
// NTSTATUS in *status.
bool StartSystemModule(const char *devicePath, DWORD *status, const char *tag)
{
    HANDLE dashLaunch = NULL;
    PVOID address = NULL;
    if (XexGetModuleHandle("launch.xex", &dashLaunch) < 0 || dashLaunch == NULL ||
        XexGetProcedureAddress(dashLaunch, DL_ORDINAL_START_SYS_MODULE, &address) < 0 || address == NULL)
    {
        dprintf("[%s] DashLaunch isn't loaded, or has no export %d\n", tag, DL_ORDINAL_START_SYS_MODULE);
        return false;
    }

    static GuidePluginLoad job; // the thread may outlive a timed-out wait
    if (job.start != NULL && job.done == 0)
    {
        dprintf("[%s] an earlier load is still waiting on DashLaunch\n", tag);
        return false;
    }
    job.start = (DLaunchStartSysModuleFn)address;
    _snprintf(job.path, sizeof(job.path), "%s", devicePath);
    job.path[sizeof(job.path) - 1] = '\0';
    job.status = 0;
    job.done = 0;

    HANDLE thread = CreateThread(NULL, 64 * 1024, GuidePluginLoadEntry, &job, 0, NULL);
    if (thread == NULL)
    {
        dprintf("[%s] couldn't start a thread to load %s\n", tag, devicePath);
        return false;
    }
    const DWORD started = GetTickCount();
    while (job.done == 0 && GetTickCount() - started < 5000)
        Sleep(10);
    CloseHandle(thread);
    if (job.done == 0)
    {
        dprintf("[%s] DashLaunch didn't answer within 5 s\n", tag);
        return false;
    }
    *status = (DWORD)job.status;
    return true;
}

GuidePluginResult LoadGuidePlugin(bool guide)
{
    char noGuide[600], pluginDevice[600];
    OwnDataPath(GUIDE_PLUGIN_NO_GUIDE, noGuide, sizeof(noGuide), false);
    OwnDataPath(GUIDE_PLUGIN_NAME, pluginDevice, sizeof(pluginDevice), true);
    // Wanted for the Guide: the plugin takes it on, now or once loaded.
    if (guide)
        DeleteFileA(noGuide);
    HANDLE loaded = NULL;
    if (XexGetModuleHandle((PSZ)GUIDE_PLUGIN_NAME, &loaded) >= 0 && loaded != NULL)
    {
        dprintf("[guide] the plugin is loaded already (%p)\n", loaded);
        return GUIDE_PLUGIN_ALREADY;
    }
    // Aurora's own Guide plugin already has the Guide's Home tab: leave it be
    // (the plugin checks too, so for the Avatar Editor alone it's fine).
    HANDLE nova = NULL;
    if (guide && XexGetModuleHandle("Nova.xex", &nova) >= 0 && nova != NULL)
    {
        dprintf("[guide] Aurora's Nova is loaded - not adding ours\n");
        return GUIDE_PLUGIN_NOVA;
    }

    HANDLE dashLaunch = NULL;
    if (XexGetModuleHandle("launch.xex", &dashLaunch) < 0 || dashLaunch == NULL)
    {
        dprintf("[guide] DashLaunch isn't loaded: no plugin\n");
        return GUIDE_PLUGIN_NO_DASHLAUNCH;
    }
    if (!WriteGuidePlugin())
        return GUIDE_PLUGIN_FAILED;
    if (!guide)
    {
        FILE *marker = NULL;
        if (fopen_s(&marker, noGuide, "wb") == 0 && marker != NULL)
            fclose(marker);
    }

    DWORD status = 0;
    if (!StartSystemModule(pluginDevice, &status, "guide"))
        return GUIDE_PLUGIN_FAILED;
    loaded = NULL;
    XexGetModuleHandle((PSZ)GUIDE_PLUGIN_NAME, &loaded);
    dprintf("[guide] DashLaunch loading %s: status %08lX, now loaded: %s (%p)\n", pluginDevice,
            (unsigned long)status, loaded != NULL ? "yes" : "no", loaded);
    return loaded != NULL ? GUIDE_PLUGIN_LOADED : GUIDE_PLUGIN_FAILED;
}

// The Avatar Editor is a system file, as the XNA launcher is, beside its
// language packs (L.AvatarEditor.xex.*.xzp) - seen on a 17559 console,
// 2026-12-08. Booted as that is, its folder as the mount, so it finds them.
#define AVATAR_EDITOR_FOLDER "\\Device\\Harddisk0\\SystemExtPartition\\20449700"
#define AVATAR_EDITOR_PATH   AVATAR_EDITOR_FOLDER "\\AvatarEditor.xex"

void ClearAvatarEditorReturn()
{
    char marker[600];
    OwnDataPath(AVATAR_RETURN_FILE, marker, sizeof(marker), false);
    DeleteFileA(marker);
}

void LaunchAvatarEditor(bool guideHome)
{
    // The way back: the marker, then the plugin that reads it.
    char folder[512], markerPath[600];
    OwnDataFolder(folder, sizeof(folder), false);
    OwnDataPath(AVATAR_RETURN_FILE, markerPath, sizeof(markerPath), false);
    CreateDirectoryA(folder, NULL);
    FILE *marker = NULL;
    if (fopen_s(&marker, markerPath, "wb") == 0 && marker != NULL)
        fclose(marker);
    const GuidePluginResult plugin = LoadGuidePlugin(guideHome);
    if (plugin != GUIDE_PLUGIN_LOADED && plugin != GUIDE_PLUGIN_ALREADY)
        dprintf("[launch] no Guide plugin (%d): the Avatar Editor will go back to the Xbox Dashboard\n", (int)plugin);

    dprintf("[launch] the Avatar Editor\n");
    FinishLibraryCacheWrite(5000);
    LogFlush();
    const XamLoaderLaunchTitleFn launchTitle = FindLoaderLaunchTitle();
    if (launchTitle != NULL)
        launchTitle(AVATAR_EDITOR_PATH, AVATAR_EDITOR_FOLDER, NULL, 0);
    XLaunchNewImage(AVATAR_EDITOR_PATH, 0);
    DeleteFileA(markerPath);
    dprintf("[launch] the loader refused the Avatar Editor\n");
}
