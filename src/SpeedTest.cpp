/*
FILE : SpeedTest.cpp
PROJECT : Omni360
DESCRIPTION : Settings' Speed test - see SpeedTest.h.

The measuring runs on a thread of its own, on a connection's core (hardware
thread 4), while the UI thread draws its progress. Every transfer counts its
bytes into a slot; a measurement leaves out the first moments (connecting,
TLS handshakes) and times the bytes after, over MEASURE_MS.
*/

#include <xtl.h> // first: GameListUI.h uses its types
#include <winsockx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#include "SpeedTest.h"
#include "Strings.h" // Tr() - every string the UI shows
#include "GameListUI.h"   // the progress and list dialogs, PollUiInput
#include "UiSound.h"
#include "downloadFile.h" // httpRequestHTTPS
#include "dns.h"
#include "OutputConsole.h"
#include "XboxTLS.h"       // XboxTLS_SetThreadSuites
#include "PcHelper.h"      // PcHelperSetThreadBypass
#include "Launch.h"        // DashLaunchSetting: liveblock, livestrong
#include "ClockSync.h"     // QueryClockOffset
#include "ConsoleModel.h"  // the 360 S and E: Wi-Fi built in, 2.4 GHz only
#include "inc\bearssl.h"

#define WARMUP_MAX_MS   5000  // waiting for every connection's first byte, at most
#define MEASURE_MS      10000
#define DECRYPT_MS      2000  // per cipher
#define MAX_SLOTS       ARCHIVE_CONNECTIONS
#define PAUSE_MS        3000  // between archive.org runs, so one's connections are gone before the next's
// An archive.org connection's longest wait for data. The HTTPS client only
// hears Stop when data arrives, so with its usual 2 minutes one stalled
// connection held the test that long; nothing slower than this counts anyway.
#define ARCHIVE_IO_TIMEOUT_MS 6000
#define STOP_WAIT_MS    1500  // after B, how long the dialog waits before the rest stops out of sight
#define RECV_CHUNK      (64 * 1024)
#define RECV_BUFFER     (4 * 1024 * 1024) // as XboxTLS asks for, so the two compare
#define XBOX_SO_BYPASS_SECURITY 0x5801

// Two plain-HTTP files - archive.org doesn't serve plain HTTP, its servers
// send everything to HTTPS. CacheFly's is on a CDN, so it's near wherever the
// console is; thinkbroadband's is in the UK, as far from a US console as
// archive.org's servers in California, or further. A connection carries at
// most its receive window per round trip, so if the console's TCP keeps its
// window small, the far one is slower however fast the line is - which would
// say distance, not archive.org, is what holds a download back.
enum PlainHost
{
    PLAIN_NEAR,
    PLAIN_FAR,
    PLAIN_COUNT
};
static const char *const kPlainHosts[PLAIN_COUNT] = { "cachefly.cachefly.net", "ipv4.download.thinkbroadband.com" };
static const char *const kPlainPaths[PLAIN_COUNT] = { "/100mb.test", "/1GB.zip" };

// Deadpool's RAR: 8.4GB, so no connection reaches its end in 10 seconds.
#define ARCHIVE_TEST_URL "https://archive.org/download/XBOX_360_1/Deadpool%20%5BRF%5D.rar"
#define ARCHIVE_SLOT_SPAN (1000ULL * 1024 * 1024) // each connection's part of it

// The archive.org runs: one connection with the cipher the server picks
// (AES-GCM, from archive.org's storage servers) and with ChaCha20 forced -
// which shows whether decrypting is what holds a connection back - then 2,
// and last as downloads connect: ARCHIVE_CONNECTIONS, each with its share of
// what the line holds (ArchiveWindowKB).
enum ArchiveRun
{
    RUN_ONE_SERVER_CHOICE,
    RUN_ONE_CHACHA,
    RUN_TWO,
    RUN_AS_DOWNLOADS,
    RUN_COUNT
};
static const int kRunConnections[RUN_COUNT] = { 1, 1, 2, ARCHIVE_CONNECTIONS };
static const int kRunSuites[RUN_COUNT] = { XBOXTLS_SUITES_SERVER_CHOICE, XBOXTLS_SUITES_CHACHA,
                                           XBOXTLS_SUITES_DEFAULT, XBOXTLS_SUITES_DEFAULT };

// ---------------------------------------------------------------------------
// Every service the app talks to, tried once
// ---------------------------------------------------------------------------
//
// A slow download is one problem; a service that can't be reached at all is
// another, and the log only shows it as a scatter of failures (issue #25's
// "catalog.xboxlive.com: no such name" was DashLaunch's liveblock). Each host
// is looked up, connected to, and asked for something small - any HTTP
// answer, even an error, means the console got through.

enum ProbeKind
{
    PROBE_HTTPS,
    PROBE_HTTP, // the Xbox Live hosts the app asks over plain HTTP
    PROBE_NTP   // the time server, over UDP
};

// Hosts DashLaunch's livestrong answers "no such name" for. liveblock on its
// own doesn't touch them: with it on and livestrong off, every one of them
// connected (2026-12-01, a Corona on Wi-Fi) - it blocks Live's sign-in, not
// these. livestrong only works with liveblock on.
enum BlockedBy
{
    BLOCKED_BY_NOTHING,
    BLOCKED_BY_LIVESTRONG
};

struct Service
{
    const char *host;
    const char *path;
    ProbeKind kind;
    BlockedBy blockedBy;
};

static const Service kServices[] = {
    { "archive.org", "/robots.txt", PROBE_HTTPS, BLOCKED_BY_NOTHING },       // downloads, search, sign-in
    { "s3.us.archive.org", "/", PROBE_HTTPS, BLOCKED_BY_NOTHING },           // checking the keys
    { "api.github.com", "/zen", PROBE_HTTPS, BLOCKED_BY_NOTHING },           // updates, featured, trainers
    { "raw.githubusercontent.com", "/JustGillin/omni360/master/featured.json", PROBE_HTTPS,
      BLOCKED_BY_NOTHING },                                                  // the service check, Original Xbox art
    { "github.com", "/robots.txt", PROBE_HTTPS, BLOCKED_BY_NOTHING },        // downloading an update
    { "xboxunity.net", "/", PROBE_HTTPS, BLOCKED_BY_NOTHING },               // covers, title updates
    { "consolemods.org", "/robots.txt", PROBE_HTTPS, BLOCKED_BY_NOTHING },   // the homebrew store
    { "images.launchbox-app.com", "/", PROBE_HTTPS, BLOCKED_BY_NOTHING },    // store art
    { "catalog.xboxlive.com", "/", PROBE_HTTP, BLOCKED_BY_LIVESTRONG },       // game details
    { "image.xboxlive.com", "/", PROBE_HTTP, BLOCKED_BY_LIVESTRONG },         // icons, achievements
    { "download.xbox.com", "/", PROBE_HTTP, BLOCKED_BY_LIVESTRONG },         // box art, screenshots
    { "www.xbox.com", "/robots.txt", PROBE_HTTPS, BLOCKED_BY_LIVESTRONG },   // the wallpaper list
    { "assets.xboxservices.com", "/", PROBE_HTTPS, BLOCKED_BY_NOTHING },     // wallpapers; livestrong leaves it be
    { "pool.ntp.org", NULL, PROBE_NTP, BLOCKED_BY_NOTHING },                 // setting the clock
};
#define SERVICE_COUNT (sizeof(kServices) / sizeof(kServices[0]))

enum ProbeResult
{
    PROBE_CONNECTED,
    PROBE_NAME_NOT_FOUND, // what liveblock and livestrong answer
    PROBE_DNS_NO_ANSWER,
    PROBE_COULDNT_CONNECT,
    PROBE_SECURE_FAILED,  // connected, but no HTTPS answer: TLS, or the clock
    PROBE_NO_REPLY        // connected (or sent, for NTP), and nothing came back
};

struct SetupResults
{
    DWORD link;               // XNetGetEthernetLinkStatus
    ConsoleBoard board;       // from the SMC
    DashLaunchSettingState liveblock, livestrong;
    bool clockChecked;
    long long clockOffset;    // seconds, positive when the console is behind
    ProbeResult probe[SERVICE_COUNT];
    DWORD probeMs[SERVICE_COUNT];
    int archiveDrops;         // archive.org connections the server dropped during the runs
};
static SetupResults g_setup;

struct SpeedResults
{
    double plain;           // MB/s from the near server; negative: failed
    double plainFar;        // and from the far one
    double chacha, gcm;     // MB/s on one core; negative: not run
    double archive[RUN_COUNT];       // MB/s; negative: not run or failed
    unsigned short suite[RUN_COUNT]; // what the first connection settled on
    double helper;          // MB/s from the PC helper's /speed; negative: not run or failed
    bool helperTooOld;      // it answered, but has no /speed - an older helper
};

// The paired PC helper, when it's running and in use - its own run, over the
// local network, from data it holds in memory: never the archive.org file,
// which it would set about downloading.
#define HELPER_CONNECTIONS 2
#define HELPER_SPEED_BYTES "1073741824" // a request's worth; asked for again until the test stops
static char g_helperHost[64];
static unsigned short g_helperPort;
static char g_helperToken[64];
static bool g_helperOn;

