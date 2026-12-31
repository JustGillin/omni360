#ifndef UI_SOUND_H
#define UI_SOUND_H

// The interface's sounds: one for each thing that happens, from focus moving
// to a game starting. Three full sets are built in - Felt, Glass and Deep,
// made by tools/make_ui_sounds.py and carried in the XEX - and a theme or a
// folder of your own can replace any of them, a file a sound. The three sets
// from before those have three sounds each - move, select and back - made in
// code when they're chosen. All of it plays through XAudio2.

enum UiSound
{
    // The three every set has.
    UI_SOUND_MOVE,   // the focus moves
    UI_SOUND_SELECT, // A
    UI_SOUND_BACK,   // B
    UI_SOUND_TICK_COUNT, // Soft, Click and Classic have only those

    // Moving around.
    UI_SOUND_EDGE = UI_SOUND_TICK_COUNT, // nothing further that way
    UI_SOUND_TAB,    // LB, RB, LT and RT: along the tabs, or a screenful
    UI_SOUND_ADJUST, // left and right on a value
    UI_SOUND_PAGE,   // to another page

    // Pressing buttons.
    UI_SOUND_ON,     // a switch or a tick
    UI_SOUND_OFF,
    UI_SOUND_MARK,   // into your favourites, or the wishlist
    UI_SOUND_UNMARK,
    UI_SOUND_DENIED, // a button that can't be used now

    // Opening and closing.
    UI_SOUND_OPEN,       // a dialog, menu or list
    UI_SOUND_CLOSE,
    UI_SOUND_GAME,       // a tile growing into its game's page
    UI_SOUND_GAME_CLOSE, // and going back into its place
    UI_SOUND_ZOOM_OUT,   // Home's pages, all at once
    UI_SOUND_ZOOM_IN,

    // Edit Home.
    UI_SOUND_GRAB, // picked up
    UI_SOUND_DROP, // put down

    // Something was deleted, and the notices in the corner.
    UI_SOUND_DELETE,
    UI_SOUND_TOAST,      // a notice that's neither good nor bad
    UI_SOUND_SUCCESS,
    UI_SOUND_ERROR,
    UI_SOUND_WARNING,    // a question worth reading: deleting, turning off
    UI_SOUND_CONNECT,    // a USB drive or a disc goes in
    UI_SOUND_DISCONNECT, // and comes out
    UI_SOUND_QUEUED,     // added to the Queue
    UI_SOUND_READY,      // a download or an install finished

    // The big moments.
    UI_SOUND_STARTUP,  // with the startup animation
    UI_SOUND_WELCOME,  // someone chosen in Who's playing, or first setup done
    UI_SOUND_LAUNCH,   // a game or an app starts
    UI_SOUND_SLEEP,    // night mode turns the screen off
    UI_SOUND_SHUTDOWN, // the console turns off or restarts
    UI_SOUND_COUNT
};

// A sound's name, as its file has it: "game-close" for game-close.wav.
const char *UiSoundName(int sound);

// False, logged, if XAudio2 won't start; PlayUiSound then does nothing.
bool StartUiSounds();

// The XAudio2 engine the sounds play on, or NULL before StartUiSounds or if
// it failed - for the startup video's sound.
struct IXAudio2;
IXAudio2 *UiSoundEngine();

// Each sound cuts off the one before it of the same kind, so holding the
// D-pad down a list ticks with it rather than piling up. A set without this
// one plays instead, when that's given, or else its nearest - see
// SetUiSoundFolder. False if there was nothing to play: Soft, Click and
// Classic have no sound for an edge, a dialog opening or a notice.
bool PlayUiSound(UiSound sound, int instead = -1);

// For a direction on the D-pad or stick, 0 for none: whether it moved the
// focus, or there was nothing further that way.
inline void PlayUiNav(int nav, bool moved)
{
    if (nav != 0)
        PlayUiSound(moved ? UI_SOUND_MOVE : UI_SOUND_EDGE);
}

// How many PlayUiSound has played, for the main loop to tell whether a press
// has been heard already.
unsigned long UiSoundsPlayed();

// How long what's playing has left, in ms, 0 when it's all done - for what
// would cut it off.
int UiSoundLeft();

// Whatever is playing now, turned down to this much of itself, 0 to 1. For
// ending it a little before something else would cut it off.
void FadeUiSounds(float level);

// The Sounds switch in Settings.
void SetUiSoundsOn(bool on);

// Quiet whatever the switch says, while night mode has the screen off.
void HushUiSounds(bool hush);

// How loud they all are, 0 (silent) to 1 (as made), from the next one on.
void SetUiSoundVolume(float volume);

enum UiSoundSet
{
    UI_SOUND_SET_FELT,
    UI_SOUND_SET_GLASS,
    UI_SOUND_SET_DEEP,
    UI_SOUND_SET_FULL_COUNT, // those have every sound
    UI_SOUND_SET_SOFT = UI_SOUND_SET_FULL_COUNT,
    UI_SOUND_SET_CLICK,
    UI_SOUND_SET_CLASSIC,
    UI_SOUND_SET_COUNT,
    UI_SOUND_SET_DEFAULT = UI_SOUND_SET_FELT // the one Omni360 starts with, and what fills a folder's gaps
};
void SetUiSoundSet(int set);

// Sounds of your own, over the set: a folder of WAV files, each with the name
// of the sound it's for - move.wav, game-close.wav - 16-bit PCM, mono or
// stereo, up to 48 kHz and two seconds, or six for the big moments and a
// finished download. A sound with no file, or one that can't be read, uses
// the folder's nearest (tab.wav missing: move.wav), then the set's own. NULL
// or "" goes back to the set.
void SetUiSoundFolder(const char *folder);

#endif
