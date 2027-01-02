#ifndef SYSTEMLINK_H
#define SYSTEMLINK_H

#include <stddef.h> // size_t

// ---------------------------------------------------------------------------
// System Link over the internet, by way of Silta360 (issue #212)
// ---------------------------------------------------------------------------
//
// Silta360 (github.com/Digiex/Silta360, jessenic's) carries the network
// traffic of games' System Link menus between consoles over the internet. It's
// a plugin of its own, silta360.xex, in the app's folder, that stays in the
// system until the console restarts. Opening the app loads it; what's here
// loads it with Omni360, so the app needn't be opened after every start, and
// asks it how it's doing for Settings' row.
//
// Nothing of Silta360 is inside Omni360: the Store installs the app from its
// own releases, and this only talks to it, the way its src/control.h says any
// app on the console may. Its rooms and its settings are its own app's.
//
// It isn't put in launch.ini, which Silta360's own "Start with the console"
// does: a plugin that fails there can keep a console from starting, where one
// Omni360 loads can't. And should the console stop while it's being loaded
// here, the next start of Omni360 leaves it alone: see SystemLinkStartCut.

#define SYSTEM_LINK_PLUGIN "silta360.xex" // its name once loaded, and in the app's folder
#define SYSTEM_LINK_FOLDER "Silta360"     // the folder the Store installs the app to (featured.json)

enum SystemLinkStart
{
    SYSTEM_LINK_STARTED,
    SYSTEM_LINK_ALREADY,       // loaded earlier this boot, by whoever
    SYSTEM_LINK_NOVA,          // Aurora's Nova is loaded, with LiNK: ours stays out
    SYSTEM_LINK_NO_DASHLAUNCH,
    SYSTEM_LINK_FAILED
};

// Loads the plugin at path ("Hdd1:\Apps\Silta360\silta360.xex"), for up to
// 5 s. Once it has, SystemLinkSettled must be called when the console has
// stayed up for a while.
SystemLinkStart StartSystemLink(const char *path);

// The last StartSystemLink was never followed by SystemLinkSettled: the
// console stopped, or was turned off, with the plugin just loaded.
bool SystemLinkStartCut();
void ForgetSystemLinkStart(); // it was, and that's been dealt with
// All's well. Leaving Omni360 in order says so too (FinishWriting). Quick
// when there's nothing to settle.
void SystemLinkSettled();

// Whether the plugin is loaded, whoever loaded it.
bool SystemLinkRunning();

struct SystemLinkStatus
{
    bool automatic; // a game joins its public lobby by itself, once noticeSeen
    bool noticeSeen; // its notice of what the others in one can see was closed
    bool inRoom;    // in a room now: the private one, or a game's lobby
    int relaysUp;   // what it finds the others through: 0 until it's online, and while it's in no room
    int players;    // connected to
    char room[80];  // the private room it was told to keep, "" for none
};
// From memory, so a page can ask as often as it likes. False when it isn't
// loaded, or is a version this doesn't know how to ask.
bool GetSystemLinkStatus(SystemLinkStatus *out);

#endif