static SpeedResults g_results;
static CRITICAL_SECTION g_lock;
static char g_phase[96];
static int g_step, g_steps;
static double g_live;              // MB/s over the last half second
static volatile long g_cancel;     // B on the progress screen
static volatile long g_finished;
static volatile long g_stopTransfers;
static volatile unsigned long long g_slotBytes[MAX_SLOTS];
static int g_slotStatus[MAX_SLOTS];            // how each archive.org connection's request ended
static unsigned short g_slotSuite[MAX_SLOTS];  // and the cipher suite it used
static int g_archiveSuites;                    // XBOXTLS_SUITES_* for the run
static const char *g_auth;
static char g_scratchDrive[16];
static HANDLE g_stoppingWorker;    // a stopped test still closing its connections, or NULL

static const double MB = 1024.0 * 1024.0;

static void QuietPrint(const char *format, ...)
{
}

static void EnsureLock()
{
    static bool initialized = false;
    if (!initialized)
    {
        InitializeCriticalSection(&g_lock);
        initialized = true;
    }
}

static void SetPhase(const char *phase)
{
    EnterCriticalSection(&g_lock);
    _snprintf(g_phase, sizeof(g_phase), "%s", phase);
    g_phase[sizeof(g_phase) - 1] = '\0';
    g_step++;
    g_live = 0.0;
    LeaveCriticalSection(&g_lock);
    dprintf("[speedtest] %s\n", phase);
}

static bool Cancelled()
{
    return InterlockedCompareExchange(&g_cancel, 0, 0) != 0;
}

static unsigned long long SlotTotal(int slots)
{
    unsigned long long total = 0;
    for (int i = 0; i < slots; ++i)
        total += g_slotBytes[i];
    return total;
}

// The transfers are running: waits for every slot's first byte (or
// WARMUP_MAX_MS), then times MEASURE_MS. Returns MB/s, or -1 if nothing came.
static DWORD g_measureMs = MEASURE_MS; // first setup's check measures for less

static double Measure(int slots)
{
    const DWORD start = GetTickCount();
    for (;;)
    {
        bool all = true;
        for (int i = 0; i < slots; ++i)
            all = all && g_slotBytes[i] > 0;
        if (all || GetTickCount() - start >= WARMUP_MAX_MS || Cancelled())
            break;
        Sleep(50);
    }

    const DWORD from = GetTickCount();
    const unsigned long long base = SlotTotal(slots);
    unsigned long long lastBytes = base;
    DWORD lastAt = from;
    while (GetTickCount() - from < g_measureMs && !Cancelled())
    {
        Sleep(500);
        const DWORD now = GetTickCount();
        const unsigned long long bytes = SlotTotal(slots);
        EnterCriticalSection(&g_lock);
        g_live = (now > lastAt) ? (bytes - lastBytes) / MB * 1000.0 / (now - lastAt) : 0.0;
        LeaveCriticalSection(&g_lock);
        lastBytes = bytes;
        lastAt = now;
    }

    const DWORD ms = GetTickCount() - from;
    const unsigned long long got = SlotTotal(slots) - base;
    InterlockedExchange(&g_stopTransfers, 1);
    if (got == 0 || ms == 0)
        return -1.0;
    return got / MB * 1000.0 / ms;
}

// ---------------------------------------------------------------------------
// 1. The network, with no encryption
// ---------------------------------------------------------------------------

// Connects to host:port. INVALID_SOCKET if it can't. With logDetails, logs
// how long connecting took - one round trip, so how far away it is - and the
// receive buffer the console actually gave the socket, against what it asked.
static SOCKET ConnectPlain(const char *host, unsigned short port, bool logDetails)
{
    char ip[64] = "";
    if (inet_addr(host) != INADDR_NONE)
        _snprintf(ip, sizeof(ip), "%s", host); // an address already - the PC helper's
    else if (!ResolveDNS(host, ip, sizeof(ip)) && searchDnsCache(host, ip, sizeof(ip)) != 0)
        return INVALID_SOCKET;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return s;

    BOOL yes = TRUE;
    int recvBuffer = RECV_BUFFER;
    DWORD timeoutMs = 5000;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (PCSTR)&recvBuffer, sizeof(recvBuffer));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (PCSTR)&timeoutMs, sizeof(timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (PCSTR)&timeoutMs, sizeof(timeoutMs));

    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = inet_addr(ip);
    const DWORD started = GetTickCount();
    if (connect(s, (sockaddr *)&sa, sizeof(sa)) == SOCKET_ERROR)
    {
        closesocket(s);
        return INVALID_SOCKET;
    }

    if (logDetails)
    {
        int granted = 0, size = sizeof(granted);
        getsockopt(s, SOL_SOCKET, SO_RCVBUF, (char *)&granted, &size);
        dprintf("[speedtest] %s (%s): connected in %lu ms; receive buffer %d KB (asked for %d KB)\n", host, ip,
                GetTickCount() - started, granted / 1024, RECV_BUFFER / 1024);
    }
    return s;
}

struct PlainArgs
{
    int host; // PLAIN_*
    bool failed;
    bool logged; // its connection details, once
};

// Fetches the file over and over until told to stop - the console may get
// through 100MB in under 10 seconds.
static DWORD WINAPI PlainEntry(LPVOID param)
{
    PlainArgs *a = (PlainArgs *)param;
    char *buffer = (char *)malloc(RECV_CHUNK);
    int failures = 0;

    while (buffer != NULL && !InterlockedCompareExchange(&g_stopTransfers, 0, 0) && failures < 3)
    {
        SOCKET s = ConnectPlain(kPlainHosts[a->host], 80, !a->logged);
        a->logged = true;
        if (s == INVALID_SOCKET)
        {
            failures++;
            Sleep(300);
            continue;
        }

        char request[256];
        int len = _snprintf(request, sizeof(request),
                            "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Omni360\r\nConnection: close\r\n\r\n",
                            kPlainPaths[a->host], kPlainHosts[a->host]);
        bool any = false;
        if (len > 0 && send(s, request, len, 0) == len)
        {
            int got;
            while (!InterlockedCompareExchange(&g_stopTransfers, 0, 0) && (got = recv(s, buffer, RECV_CHUNK, 0)) > 0)
            {
                g_slotBytes[0] += (unsigned long long)got;
                any = true;
            }
        }
        closesocket(s);
        if (!any)
            failures++;
    }

    a->failed = (failures >= 3 && g_slotBytes[0] == 0);
    free(buffer);
    return 0;
}

// XNet and Winsock, for the plain tests and the archive.org round trip:
// counted, like httpRequestHTTPS's.
static bool NetUp()
{
    XNetStartupParams xnsp;
    memset(&xnsp, 0, sizeof(xnsp));
    xnsp.cfgSizeOfStruct = sizeof(xnsp);
    xnsp.cfgFlags = XNET_STARTUP_BYPASS_SECURITY;
    if (XNetStartup(&xnsp) != 0)
        return false;
    WSADATA wsadata;
    if (WSAStartup(MAKEWORD(2, 2), &wsadata) != 0)
    {
        XNetCleanup();
        return false;
    }
    return true;
}

static void NetDown()
{
    WSACleanup();
    XNetCleanup();
}

static double TestPlain(int host)
{
    if (!NetUp())
        return -1.0;

    g_slotBytes[0] = 0;
    InterlockedExchange(&g_stopTransfers, 0);
    PlainArgs args = { host, false, false };
    double rate = -1.0;
    HANDLE t = CreateThread(NULL, 64 * 1024, PlainEntry, &args, CREATE_SUSPENDED, NULL);
    if (t != NULL)
    {
        XSetThreadProcessor(t, 1); // a download connection's core
        ResumeThread(t);
        rate = Measure(1);
        WaitForSingleObject(t, INFINITE);
        CloseHandle(t);
    }
    if (rate < 0.0)
        dprintf("[speedtest] %s didn't answer\n", kPlainHosts[host]);

    NetDown();
    return rate;
}

// ---------------------------------------------------------------------------
// The PC helper, over the local network
// ---------------------------------------------------------------------------

static volatile long g_helperOld; // a connection was answered 404: no /speed

static DWORD WINAPI HelperEntry(LPVOID param)
{
    const int slot = (int)(INT_PTR)param;
    char *buffer = (char *)malloc(RECV_CHUNK);
    int failures = 0;
    while (buffer != NULL && !InterlockedCompareExchange(&g_stopTransfers, 0, 0) && failures < 3 &&
           !InterlockedCompareExchange(&g_helperOld, 0, 0))
    {
        SOCKET s = ConnectPlain(g_helperHost, g_helperPort, slot == 0 && failures == 0);
        if (s == INVALID_SOCKET)
        {
            failures++;
            Sleep(300);
            continue;
        }
        char request[256];
        const int len = _snprintf(request, sizeof(request),
                                  "GET /speed?bytes=" HELPER_SPEED_BYTES "&t=%s HTTP/1.1\r\nHost: %s\r\n"
                                  "Connection: close\r\n\r\n",
                                  g_helperToken, g_helperHost);
        bool any = false, first = true;
        if (len > 0 && send(s, request, len, 0) == len)
        {
            int got;
            while (!InterlockedCompareExchange(&g_stopTransfers, 0, 0) && (got = recv(s, buffer, RECV_CHUNK, 0)) > 0)
            {
                if (first)
                {
                    // An older helper has no /speed: it says so in its first line.
                    first = false;
                    if (got >= 12 && strncmp(buffer, "HTTP/1.", 7) == 0 && strncmp(buffer + 9, "200", 3) != 0)
                    {
                        if (strncmp(buffer + 9, "404", 3) == 0)
                            InterlockedExchange(&g_helperOld, 1);
                        dprintf("[speedtest] the PC helper answered %.12s\n", buffer);
                        break;
                    }
                }
                g_slotBytes[slot] += (unsigned long long)got;
                any = true;
            }
        }
        closesocket(s);
        if (!any)
            failures++;
    }
    free(buffer);
    return 0;
}

