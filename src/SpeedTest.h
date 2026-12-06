#ifndef SPEED_TEST_H
#define SPEED_TEST_H

// Settings' Speed test: where a download's speed goes. Three measurements,
// each on its own, so they can be told apart:
//
//   1. the network, with no encryption - a plain-HTTP file from a CDN, for
//      10 seconds. The most the console can receive at all; its Ethernet is
//      100 Mbit, so about 11 MB/s at best. Then the same from a server in the
//      UK, as far away as archive.org's: if that's much slower, distance is
//      what holds a download back. The log has each server's round trip and
//      the receive buffer the console gives a socket.
//   2. decrypting on one core - BearSSL's ChaCha20-Poly1305 and AES-128-GCM,
//      the implementations a download's TLS uses, over a buffer in memory.
//      The most one connection can take in, whatever the network.
//   3. archive.org over HTTPS, 10 seconds a run, each connection on a core of
//      its own as a game install's are: one connection with the cipher the
//      server picks (AES-GCM) and with ChaCha20 - whether decrypting holds a
//      connection back - then 2 and 3 connections as downloads connect. A
//      pause before each run, and a log line for every connection: what it
//      got, its cipher, and whether it dropped. This needs the archive.org
//      keys; without them it's left out.
//
// The results are shown, with a line on what they say, and written to the
// log as [speedtest] lines.

// Runs it, drawing its own screens: progress, which B cancels, then the
// results. authHeader may be NULL - no keys - to leave out archive.org.
// scratchPath is anywhere on the drive the downloads go to: the archive.org
// test writes its data under that drive's staging folder, and deletes it.
void RunSpeedTestUI(const char *authHeader, const char *scratchPath);

// First setup's network check, on a thread of its own: cable or Wi-Fi, the
// clock (set when it's off), each kind of service the app talks to, then
// archive.org's speed on two connections for a few seconds - with keys
// only: authHeader NULL leaves the speed out - then, with a PC helper paired
// and running, the speed through it. scratchPath is on the
// drive the test data goes to (deleted after); NULL or no drive skips the
// speed. Starting it while it runs does nothing.
enum SetupService
{
    SETUP_SVC_CLOCK,
    SETUP_SVC_ARCHIVE,
    SETUP_SVC_GITHUB,
    SETUP_SVC_XBOX_LIVE,
    SETUP_SVC_XBOX_UNITY,
    SETUP_SVC_LAUNCHBOX,
    SETUP_SVC_COUNT
};
enum SetupServiceState
{
    SETUP_SVC_WAITING,
    SETUP_SVC_CHECKING,
    SETUP_SVC_OK,
    SETUP_SVC_BLOCKED, // "no such name": DashLaunch's livestrong, or a filter
    SETUP_SVC_FAILED
};
enum SetupClockState
{
    SETUP_CLOCK_UNKNOWN,
    SETUP_CLOCK_RIGHT,
    SETUP_CLOCK_SET,  // was off, and set
    SETUP_CLOCK_WRONG // off, and couldn't be set
};
struct SetupNetStatus
{
    bool linkUp, wireless;
    int service[SETUP_SVC_COUNT]; // SetupServiceState
    int clock;                    // SetupClockState
    bool measuring;
    bool measuringHelper; // the second measurement: through the PC helper
    double liveMBps;   // while measuring
    double speedMBps;  // archive.org directly, or < 0 for none
    double helperMBps; // through the paired PC helper, or < 0 for none (not paired, or not running)
    bool done;
};
bool StartSetupNetCheck(const char *authHeader, const char *scratchPath);
void GetSetupNetStatus(SetupNetStatus *out);
// Stops it, waiting a moment; one still closing is left to finish.
void StopSetupNetCheck();

#endif
