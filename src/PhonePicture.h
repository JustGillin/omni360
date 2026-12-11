#ifndef PHONE_PICTURE_H
#define PHONE_PICTURE_H

// ---------------------------------------------------------------------------
// A cover, background or logo from a phone
// ---------------------------------------------------------------------------
//
// Apps, homebrew and ports have no art in any database Omni360 reads, and
// a controller is no way to search the web. So Change cover, background and
// logo have a From your phone row: it serves one small page on the local
// network, at a one-time address shown as a QR code,
//
//     http://<console>:36067/<code>
//
// with a button that searches Google Images on the phone for the name, and
// a picture chooser. The picture chosen is cropped on the phone - dragged
// and pinched inside a frame of the art's own shape - and the phone's
// browser draws it at the exact size the console keeps (a cover's front
// 418x512, a background 1280x720 as JPEGs, a logo 800x400 as a PNG with its
// clear background), so any format the phone can open works, and nothing
// is cut again on the console. It's POSTed to <code>/picture and written
// to a file the picker then shows as a row, ready to pick.
//
// The page stays up, at the same address, until Omni360 closes: one scan,
// and a phone left on it follows each picker that presses X after - its
// name, its search, its frame's shape - so a whole library's art can be
// done without scanning again. Between pickers it says so and refuses
// pictures, so none lands on a game it wasn't cropped for. As the sign-in
// page (PhoneSignIn.h), only the one-time address answers, and it's plain
// HTTP on the home network. Searching happens in the phone's own browser;
// the console never talks to Google.

#define PHONE_PICTURE_PORT 36067
#define PHONE_PICTURE_MAX (6 * 1024 * 1024) // past this it isn't one of ours

enum PhonePictureKind
{
    PHONE_PICTURE_COVER,      // 418x512 JPEG: a case's front, beside the banner
    PHONE_PICTURE_BACKGROUND, // 1280x720 JPEG
    PHONE_PICTURE_LOGO        // 800x400 PNG, clear round it
};

// Points the page at a picker that's waiting: name is what's searched for,
// heading the page's title. Each picture that arrives is written to path (a
// .jpg for a cover or background, a .png for a logo), replacing the last.
// The first call starts listening, with a new code; later ones keep it.
// False, with nothing listening, when the console has no address yet or the
// port can't be had. url gets the address to show.
bool StartPhonePicture(PhonePictureKind kind, const char *name, const char *heading, const char *path, char *url,
                       unsigned int urlSize);

// Whether a picture has arrived since the last time this said so.
bool PhonePictureArrived();

// The picker's closed: the page says to press X again, and takes nothing.
void PhonePictureIdle();

// Stops listening, waiting a moment for an upload in flight to finish. The
// next StartPhonePicture has a new address.
void StopPhonePicture();

#endif