// The paired helper's address, from "http://192.168.1.20:36061", into
// g_helperHost and g_helperPort. False when it isn't paired, in use and
// running.
static bool LoadHelperAddress()
{
    char helperUrl[64], helperName[64];
    if (!PcHelperUrl(helperUrl, sizeof(helperUrl), g_helperToken, sizeof(g_helperToken), helperName,
                     sizeof(helperName)))
        return false;
    const char *host = strstr(helperUrl, "://");
    host = host != NULL ? host + 3 : helperUrl;
    const char *colon = strchr(host, ':');
    const size_t n = colon != NULL ? (size_t)(colon - host) : strlen(host);
    if (n == 0 || n >= sizeof(g_helperHost))
        return false;
    memcpy(g_helperHost, host, n);
    g_helperHost[n] = '\0';
    g_helperPort = (unsigned short)(colon != NULL ? atoi(colon + 1) : 80);
    return true;
}

static double TestHelper()
{
    if (!NetUp())
        return -1.0;
    InterlockedExchange(&g_stopTransfers, 0);
    InterlockedExchange(&g_helperOld, 0);
    static const DWORD kCores[HELPER_CONNECTIONS] = { 1, 4 }; // a download's two connections'
    HANDLE threads[HELPER_CONNECTIONS];
    int started = 0;
    for (int i = 0; i < HELPER_CONNECTIONS; ++i)
    {
        g_slotBytes[i] = 0;
        threads[started] = CreateThread(NULL, 64 * 1024, HelperEntry, (LPVOID)(INT_PTR)i, CREATE_SUSPENDED, NULL);
        if (threads[started] == NULL)
            continue;
        XSetThreadProcessor(threads[started], kCores[i]);
        ResumeThread(threads[started]);
        started++;
    }
    const double rate = started > 0 ? Measure(HELPER_CONNECTIONS) : -1.0;
    InterlockedExchange(&g_stopTransfers, 1);
    for (int i = 0; i < started; ++i)
    {
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
    }
    NetDown();
    g_results.helperTooOld = InterlockedCompareExchange(&g_helperOld, 0, 0) != 0;
    return g_results.helperTooOld ? -1.0 : rate;
}

// ---------------------------------------------------------------------------
// 0. Each service, once
// ---------------------------------------------------------------------------

static const char *ProbeName(ProbeResult r)
{
    switch (r)
    {
    case PROBE_CONNECTED: return "connected";
    case PROBE_NAME_NOT_FOUND: return "the DNS server says there's no such name";
    case PROBE_DNS_NO_ANSWER: return "no answer from the DNS server";
    case PROBE_COULDNT_CONNECT: return "couldn't connect";
    case PROBE_SECURE_FAILED: return "connected, but the secure connection failed";
    default: return "connected, but no reply";
    }
}

// A TCP connection to an address already looked up, with 5-second timeouts.
static SOCKET ConnectIp(const char *ip, unsigned short port)
{
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return s;
    BOOL yes = TRUE;
    DWORD timeoutMs = 5000;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (PCSTR)&timeoutMs, sizeof(timeoutMs));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (PCSTR)&timeoutMs, sizeof(timeoutMs));
    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(port);
    sa.sin_addr.s_addr = inet_addr(ip);
    if (connect(s, (sockaddr *)&sa, sizeof(sa)) == SOCKET_ERROR)
    {
        closesocket(s);
        return INVALID_SOCKET;
    }
    return s;
}

// The first line of a plain-HTTP answer to GET path: "HTTP/1.1 404 ..." is a
// server that's there, whatever it thinks of the request.
static bool PlainHttpAnswers(SOCKET s, const char *host, const char *path, int *status)
{
    char request[256];
    const int len = _snprintf(request, sizeof(request),
                              "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Xbox Live Client/2.0.17559.0\r\n"
                              "Connection: close\r\n\r\n",
                              path, host);
    if (len <= 0 || send(s, request, len, 0) != len)
        return false;
    char reply[64];
    int got = 0, n;
    while (got < 12 && (n = recv(s, reply + got, sizeof(reply) - 1 - got, 0)) > 0)
        got += n;
    if (got < 12 || strncmp(reply, "HTTP/1.", 7) != 0)
        return false;
    *status = atoi(reply + 9);
    return true;
}

static ProbeResult ProbeService(const Service &svc, int *httpStatus)
{
    *httpStatus = 0;
    if (svc.kind == PROBE_NTP)
    {
        // Looked up first, so a missing name is told apart from no reply.
        char ip[64];
        const DnsResult dns = ResolveDNSWhy(svc.host, ip, sizeof(ip));
        if (dns != DNS_RESOLVED)
            return dns == DNS_NO_SUCH_NAME ? PROBE_NAME_NOT_FOUND
                   : dns == DNS_NO_ANSWER  ? PROBE_DNS_NO_ANSWER
                                           : PROBE_COULDNT_CONNECT;
        g_setup.clockChecked = QueryClockOffset(&g_setup.clockOffset);
        return g_setup.clockChecked ? PROBE_CONNECTED : PROBE_NO_REPLY;
    }

    char ip[64];
    const DnsResult dns = ResolveDNSWhy(svc.host, ip, sizeof(ip));
    if (dns == DNS_NO_SUCH_NAME)
        return PROBE_NAME_NOT_FOUND;
    if (dns == DNS_NO_ANSWER)
        return PROBE_DNS_NO_ANSWER;
    if (dns != DNS_RESOLVED)
        return PROBE_COULDNT_CONNECT;

    SOCKET s = ConnectIp(ip, svc.kind == PROBE_HTTP ? 80 : 443);
    if (s == INVALID_SOCKET)
        return PROBE_COULDNT_CONNECT;
    if (svc.kind == PROBE_HTTP)
    {
        const bool answered = PlainHttpAnswers(s, svc.host, svc.path, httpStatus);
        closesocket(s);
        return answered ? PROBE_CONNECTED : PROBE_NO_REPLY;
    }
    closesocket(s); // TCP gets through; now the whole HTTPS request

    char url[192];
    _snprintf(url, sizeof(url), "https://%s%s", svc.host, svc.path);
    url[sizeof(url) - 1] = '\0';
    // Room for a page whose server ignores the one-byte Range.
    static char body[32 * 1024];
    unsigned long long len = sizeof(body) - 1;
    int status = httpRequestHTTPS(url, HTTP_GET, NULL, "Range: bytes=0-0\r\n", "", body, &len, false, NULL, 0,
                                  QuietPrint);
    // Once more on no answer, as the keys check does: the first connection
    // to s3.us.archive.org offers ChaCha20, which it refuses, and the client
    // only offers every suite from the next one (XboxTLS_RefusedChacha).
    if (status <= 0)
    {
        len = sizeof(body) - 1;
        status = httpRequestHTTPS(url, HTTP_GET, NULL, "Range: bytes=0-0\r\n", "", body, &len, false, NULL, 0,
                                  QuietPrint);
    }
    *httpStatus = status;
    return status > 0 ? PROBE_CONNECTED : PROBE_SECURE_FAILED;
}

static void CheckSetup()
{
    g_setup.link = XNetGetEthernetLinkStatus();
    g_setup.board = GetConsoleBoard();
    g_setup.liveblock = DashLaunchSetting("liveblock");
    g_setup.livestrong = DashLaunchSetting("livestrong");
    static const char *const kSettingNames[] = { "DashLaunch isn't loaded", "no launch.ini", "off", "on" };
    dprintf("[speedtest] console: %s; network: %s; DashLaunch liveblock %s, livestrong %s\n",
            g_setup.board == BOARD_UNKNOWN ? "unknown board" : ConsoleBoardName(g_setup.board),
            !(g_setup.link & XNET_ETHERNET_LINK_ACTIVE) ? "no link"
            : (g_setup.link & XNET_ETHERNET_LINK_WIRELESS) ? "wireless" : "wired",
            kSettingNames[g_setup.liveblock], kSettingNames[g_setup.livestrong]);

    if (!NetUp())
    {
        for (size_t i = 0; i < SERVICE_COUNT; ++i)
            g_setup.probe[i] = PROBE_COULDNT_CONNECT;
        return;
    }
    XboxTLS_SetThreadIoTimeout(ARCHIVE_IO_TIMEOUT_MS);
    for (size_t i = 0; i < SERVICE_COUNT && !Cancelled(); ++i)
    {
        int status = 0;
        const DWORD started = GetTickCount();
        g_setup.probe[i] = ProbeService(kServices[i], &status);
        g_setup.probeMs[i] = GetTickCount() - started;
        if (status > 0)
            dprintf("[speedtest] %s: %s (HTTP %d, %lu ms)\n", kServices[i].host, ProbeName(g_setup.probe[i]), status,
                    g_setup.probeMs[i]);
        else
            dprintf("[speedtest] %s: %s (%lu ms)\n", kServices[i].host, ProbeName(g_setup.probe[i]),
                    g_setup.probeMs[i]);
    }
    NetDown();
    if (g_setup.clockChecked)
        dprintf("[speedtest] console clock: off by %lld s (positive: behind)\n", g_setup.clockOffset);
}

