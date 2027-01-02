#ifndef LAUNCH_H
#define LAUNCH_H

#include "StfsParser.h" // InstalledGame

// ---------------------------------------------------------------------------
// Starting games and other apps
// ---------------------------------------------------------------------------
//
// Each of these ends Omni360 when it works, and never returns; when it
// returns, nothing was started and it says why in the log. What the console
// comes back to when the game ends is DashLaunch's choice, not Omni360's.

// A library game: a Games on Demand, arcade or Original Xbox package, by the
// Xam call the dashboard launches content packages with, or a folder game's
// default.xex or default.xbe.
void LaunchInstalledGame(const InstalledGame &game);

// An app from settings.txt's "app:" lines: an .xex or .xbe file, or a
// package (XeXMenu is one), started as a library game's would be.
void LaunchApp(const char *path);

// Whether path is on a drive the loader can be given: Hdd1, a USB drive or a
// memory unit.
bool CanLaunchFrom(const char *path);

// The device built-in memory is ("\Device\BuiltInMuUsb\Storage"), which goes
// by the board; NULL for none. device is kept, not copied.
void SetOnBoardMuDevice(const char *device);

// The game disc in the drive - default.xex, or an Original Xbox disc's
// default.xbe - as the dashboard starts one.
// asDisc boots it through the console's loader, as the dashboard does - which
// an Arcade compilation disc's menu needs (issue #11), but a disc the console
// itself won't boot (a backup: "Unrecognized Disc" from the stock Guide) never
// comes back from, leaving a black screen. Everything else starts its
// default.xex directly, as Omni360 did before.
void LaunchDisc(bool original, bool asDisc);

// The Xbox Dashboard itself, past DashLaunch's default - by its path rather
// than XLaunchNewImage's dashboard keyword, which DashLaunch sends to
// whatever it's set to start.
void LaunchXboxDashboard();

// The console's Avatar Editor - the dashboard's Change my avatar, with its
// avatar store - from the system partition. Its Save and exit starts the
// stock dashboard by name; the Guide plugin turns that into Omni360, so the
// plugin is loaded first - leaving the Guide alone unless guideHome (its
// Settings switch). Returns only if it didn't start.
void LaunchAvatarEditor(bool guideHome);

// The editor's way back, left over from one that never came back (the
// console turned off in it): cleared as Omni360 starts.
void ClearAvatarEditorReturn();

// Whether DashLaunch's launch.ini starts Omni360 itself - its Default= an XEX
// with Omni360's title ID, wherever that copy is - so ending the app would
// only open it again. False when there's no launch.ini, no Default, or the
// file can't be read.
bool DefaultDashboardIsOmni360();

// Whether that's the copy of Omni360 running now, by its path: what "Start
// Omni360 when the console turns on" means. Another copy's - left where
// Omni360 was before it was moved, say - isn't.
bool DefaultDashboardIsThisCopy();

// A true/false setting from DashLaunch's launch.ini [Settings] - liveblock,
// livestrong - as the file has it. DashLaunch reads the file when the console
// starts, so a change since then shows here before it takes effect.
enum DashLaunchSettingState
{
    DASHLAUNCH_SETTING_NO_DASHLAUNCH, // not loaded: nothing reads launch.ini
    DASHLAUNCH_SETTING_NO_INI,        // loaded, but no launch.ini was found
    DASHLAUNCH_SETTING_OFF,           // false, or not in the file (DashLaunch's default)
    DASHLAUNCH_SETTING_ON
};
DashLaunchSettingState DashLaunchSetting(const char *key);

// The plugins launch.ini starts with the console, in the log: what else is
// running is the first question about a sign-in or a game that won't work.
void LogLaunchPlugins();

// Says in the log which title ID Omni360 runs as: a plugin that signs consoles
// in to Xbox Live may have changed it (issue #104; see Launch.cpp).
void LogRunningTitle();
// With a sign-in notice: says so again when a plugin has changed it since.
void LogTitleIdChanges();

// Sets key = true under [Settings] in the first launch.ini DashLaunch reads -
// the line changed where it's there, added where it isn't - keeping the file
// as it was beside it, as launch.ini.omni360.bak (once). DashLaunch reads it
// at boot, so it takes a restart. False if there's no launch.ini or it
// couldn't be written.
bool TurnOnDashLaunchSetting(const char *key);

