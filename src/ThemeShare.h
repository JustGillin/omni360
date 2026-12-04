#ifndef THEME_SHARE_H
#define THEME_SHARE_H

// ---------------------------------------------------------------------------
// Sharing a theme from the console
// ---------------------------------------------------------------------------
//
// A theme made on the console has to reach a phone or PC to be submitted to
// the Theme Store (docs/theme-store.md): its submission form takes a zip.
// The Themes page packs your theme into one, then serves a small page on the
// local network at a one-time address it shows as a QR code:
//
//     http://<console>:36066/<code>
//
// The page has the zip to download and a link to the store's "Submit a
// theme" form. As the phone sign-in page does (PhoneSignIn.h), only the
// one-time address answers, and nothing listens once the dialog closes.

#include <stddef.h>

#define THEME_SHARE_PORT 36066
#define THEME_SHARE_MAX (20 * 1024 * 1024) // the Theme Store's cap on a theme

enum ThemeZipResult
{
    THEME_ZIP_OK,
    THEME_ZIP_FAILED,  // a file couldn't be read, or the zip written (the drive full)
    THEME_ZIP_TOO_BIG  // over THEME_SHARE_MAX
};

// Packs the theme folder (game:\Themes\<folder>) into zipPath: one folder
// named for it at the top, every file under it - theme.txt without the
// lines that say where a downloaded copy came from. Stored, not
// compressed: the store packs its own from the checked files.
ThemeZipResult ZipThemeFolder(const char *folderName, const char *zipPath);

// Starts serving zipPath, offered as fileName ("My Theme.zip"), for a theme
// called themeName. False, with nothing listening, when the console has no
// address yet or the port can't be had. url gets the address to show.
bool StartThemeShare(const char *zipPath, const char *fileName, const char *themeName, char *url,
                     unsigned int urlSize);

// How many times the zip has been downloaded since it started.
int ThemeShareDownloads();

// Stops serving, waiting a moment for a download in flight.
void StopThemeShare();

#endif