// ---------------------------------------------------------------------------
// 2. Decrypting, on one core
// ---------------------------------------------------------------------------

// Big, so not on the stack: only read for the implementations it picks.
static br_ssl_client_context g_sc;
static br_x509_minimal_context g_xc;

// A 16KB record at a time - TLS's largest - decrypted with the AEADs the
// download's TLS uses, as BearSSL's full client setup picks them.
static void TestDecrypt(double *outChacha, double *outGcm)
{
    *outChacha = *outGcm = -1.0;
    br_ssl_client_init_full(&g_sc, &g_xc, NULL, 0);

    const size_t RECORD = 16384;
    unsigned char *data = (unsigned char *)calloc(1, RECORD);
    if (data == NULL)
        return;
    unsigned char key[32] = {1}, iv[12] = {2}, aad[13] = {3}, tag[16];

    const br_chacha20_run ichacha = g_sc.eng.ichacha;
    const br_poly1305_run ipoly = g_sc.eng.ipoly;
    if (ichacha != NULL && ipoly != NULL && !Cancelled())
    {
        unsigned long long bytes = 0;
        const DWORD start = GetTickCount();
        while (GetTickCount() - start < DECRYPT_MS)
        {
            ipoly(key, iv, data, RECORD, aad, sizeof(aad), tag, ichacha, 0);
            bytes += RECORD;
        }
        *outChacha = bytes / MB * 1000.0 / (GetTickCount() - start);
    }

    const br_block_ctr_class *iaes = g_sc.eng.iaes_ctr;
    const br_ghash ighash = g_sc.eng.ighash;
    void *aes = (iaes != NULL) ? malloc(iaes->context_size) : NULL;
    if (aes != NULL && ighash != NULL && !Cancelled())
    {
        iaes->init((const br_block_ctr_class **)aes, key, 16);
        br_gcm_context gc;
        br_gcm_init(&gc, (const br_block_ctr_class **)aes, ighash);
        unsigned long long bytes = 0;
        const DWORD start = GetTickCount();
        while (GetTickCount() - start < DECRYPT_MS)
        {
            br_gcm_reset(&gc, iv, sizeof(iv));
            br_gcm_aad_inject(&gc, aad, sizeof(aad));
            br_gcm_flip(&gc);
            br_gcm_run(&gc, 0, data, RECORD);
            br_gcm_get_tag(&gc, tag);
            bytes += RECORD;
        }
        *outGcm = bytes / MB * 1000.0 / (GetTickCount() - start);
    }
    free(aes);
    free(data);
}

// ---------------------------------------------------------------------------
// 3. archive.org, over HTTPS
// ---------------------------------------------------------------------------

static std::string g_archiveUrl; // the storage server's, the redirect followed once
static const char *g_archiveTestUrl = ARCHIVE_TEST_URL; // what's asked for: first setup's, without keys, is public

// httpRequestHTTPS's progress has no context, so one function per slot.
static bool SlotProgress(int slot, unsigned long long done)
{
    g_slotBytes[slot] = done;
    return !InterlockedCompareExchange(&g_stopTransfers, 0, 0);
}
static bool SlotProgress0(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(0, d); }
static bool SlotProgress1(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(1, d); }
static bool SlotProgress2(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(2, d); }
static bool SlotProgress3(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(3, d); }
static bool SlotProgress4(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(4, d); }
static bool SlotProgress5(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(5, d); }
static bool SlotProgress6(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(6, d); }
static bool SlotProgress7(unsigned long long d, unsigned long long, unsigned long long, unsigned long long) { return SlotProgress(7, d); }
static const DownloadProgressFn kSlotProgress[] = { SlotProgress0, SlotProgress1, SlotProgress2, SlotProgress3,
                                                    SlotProgress4, SlotProgress5, SlotProgress6, SlotProgress7 };
C_ASSERT(sizeof(kSlotProgress) / sizeof(kSlotProgress[0]) == MAX_SLOTS);

static bool g_asDownloads = false;          // this run's connections are set up as a download's are
static volatile DWORD g_archiveRoundTrip = 0; // the server's distance in ms, from an earlier run's connection

static void ScratchPath(int slot, char *out, size_t outSize)
{
    _snprintf(out, outSize, "%s\\Omni360-partial\\speedtest%d.bin", g_scratchDrive, slot);
    out[outSize - 1] = '\0';
}

static DWORD WINAPI ArchiveEntry(LPVOID param)
{
    const int slot = (int)(INT_PTR)param;
    PcHelperSetThreadBypass(true); // its own thread: the bypass is per thread
    XboxTLS_SetThreadSuites(g_archiveSuites);
    XboxTLS_SetThreadIoTimeout(ARCHIVE_IO_TIMEOUT_MS);
    XboxTLS_SetThreadReceiveWindow(g_asDownloads ? ArchiveWindowKB(g_archiveRoundTrip, OnWifiNow()) : 0);
    HttpSetThreadDriveQueue(g_asDownloads ? 3 : 8);
    char headers[256];
    const unsigned long long from = slot * ARCHIVE_SLOT_SPAN;
    _snprintf(headers, sizeof(headers), "%sRange: bytes=%I64u-%I64u\r\n", g_auth, from, from + ARCHIVE_SLOT_SPAN - 1);
    headers[sizeof(headers) - 1] = '\0';

    char path[64];
    ScratchPath(slot, path, sizeof(path));
    g_slotStatus[slot] = httpRequestHTTPS(g_archiveUrl, HTTP_GET, NULL, headers, path, NULL, NULL, true, NULL, 0,
                                          QuietPrint, ARCHIVE_SLOT_SPAN, kSlotProgress[slot]);
    g_slotSuite[slot] = XboxTLS_LastSuiteForThisThread();
    if (XboxTLS_LastConnectMs() > 0)
        g_archiveRoundTrip = XboxTLS_LastConnectMs();
    DeleteFileA(path);
    return 0;
}

static const char *SuiteName(unsigned short suite)
{
    switch (suite)
    {
    case BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256:
    case BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256:
        return "ChaCha20";
    case BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256:
    case BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256:
    case BR_TLS_RSA_WITH_AES_128_GCM_SHA256:
        return "AES-GCM";
    case BR_TLS_RSA_WITH_AES_128_CBC_SHA:
        return "AES-CBC";
    case 0:
        return "no handshake";
    default:
        return "another suite";
    }
}

// How a connection's request ended: stopped by the test is the good ending.
// A 206 short of its range is the server closing it partway - the HTTP
// client reports the status it was answered with, and the body ending early
// only as "Download has likely failed".
static const char *EndingOf(int status, unsigned long long bytes)
{
    if (status == HTTP_STATUS_CANCELLED)
        return "ran until the test stopped it";
    if ((status == 206 || status == 200) && bytes >= ARCHIVE_SLOT_SPAN)
        return "got its whole range";
    return "dropped by the server";
}

// The storage server the file is on, so the connections go straight there.
static bool ResolveArchiveUrl()
{
    char redirect[2048] = "";
    unsigned long long len = sizeof(redirect) - 1;
    char headers[256];
    _snprintf(headers, sizeof(headers), "%sRange: bytes=0-0\r\n", g_auth);
    headers[sizeof(headers) - 1] = '\0';
    const int status = httpRequestHTTPS(g_archiveTestUrl, HTTP_GET, NULL, headers, "", redirect, &len, false,
                                        NULL, 0, QuietPrint);
    if (status == 302 && redirect[0] != '\0')
        g_archiveUrl = redirect;
    else if (status == 206 || status == 200)
        g_archiveUrl = g_archiveTestUrl;
    else
    {
        dprintf("[speedtest] archive.org answered HTTP %d\n", status);
        return false;
    }
    return true;
}

// How far away the archive.org server is: a plain connect to its HTTPS port,
// timed and closed again.
static void LogArchiveRoundTrip()
{
    const char *at = strstr(g_archiveUrl.c_str(), "://");
    if (at == NULL)
        return;
    std::string host(at + 3);
    const size_t slash = host.find('/');
    if (slash != std::string::npos)
        host = host.substr(0, slash);
    if (!NetUp())
        return;
    SOCKET s = ConnectPlain(host.c_str(), 443, true);
    if (s != INVALID_SOCKET)
        closesocket(s);
    NetDown();
}