// Whether DashLaunch is running - the only thing that reads launch.ini.
bool DashLaunchLoaded();

// Whether DashLaunch's livestrong is on - what blocks Xbox Live's names
// when DashLaunch is what blocks them. Read once a session: DashLaunch only
// reads launch.ini at boot. False without DashLaunch (PeerPressure and other
// exploits that don't run it, issue #129), so its setting isn't named as
// the cause there.
bool LivestrongOn();

// True when an app would be refused internet access as things stand: path
// is an XEX without the insecure-sockets privilege (6), DashLaunch is loaded
// with sockpatch off, and Aurora's Nova.xex isn't loaded. Without that
// privilege a title's sockets are refused (WSA 10013, issue #2's cause), so
// a homebrew app missing it - Tube360 0.4.1, 2026-12-14 - only gets online
// where something grants it to every title: sockpatch, or Nova, which stays
// loaded from Aurora's start until the console restarts. That's why such
// an app worked from Aurora and failed from a fresh boot into Omni360.
bool AppMayBeRefusedSockets(const char *path);

// launch.ini's [Paths] Default= as the file has it. False, with out empty,
// when there's none.
bool DashLaunchDefault(char *out, size_t outSize);

// Sets Default= - what DashLaunch starts in place of the Xbox Dashboard - to
// path, or takes the line out for NULL. Makes Hdd1:\launch.ini on a console
// that has none. The file as it was is kept beside it as
// launch.ini.omni360.bak, once. Takes effect from the next start.
bool SetDashLaunchDefault(const char *path);

// Where Omni360's own XEX is, as DashLaunch names it
// ("\Device\Harddisk0\Partition1\Apps\Omni360\default.xex"). False when it
// runs from somewhere DashLaunch can't start it from.
bool OwnXexPath(char *out, size_t outSize);

// The folder Omni360 keeps its own files in, on the drive it runs from:
// "Usb0:\Omni360" when installed on a USB drive, else "Hdd1:\Omni360". With
// device true it's the kernel's device path instead ("\Device\Mass0\Omni360"),
// as DashLaunch's StartSysModule wants. Falls back to the hard drive if its
// own path can't be read.
void OwnDataFolder(char *out, size_t outSize, bool device);
// A file in that folder, by name ("Omni360Guide.xex").
void OwnDataPath(const char *name, char *out, size_t outSize, bool device);

// The kernel's device path for one on the hard drive or a USB drive
// ("Hdd1:\Apps\x.xex" is "\Device\Harddisk0\Partition1\Apps\x.xex"), as
// StartSystemModule wants. False for any other drive, or when it's longer
// than outSize.
bool DevicePathOf(const char *path, char *out, size_t outSize);

// The Guide plugin (GuidePlugin/), carried inside Omni360's XEX, written
// beside Omni360's own files and loaded into the system through DashLaunch -
// as Aurora loads its own - so it outlives Omni360 until the console is
// turned off.
// It turns the Guide's Xbox Home into Omni360 Home. Settings' switch decides
// whether it's loaded at start. Says how it went in the log, and returns it.
enum GuidePluginResult
{
    GUIDE_PLUGIN_LOADED,      // loaded now
    GUIDE_PLUGIN_ALREADY,     // loaded earlier this boot
    GUIDE_PLUGIN_NOVA,        // Aurora's Nova has the Guide: ours stays out
    GUIDE_PLUGIN_NO_DASHLAUNCH,
    GUIDE_PLUGIN_FAILED
};
GuidePluginResult LoadGuidePlugin(bool guide = true);

// After an update of Omni360's: true when the plugin loaded is still the old
// version's (issue #187), as it is until the console is turned off, and
// version - this one - hasn't said so yet. LoadGuidePlugin doesn't write the
// file while a plugin is loaded, so a file that isn't the plugin inside this
// XEX is the old one's. Then GuidePluginPowerOffSaid, once it's been said.
// NULL for version asks whether or not it's been said.
bool GuidePluginNeedsPowerOff(const char *version);
void GuidePluginPowerOffSaid(const char *version);

// Loads a system module - a plugin or a trainer - through DashLaunch's
// StartSysModule, given its device path (\Device\Harddisk0\...). False
// if DashLaunch isn't there or didn't answer within 5 s; else its NTSTATUS
// in *status. tag prefixes the log lines.
bool StartSystemModule(const char *devicePath, unsigned long *status, const char *tag);

#endif