static double TestArchive(int connections, int suites, unsigned short *outSuite)
{
    g_archiveSuites = suites;
    g_asDownloads = connections == ARCHIVE_CONNECTIONS;
    InterlockedExchange(&g_stopTransfers, 0);
    HANDLE threads[MAX_SLOTS];
    int started = 0;
    for (int i = 0; i < connections; ++i)
    {
        g_slotBytes[i] = 0;
        g_slotStatus[i] = 0;
        g_slotSuite[i] = 0;
        threads[i] = CreateThread(NULL, 256 * 1024, ArchiveEntry, (LPVOID)(INT_PTR)i, CREATE_SUSPENDED, NULL);
        if (threads[i] == NULL)
            break;
        XSetThreadProcessor(threads[i], (i % 2 == 0) ? 1 : 4); // the installer's two
        ResumeThread(threads[i]);
        started++;
    }
    if (started < connections)
    {
        InterlockedExchange(&g_stopTransfers, 1);
        WaitForMultipleObjects(started, threads, TRUE, INFINITE);
        for (int i = 0; i < started; ++i)
            CloseHandle(threads[i]);
        return -1.0;
    }

    const double rate = Measure(connections);
    WaitForMultipleObjects(started, threads, TRUE, INFINITE);
    for (int i = 0; i < started; ++i)
    {
        CloseHandle(threads[i]);
        if (g_slotStatus[i] != HTTP_STATUS_CANCELLED &&
            !((g_slotStatus[i] == 206 || g_slotStatus[i] == 200) && g_slotBytes[i] >= ARCHIVE_SLOT_SPAN))
            g_setup.archiveDrops++;
        dprintf("[speedtest]   connection %d: %.1f MB, %s, %s (HTTP %d)\n", i + 1, g_slotBytes[i] / MB,
                SuiteName(g_slotSuite[i]), EndingOf(g_slotStatus[i], g_slotBytes[i]), g_slotStatus[i]);
    }
    *outSuite = g_slotSuite[0];
    return rate;
}

// ---------------------------------------------------------------------------
// The run, and its screens
// ---------------------------------------------------------------------------

static DWORD WINAPI SpeedTestEntry(LPVOID)
{
    // archive.org, measured - never the PC helper, which would answer a
    // request for the test file by downloading all of it on the PC.
    PcHelperSetThreadBypass(true);
    SetPhase(Tr(STR_CHECKING_EACH_SERVICE));
    CheckSetup();

    if (!Cancelled())
        SetPhase(Tr(STR_CHECKING_YOUR_INTERNET_CONNECTION));
    if (!Cancelled())
        g_results.plain = TestPlain(PLAIN_NEAR);
    dprintf("[speedtest] network, no encryption, nearby (%s): %.2f MB/s\n", kPlainHosts[PLAIN_NEAR], g_results.plain);

    if (!Cancelled())
    {
        SetPhase(Tr(STR_CHECKING_YOUR_INTERNET_CONNECTION_FURTHER));
        g_results.plainFar = TestPlain(PLAIN_FAR);
        dprintf("[speedtest] network, no encryption, far away (%s): %.2f MB/s\n", kPlainHosts[PLAIN_FAR],
                g_results.plainFar);
    }

    if (!Cancelled())
    {
        SetPhase(Tr(STR_CHECKING_YOUR_CONSOLE));
        TestDecrypt(&g_results.chacha, &g_results.gcm);
        dprintf("[speedtest] decrypting on one core: ChaCha20-Poly1305 %.2f MB/s, AES-128-GCM %.2f MB/s\n",
                g_results.chacha, g_results.gcm);
    }

    if (g_helperOn && !Cancelled())
    {
        SetPhase(Tr(STR_CHECKING_THE_PC_HELPER));
        g_results.helper = TestHelper();
        dprintf("[speedtest] the PC helper, %d connections, local network: %.2f MB/s%s\n", HELPER_CONNECTIONS,
                g_results.helper, g_results.helperTooOld ? " (an older helper, without /speed)" : "");
    }

    if (g_auth != NULL && !Cancelled() && ResolveArchiveUrl())
    {
        LogArchiveRoundTrip();
        for (int run = 0; run < RUN_COUNT && !Cancelled(); ++run)
        {
            // On screen, just which of the runs; the log says what each one is.
            const int n = kRunConnections[run];
            char phase[96], what[96];
            {
                char n1[16], n2[16];
                _snprintf(n1, sizeof(n1), "%d", run + 1);
                n1[sizeof(n1) - 1] = '\0';
                _snprintf(n2, sizeof(n2), "%d", RUN_COUNT);
                n2[sizeof(n2) - 1] = '\0';
                TrFormat(phase, sizeof(phase), STR_CHECKING_ARCHIVE_ORG_RUN, n1, n2);
            }
            phase[sizeof(phase) - 1] = '\0';
            if (run == RUN_ONE_SERVER_CHOICE)
                _snprintf(what, sizeof(what), "archive.org, 1 connection, its choice of cipher");
            else if (run == RUN_ONE_CHACHA)
                _snprintf(what, sizeof(what), "archive.org, 1 connection, ChaCha20");
            else
                _snprintf(what, sizeof(what), "archive.org with %d connections", n);
            what[sizeof(what) - 1] = '\0';
            SetPhase(phase);

            // The last run's connections well gone first.
            for (DWORD waited = 0; waited < PAUSE_MS && !Cancelled(); waited += 100)
                Sleep(100);
            if (Cancelled())
                break;

            g_results.archive[run] = TestArchive(n, kRunSuites[run], &g_results.suite[run]);
            dprintf("[speedtest] %s: %.2f MB/s (%s)\n", what, g_results.archive[run],
                    SuiteName(g_results.suite[run]));
        }
    }

    InterlockedExchange(&g_finished, 1);
    return 0;
}

// A result's figure, for its row: "9.8 MB/s", or that it couldn't be checked.
static void RateNote(double rate, char *out, size_t outSize)
{
    if (rate >= 0.0)
    {
        char mbs[16];
        _snprintf(mbs, sizeof(mbs), "%.1f", rate);
        mbs[sizeof(mbs) - 1] = '\0';
        TrFormat(out, outSize, STR_SPEED_MBS, mbs);
    }
    else
        TrFormat(out, outSize, STR_SPEED_COULDNT_CHECK);
    out[outSize - 1] = '\0';
}

// The fastest archive.org run, or -1 if none worked.
static double BestArchive(const SpeedResults &r)
{
    double best = -1.0;
    for (int i = 0; i < RUN_COUNT; ++i)
        if (r.archive[i] > best)
            best = r.archive[i];
    return best;
}

static bool OnBuiltInWifi();

// What the numbers say, for anyone: which of the three is the slowest. The
// console's figure is ChaCha20's, which archive.org downloads now use.
static std::string Verdict(const SpeedResults &r)
{
    const double archive = BestArchive(r);
    if (archive < 0.0)
        return Tr(g_auth == NULL ? STR_SPEED_ADD_KEYS : STR_SPEED_ARCHIVE_UNREACHABLE);

    // A 360 S or E on its own Wi-Fi: that is the limit, whatever else is.
    // How fast it goes depends on the signal, so the figure is the one just
    // measured - the plain download's, or archive.org's without one - not a
    // number for every console (one did 2 MB/s on Wi-Fi, 11 on a cable).
    if (OnBuiltInWifi())
    {
        const double wifi = r.plain > 0.0 ? r.plain : archive;
        char mbs[16], line[320];
        _snprintf(mbs, sizeof(mbs), "%.1f", wifi);
        mbs[sizeof(mbs) - 1] = '\0';
        TrFormat(line, sizeof(line), STR_SPEED_BUILT_IN_WIFI, mbs);
        line[sizeof(line) - 1] = '\0';
        return line;
    }

    // The helper beats archive.org by a clear margin: that's the news, more
    // than which part of the direct route is slowest.
    if (r.helper > 0.0 && r.helper > archive * 1.3)
        return Tr(STR_SPEED_HELPER_FASTER);

    const double internet = r.plain, console = r.chacha;
    double others = -1.0; // the slower of your internet and console that were measured
    if (internet > 0.0)
        others = internet;
    if (console > 0.0 && (others < 0.0 || console < others))
        others = console;

    // Far away is as slow as archive.org: distance, not archive.org - the
    // 360 can't keep much data on its way at once (see docs/download-speed.md),
    // which tells over a long way. Said without the why.
    // Not when archive.org keeps up all the same: eight connections can, where
    // the one that measures far away can't.
    const double farAway = r.plainFar; // not "far": windows.h defines that away
    const bool keepsUp = others > 0.0 && archive >= others * 0.8;
    if (!keepsUp && farAway > 0.0 && internet > 0.0 && farAway < internet * 0.6 && archive >= farAway * 0.7)
        return Tr(STR_SPEED_FAR_AWAY);
    if (!keepsUp)
        return Tr(STR_SPEED_ARCHIVE_LIMIT);
    // The console's network port takes about 11 MB/s. An internet connection
    // that measures as much is likely faster, and the port is the limit.
    const double PORT_FULL_MBS = 10.5;
    if (internet >= PORT_FULL_MBS && internet <= console)
        return Tr(STR_SPEED_PORT_FULL);
    if (internet > 0.0 && internet <= console)
        return Tr(STR_SPEED_INTERNET_LIMIT);
    return Tr(STR_SPEED_CONSOLE_LIMIT);
}

// The report's rows: speed (heading and up to 4), setup (heading and 4), and
// services (heading and one each).
#define MAX_REPORT_ROWS (5 + 6 + 1 + (int)SERVICE_COUNT)

// "3 hours", in the largest unit that reads naturally.
static void FormatClockAmount(char *out, size_t outSize, long long offset)
{
    long long size = offset < 0 ? -offset : offset;
    StringId unit = STR_CLOCK_SECONDS;
    if (size >= 2 * 86400)
    {
        size /= 86400;
        unit = STR_CLOCK_DAYS;
    }
    else if (size >= 2 * 3600)
    {
        size /= 3600;
        unit = STR_CLOCK_HOURS;
    }
    else if (size >= 2 * 60)
    {
        size /= 60;
        unit = STR_CLOCK_MINUTES;
    }
    TrFormat(out, outSize, unit, TrNum((long)size));
    out[outSize - 1] = '\0';
}

// The DashLaunch setting that explains a host's missing name, or NULL.
static const char *BlockingSetting(const Service &svc)
{
    if (svc.blockedBy == BLOCKED_BY_NOTHING)
        return NULL;
    return g_setup.livestrong == DASHLAUNCH_SETTING_ON ? "livestrong" : NULL;
}

// The 360 S or E on its built-in Wi-Fi: the limit, whatever else is true.
static bool OnBuiltInWifi()
{
    return (g_setup.link & XNET_ETHERNET_LINK_ACTIVE) && (g_setup.link & XNET_ETHERNET_LINK_WIRELESS) &&
           ConsoleIsSlimOrE(g_setup.board);
}

// Adds a sentence to the problems, two at most: the screen has room for the
// verdict and two, and the rows below show every detail anyway.
static void AddProblem(std::string &out, int &count, const char *line)
{
    if (count >= 2)
        return;
    if (!out.empty())
        out += " ";
    out += line;
    count++;
}

// What else the checks found, each in a sentence for anyone, the most
// important first; "" if nothing.
static std::string Problems()
{
    std::string out;
    int count = 0;
    char line[320];

    // A clock a day or more out fails certificates: everything else waits on it.
    if (g_setup.clockChecked && (g_setup.clockOffset > 86400 || g_setup.clockOffset < -86400))
    {
        char amount[48];
        FormatClockAmount(amount, sizeof(amount), g_setup.clockOffset);
        TrFormat(line, sizeof(line), STR_CHECK_CLOCK_WRONG, amount);
        line[sizeof(line) - 1] = '\0';
        AddProblem(out, count, line);
    }

    // Xbox Live's names missing: DashLaunch's doing, or the network's.
    bool xboxMissing = false;
    const char *setting = NULL;
    int failed = 0;
    for (size_t i = 0; i < SERVICE_COUNT; ++i)
    {
        const ProbeResult r = g_setup.probe[i];
        if (r == PROBE_CONNECTED)
            continue;
        if (r == PROBE_NAME_NOT_FOUND && kServices[i].blockedBy != BLOCKED_BY_NOTHING)
        {
            xboxMissing = true;
            if (setting == NULL)
                setting = BlockingSetting(kServices[i]);
            continue;
        }
        failed++;
    }
    if (xboxMissing)
    {
        if (setting != NULL)
            TrFormat(line, sizeof(line), STR_CHECK_LIVE_BLOCKED, setting);
        else
            TrFormat(line, sizeof(line), STR_CHECK_XBOX_NAMES_MISSING);
        line[sizeof(line) - 1] = '\0';
        AddProblem(out, count, line);
    }

    if (failed > 0)
    {
        char n1[16], n2[16];
        _snprintf(n1, sizeof(n1), "%d", failed);
        n1[sizeof(n1) - 1] = '\0';
        _snprintf(n2, sizeof(n2), "%d", (int)SERVICE_COUNT);
        n2[sizeof(n2) - 1] = '\0';
        TrFormat(line, sizeof(line), STR_CHECK_SOME_FAILED, n1, n2);
        line[sizeof(line) - 1] = '\0';
        AddProblem(out, count, line);
    }

    // On Wi-Fi, with signs of a shaky line: connections dropped, or the
    // plain download slow or failed. Not on a 360 S or E's own Wi-Fi, where
    // the verdict has already said it.
    const bool wireless = (g_setup.link & XNET_ETHERNET_LINK_ACTIVE) && (g_setup.link & XNET_ETHERNET_LINK_WIRELESS);
    if (wireless && !OnBuiltInWifi() && (g_setup.archiveDrops > 0 || g_results.plain < 1.0))
    {
        TrFormat(line, sizeof(line), STR_CHECK_WIFI_DROPS);
        line[sizeof(line) - 1] = '\0';
        AddProblem(out, count, line);
    }
    return out;
}

static void SettingNote(DashLaunchSettingState state, char *out, size_t outSize)
{
    if (state == DASHLAUNCH_SETTING_NO_DASHLAUNCH)
        TrFormat(out, outSize, STR_CHECK_NO_DASHLAUNCH);
    else
        TrFormat(out, outSize, state == DASHLAUNCH_SETTING_ON ? STR_CHECK_ON : STR_CHECK_OFF);
    out[outSize - 1] = '\0';
}

// The setup and the services, after the speed rows; returns the new count.
static int AddSetupRows(const char **labels, char (*notes)[64], int *kinds, int rows)
{
    labels[rows] = Tr(STR_CHECK_YOUR_SETUP);
    notes[rows][0] = '\0';
    kinds[rows++] = ALERT_ROW_HEADING;

    labels[rows] = Tr(STR_CHECK_CONSOLE);
    if (g_setup.board == BOARD_UNKNOWN)
        TrFormat(notes[rows], 64, STR_SPEED_COULDNT_CHECK);
    else
        TrFormat(notes[rows], 64,
                 g_setup.board == BOARD_WINCHESTER ? STR_CHECK_CONSOLE_E
                 : ConsoleIsSlimOrE(g_setup.board) ? STR_CHECK_CONSOLE_S
                                                   : STR_CHECK_CONSOLE_ORIGINAL,
                 ConsoleBoardName(g_setup.board));
    kinds[rows++] = ALERT_ROW_INFO;

    labels[rows] = Tr(STR_CHECK_NETWORK);
    TrFormat(notes[rows], 64, !(g_setup.link & XNET_ETHERNET_LINK_ACTIVE) ? STR_CHECK_NOT_CONNECTED
                              : (g_setup.link & XNET_ETHERNET_LINK_WIRELESS) ? STR_CHECK_WIFI
                                                                             : STR_CHECK_WIRED);
    kinds[rows++] = ALERT_ROW_INFO;

    labels[rows] = "liveblock"; // DashLaunch's own names, as in launch.ini
    SettingNote(g_setup.liveblock, notes[rows], 64);
    kinds[rows++] = ALERT_ROW_INFO;
    labels[rows] = "livestrong";
    SettingNote(g_setup.livestrong, notes[rows], 64);
    kinds[rows++] = ALERT_ROW_INFO;

    labels[rows] = Tr(STR_CHECK_CONSOLE_CLOCK);
    if (!g_setup.clockChecked)
        TrFormat(notes[rows], 64, STR_SPEED_COULDNT_CHECK);
    else if (g_setup.clockOffset <= 120 && g_setup.clockOffset >= -120)
        TrFormat(notes[rows], 64, STR_CHECK_CLOCK_RIGHT);
    else
    {
        char amount[48];
        FormatClockAmount(amount, sizeof(amount), g_setup.clockOffset);
        TrFormat(notes[rows], 64, STR_CHECK_CLOCK_OFF_BY, amount);
    }
    kinds[rows++] = ALERT_ROW_INFO;

    labels[rows] = Tr(STR_CHECK_SERVICES);
    notes[rows][0] = '\0';
    kinds[rows++] = ALERT_ROW_HEADING;
    for (size_t i = 0; i < SERVICE_COUNT; ++i)
    {
        labels[rows] = kServices[i].host;
        const char *setting = BlockingSetting(kServices[i]);
        switch (g_setup.probe[i])
        {
        case PROBE_CONNECTED:
            TrFormat(notes[rows], 64, STR_CHECK_CONNECTED);
            break;
        case PROBE_NAME_NOT_FOUND:
            if (setting != NULL)
                TrFormat(notes[rows], 64, STR_CHECK_BLOCKED_BY, setting);
            else
                TrFormat(notes[rows], 64, STR_CHECK_NAME_NOT_FOUND);
            break;
        case PROBE_DNS_NO_ANSWER:
            TrFormat(notes[rows], 64, STR_CHECK_DNS_NO_ANSWER);
            break;
        case PROBE_COULDNT_CONNECT:
            TrFormat(notes[rows], 64, STR_CHECK_COULDNT_CONNECT);
            break;
        case PROBE_SECURE_FAILED:
            TrFormat(notes[rows], 64, STR_CHECK_SECURE_FAILED);
            break;
        default:
            TrFormat(notes[rows], 64, STR_CHECK_NO_REPLY);
            break;
        }
        kinds[rows++] = ALERT_ROW_INFO;
    }
    for (int i = 0; i < rows; ++i)
        notes[i][63] = '\0';
    return rows;
}

static void RunSpeedTestHeld(const char *authHeader, const char *scratchPath);

void RunSpeedTestUI(const char *authHeader, const char *scratchPath)
{
    // Its progress and its results in dialogs over Settings, on the one
    // backdrop - not a page of its own.
    HoldDialogBackdrop();
    RunSpeedTestHeld(authHeader, scratchPath);
    ReleaseDialogBackdrop();
}

static void RunSpeedTestHeld(const char *authHeader, const char *scratchPath)
{
    EnsureLock();

    // A test stopped moments ago may still be closing its connections, and
    // shares everything below: wait for it first (seconds at most), or B
    // leaves without starting.
    if (g_stoppingWorker != NULL)
    {
        bool back = false;
        BeginProgressDialog();
        while (WaitForSingleObject(g_stoppingWorker, 16) == WAIT_TIMEOUT)
        {
            if (PollUiInput().pressed & XINPUT_GAMEPAD_B)
            {
                PlayUiSound(UI_SOUND_CLOSE);
                back = true;
                break;
            }
            RenderProgressDialog(Tr(STR_SPEED_TEST), Tr(STR_STARTING), Tr(STR_STOPPING_ELLIPSIS), -1.0f,
                                 UI_BUTTON_B, TrW(STR_BUTTON_BACK));
        }
        EndProgressDialog();
        if (back)
            return;
        CloseHandle(g_stoppingWorker);
        g_stoppingWorker = NULL;
    }

    memset(&g_results, 0, sizeof(g_results));
    g_results.plain = g_results.plainFar = g_results.chacha = g_results.gcm = g_results.helper = -1.0;
    g_results.helperTooOld = false;

    g_helperOn = LoadHelperAddress();
    for (int i = 0; i < RUN_COUNT; ++i)
        g_results.archive[i] = -1.0;
    // A copy: a stopped test can outlive the caller's buffer (g_stoppingWorker).
    static char authCopy[256];
    g_auth = NULL;
    if (authHeader != NULL && strlen(authHeader) < sizeof(authCopy))
    {
        strcpy(authCopy, authHeader);
        g_auth = authCopy;
    }
    g_phase[0] = '\0';
    g_step = 0;
    g_steps = ((authHeader != NULL) ? 4 + RUN_COUNT : 4) + (g_helperOn ? 1 : 0); // 4: services, near, far, console
    memset(&g_setup, 0, sizeof(g_setup));
    g_live = 0.0;
    g_cancel = 0;
    g_finished = 0;

    // The drive the downloads go to, for the archive.org test's data.
    const char *colon = (scratchPath != NULL) ? strchr(scratchPath, ':') : NULL;
    size_t driveLen = (colon != NULL) ? (size_t)(colon - scratchPath + 1) : 0;
    if (driveLen == 0 || driveLen >= sizeof(g_scratchDrive))
    {
        strcpy(g_scratchDrive, "Hdd1:");
    }
    else
    {
        memcpy(g_scratchDrive, scratchPath, driveLen);
        g_scratchDrive[driveLen] = '\0';
    }
    char staging[32];
    _snprintf(staging, sizeof(staging), "%s\\Omni360-partial", g_scratchDrive);
    staging[sizeof(staging) - 1] = '\0';
    CreateDirectoryA(staging, NULL); // fine if it's there

    dprintf("[speedtest] starting (%s)\n", authHeader != NULL ? "with archive.org" : "no keys - archive.org left out");

    HANDLE worker = CreateThread(NULL, 256 * 1024, SpeedTestEntry, NULL, CREATE_SUSPENDED, NULL);
    if (worker == NULL)
    {
        ShowAlertUI(Tr(STR_COULDNT_START), Tr(STR_THE_TEST_COULDNT_BE_STARTED), NULL, NULL, NULL);
        return;
    }
    XSetThreadProcessor(worker, 4); // a download connection's core, for the decryption test
    ResumeThread(worker);

    // After B, a moment for the test to wind down here; past that it finishes
    // stopping out of sight (see g_stoppingWorker) rather than hold the screen.
    DWORD stoppedAt = 0;
    BeginProgressDialog();
    while (!InterlockedCompareExchange(&g_finished, 0, 0) &&
           !(stoppedAt != 0 && GetTickCount() - stoppedAt >= STOP_WAIT_MS))
    {
        const UiInput input = PollUiInput();
        if ((input.pressed & XINPUT_GAMEPAD_B) && !Cancelled())
        {
            PlayUiSound(UI_SOUND_CLOSE);
            InterlockedExchange(&g_cancel, 1);
            stoppedAt = GetTickCount() | 1; // never 0, which means not stopped
        }

        char phase[96], detail[96];
        float fraction = -1.0f;
        EnterCriticalSection(&g_lock);
        if (g_steps > 0 && g_step > 0)
            fraction = (float)(g_step - 1) / (float)g_steps; // the steps done; the bar fills as each ends
        _snprintf(phase, sizeof(phase), "%s", g_phase[0] != '\0' ? g_phase : Tr(STR_STARTING));
        if (Cancelled())
            TrFormat(detail, sizeof(detail), STR_STOPPING_ELLIPSIS);
        else
        {
            char n1[16], n2[16], mbs[16];
            _snprintf(n1, sizeof(n1), "%d", g_step);
            n1[sizeof(n1) - 1] = '\0';
            _snprintf(n2, sizeof(n2), "%d", g_steps);
            n2[sizeof(n2) - 1] = '\0';
            _snprintf(mbs, sizeof(mbs), "%.1f", g_live);
            mbs[sizeof(mbs) - 1] = '\0';
            TrFormat(detail, sizeof(detail), g_live > 0.0 ? STR_SPEED_STEP_RATE : STR_SPEED_STEP_STOP, n1, n2, mbs);
        }
        LeaveCriticalSection(&g_lock);
        phase[sizeof(phase) - 1] = '\0';
        detail[sizeof(detail) - 1] = '\0';

        RenderProgressDialog(Tr(STR_SPEED_TEST), phase, detail, fraction, UI_BUTTON_B, TrW(STR_STOP));
        PaceFrame();
    }
    EndProgressDialog();
    if (InterlockedCompareExchange(&g_finished, 0, 0))
    {
        WaitForSingleObject(worker, INFINITE);
        CloseHandle(worker);
    }
    else
    {
        dprintf("[speedtest] still stopping - finishing in the background\n");
        g_stoppingWorker = worker;
    }

    if (Cancelled())
    {
        dprintf("[speedtest] stopped\n");
        return;
    }

    // Three numbers anyone can read, a row each, under what they say; the
    // log has every run, and the ciphers. The far-away server's speed is for
    // the verdict and the log, not here: a second internet number only puzzles.
    std::string verdict = Verdict(g_results);
    dprintf("[speedtest] %s\n", verdict.c_str());

    // What else the checks found, after the speed: each in a sentence.
    const std::string problems = Problems();
    if (!problems.empty())
    {
        dprintf("[speedtest] also: %s\n", problems.c_str());
        verdict += "\n\n";
        verdict += problems;
    }

    // Speed, then the setup, then every service - a heading over each.
    static char notes[MAX_REPORT_ROWS][64];
    const char *labels[MAX_REPORT_ROWS], *rowNotes[MAX_REPORT_ROWS];
    int kinds[MAX_REPORT_ROWS];
    int rows = 0;
    labels[rows] = Tr(STR_CHECK_SPEED);
    notes[rows][0] = '\0';
    kinds[rows] = ALERT_ROW_HEADING;
    rows++;
    labels[rows] = Tr(STR_YOUR_INTERNET_CONNECTION);
    RateNote(g_results.plain, notes[rows], sizeof(notes[rows]));
    rows++;
    labels[rows] = Tr(STR_WHAT_YOUR_CONSOLE_CAN_KEEP);
    RateNote(g_results.chacha, notes[rows], sizeof(notes[rows]));
    rows++;
    if (authHeader != NULL)
    {
        labels[rows] = Tr(STR_ARCHIVE_ORG);
        RateNote(BestArchive(g_results), notes[rows], sizeof(notes[rows]));
        rows++;
    }
    if (g_helperOn)
    {
        // An older helper can't be tested: it has to be updated first.
        labels[rows] = Tr(STR_THROUGH_THE_PC_HELPER);
        if (g_results.helperTooOld)
            TrFormat(notes[rows], sizeof(notes[rows]), STR_SPEED_UPDATE_THE_HELPER);
        else
            RateNote(g_results.helper, notes[rows], sizeof(notes[rows]));
        rows++;
    }
    for (int i = 1; i < rows; ++i)
        kinds[i] = ALERT_ROW_INFO; // to read: B closes it
    rows = AddSetupRows(labels, notes, kinds, rows);
    for (int i = 0; i < rows; ++i)
        rowNotes[i] = notes[i];
    ShowAlertListExUI(Tr(STR_SPEED_TEST), verdict.c_str(), labels, rowNotes, rows, 1, NULL, kinds, false,
                      Tr(STR_THE_DETAILS_ARE_IN_DEBUGINFO), 9);
}

// ---------------------------------------------------------------------------
// First setup's network check
// ---------------------------------------------------------------------------
//
// The same probes as the speed test's first part, grouped into the rows
// first setup shows, then archive.org, connected to as downloads are, for a
// few seconds. Without keys it asks for a public file, which
// the same storage servers hand out. The clock is first: a wrong date fails
// every HTTPS probe after it, so a clock found off is set before they run.

#define SETUP_MEASURE_MS 6000
#define SETUP_CLOCK_SLACK_S 120 // off by more than this is set
// Only with keys. Public files were tried for a console without them (an
// Ubuntu ISO, then a 3.5 GB file on a US storage server): 0.46 MB/s on two
// connections, where the same console and line got about 9 MB/s from a
// game's item signed in, and the PC 2.8 MB/s on one connection to the public
// file (2026-12-05). A number that far off is worse than none, so without
// keys first setup measures after its sign-in instead.

// Which of kServices' hosts each row stands for.
static const char *const kSetupHosts[SETUP_SVC_COUNT][5] = {
    { "pool.ntp.org", NULL },
    { "archive.org", "s3.us.archive.org", NULL },
    { "api.github.com", "raw.githubusercontent.com", "github.com", NULL },
    { "catalog.xboxlive.com", "image.xboxlive.com", "download.xbox.com", "www.xbox.com", NULL },
    { "xboxunity.net", NULL },
    { "images.launchbox-app.com", NULL },
};

static SetupNetStatus g_net;     // under g_lock
static HANDLE g_netWorker = NULL;
static std::string g_netAuth;

static void SetNetRow(int row, int state)
{
    EnterCriticalSection(&g_lock);
    g_net.service[row] = state;
    LeaveCriticalSection(&g_lock);
}

static DWORD WINAPI SetupNetEntry(LPVOID)
{
    PcHelperSetThreadBypass(true); // the console's own line, not the helper's
    const DWORD link = XNetGetEthernetLinkStatus();
    EnterCriticalSection(&g_lock);
    g_net.linkUp = (link & XNET_ETHERNET_LINK_ACTIVE) != 0;
    g_net.wireless = (link & XNET_ETHERNET_LINK_WIRELESS) != 0;
    LeaveCriticalSection(&g_lock);
    dprintf("[setup] network: %s\n", !(link & XNET_ETHERNET_LINK_ACTIVE) ? "no link"
                                     : (link & XNET_ETHERNET_LINK_WIRELESS) ? "wireless" : "wired");

    memset(&g_setup, 0, sizeof(g_setup));
    const bool up = (link & XNET_ETHERNET_LINK_ACTIVE) && NetUp();
    XboxTLS_SetThreadIoTimeout(ARCHIVE_IO_TIMEOUT_MS);
    for (int row = 0; row < SETUP_SVC_COUNT && !Cancelled(); ++row)
    {
        SetNetRow(row, SETUP_SVC_CHECKING);
        bool blocked = false, failed = false;
        for (int h = 0; h < 5 && kSetupHosts[row][h] != NULL && !Cancelled(); ++h)
        {
            size_t i = 0;
            while (i < SERVICE_COUNT && strcmp(kServices[i].host, kSetupHosts[row][h]) != 0)
                ++i;
            if (i == SERVICE_COUNT)
                continue;
            int status = 0;
            const ProbeResult r = up ? ProbeService(kServices[i], &status) : PROBE_COULDNT_CONNECT;
            dprintf("[setup] %s: %s\n", kServices[i].host, ProbeName(r));
            if (r == PROBE_NAME_NOT_FOUND)
                blocked = true;
            else if (r != PROBE_CONNECTED)
                failed = true;
        }
        if (row == SETUP_SVC_CLOCK)
        {
            int clock = SETUP_CLOCK_UNKNOWN;
            if (g_setup.clockChecked)
            {
                const long long off = g_setup.clockOffset < 0 ? -g_setup.clockOffset : g_setup.clockOffset;
                if (off <= SETUP_CLOCK_SLACK_S)
                    clock = SETUP_CLOCK_RIGHT;
                else
                {
                    long long offset = 0;
                    const ClockSyncResult set = SyncClock(&offset);
                    clock = (set == CLOCK_SYNC_SET || set == CLOCK_SYNC_ALREADY_RIGHT) ? SETUP_CLOCK_SET
                                                                                      : SETUP_CLOCK_WRONG;
                    dprintf("[setup] clock was off by %lld s: %s\n", g_setup.clockOffset,
                            clock == SETUP_CLOCK_SET ? "set" : "couldn't set it");
                }
            }
            EnterCriticalSection(&g_lock);
            g_net.clock = clock;
            LeaveCriticalSection(&g_lock);
            failed = clock == SETUP_CLOCK_UNKNOWN || clock == SETUP_CLOCK_WRONG;
            blocked = false;
        }
        SetNetRow(row, blocked ? SETUP_SVC_BLOCKED : failed ? SETUP_SVC_FAILED : SETUP_SVC_OK);
    }
    if (up)
        NetDown();

    // The speed: archive.org answered, and there's a drive for the data.
    double rate = -1.0;
    EnterCriticalSection(&g_lock);
    const bool archiveOk = g_net.service[SETUP_SVC_ARCHIVE] == SETUP_SVC_OK;
    LeaveCriticalSection(&g_lock);
    if (!Cancelled() && archiveOk && g_scratchDrive[0] != '\0' && !g_netAuth.empty())
    {
        g_auth = g_netAuth.c_str();
        g_archiveTestUrl = ARCHIVE_TEST_URL;
        if (ResolveArchiveUrl())
        {
            EnterCriticalSection(&g_lock);
            g_net.measuring = true;
            g_live = 0.0;
            LeaveCriticalSection(&g_lock);
            g_measureMs = SETUP_MEASURE_MS;
            unsigned short suite = 0;
            g_archiveRoundTrip = 0;
            rate = TestArchive(ARCHIVE_CONNECTIONS, XBOXTLS_SUITES_DEFAULT, &suite);
            g_measureMs = MEASURE_MS;
            dprintf("[setup] archive.org: %.2f MB/s on %d connections\n", rate, ARCHIVE_CONNECTIONS);
        }
        g_archiveTestUrl = ARCHIVE_TEST_URL;
    }
    EnterCriticalSection(&g_lock);
    g_net.speedMBps = rate;
    LeaveCriticalSection(&g_lock);

    // Through the PC helper, when one is paired and running: the network
    // between them, which is what a download through it gets at most.
    double helper = -1.0;
    if (!Cancelled() && LoadHelperAddress())
    {
        EnterCriticalSection(&g_lock);
        g_net.measuring = true;
        g_net.measuringHelper = true;
        g_live = 0.0;
        LeaveCriticalSection(&g_lock);
        g_measureMs = SETUP_MEASURE_MS;
        helper = TestHelper();
        g_measureMs = MEASURE_MS;
        dprintf("[setup] PC helper: %.2f MB/s on %d connections\n", helper, HELPER_CONNECTIONS);
    }

    EnterCriticalSection(&g_lock);
    g_net.measuring = false;
    g_net.measuringHelper = false;
    g_net.helperMBps = helper;
    g_net.done = true;
    LeaveCriticalSection(&g_lock);
    return 0;
}

bool StartSetupNetCheck(const char *authHeader, const char *scratchPath)
{
    EnsureLock();
    if (g_netWorker != NULL)
    {
        if (WaitForSingleObject(g_netWorker, 0) == WAIT_TIMEOUT)
            return true; // still going: that one counts
        CloseHandle(g_netWorker);
        g_netWorker = NULL;
    }
    if (g_stoppingWorker != NULL)
        return false; // a speed test still closing - not during first setup

    EnterCriticalSection(&g_lock);
    memset(&g_net, 0, sizeof(g_net));
    g_net.speedMBps = -1.0;
    g_net.helperMBps = -1.0;
    g_live = 0.0;
    LeaveCriticalSection(&g_lock);
    g_cancel = 0;
    g_netAuth = authHeader != NULL ? authHeader : "";

    g_scratchDrive[0] = '\0';
    const char *colon = scratchPath != NULL ? strchr(scratchPath, ':') : NULL;
    const size_t driveLen = colon != NULL ? (size_t)(colon - scratchPath + 1) : 0;
    if (driveLen > 0 && driveLen < sizeof(g_scratchDrive))
    {
        memcpy(g_scratchDrive, scratchPath, driveLen);
        g_scratchDrive[driveLen] = '\0';
        char staging[32];
        _snprintf(staging, sizeof(staging), "%s\\Omni360-partial", g_scratchDrive);
        staging[sizeof(staging) - 1] = '\0';
        CreateDirectoryA(staging, NULL);
    }

    g_netWorker = CreateThread(NULL, 256 * 1024, SetupNetEntry, NULL, CREATE_SUSPENDED, NULL);
    if (g_netWorker == NULL)
        return false;
    XSetThreadProcessor(g_netWorker, 3);
    ResumeThread(g_netWorker);
    return true;
}

void GetSetupNetStatus(SetupNetStatus *out)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    *out = g_net;
    out->liveMBps = g_net.measuring ? g_live : 0.0;
    LeaveCriticalSection(&g_lock);
}

void StopSetupNetCheck()
{
    if (g_netWorker == NULL)
        return;
    InterlockedExchange(&g_cancel, 1);
    InterlockedExchange(&g_stopTransfers, 1);
    if (WaitForSingleObject(g_netWorker, STOP_WAIT_MS) == WAIT_TIMEOUT)
        g_stoppingWorker = g_netWorker; // the speed test waits for it, if it's opened soon
    else
        CloseHandle(g_netWorker);
    g_netWorker = NULL;
}
