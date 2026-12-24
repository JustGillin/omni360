// Host-only regression coverage for the profile look document format.
// g++ -std=c++03 -Wall -Wextra -pedantic tests/profile_look_test.cpp -o profile-look-test
#include "../src/ProfileLook.h"
#include <assert.h>
#include <iostream>
#include <string>

int main()
{
    using namespace ProfileLook;
    const std::string a = "profile-look-E000000000000001: ";
    const std::string b = "profile-look-E000000000000002: ";
    const std::string c = "profile-look-E000000000000003: ";
    const std::string guest = "";
    const std::string global = "# keep this comment\ngames-path: Hdd1:\\Games\nftp-password: secret\nhome-view: games\n";
    const std::string base = "theme: series\naccent: green\n";
    std::string raw = global + base;
    assert(View(raw, guest, IsThemeLine) == global + base);
    assert(View(raw, a, IsThemeLine) == global + base);
    assert(!Has(raw, a));
    raw = Merge(raw, View(raw, a, IsThemeLine), a, IsThemeLine);
    assert(Has(raw, a));
    assert(View(raw, a, IsThemeLine) == global + base);

    const std::string lookA = "theme: original\naccent: lime\nfont: a.ttf\nhome-background: custom\n";
    const std::string lookB = "theme: light\ntheme-folder: Pastel\ncarousel-style: nxe\n";
    raw = Merge(raw, global + lookA, a, IsThemeLine);
    assert(View(raw, b, IsThemeLine) == global + base);
    raw = Merge(raw, global + lookB, b, IsThemeLine);
    assert(View(raw, a, IsThemeLine) == global + lookA);
    assert(View(raw, b, IsThemeLine) == global + lookB);
    assert(View(raw, guest, IsThemeLine) == global + base);
    assert(View(raw, b, IsThemeLine).find("accent:") == std::string::npos);

    // A non-look (a game path, the Home view, etc.) is still shared.
    const std::string shared = global + "xbla-path: Hdd1:\\Content\n";
    raw = Merge(raw, shared + lookB, b, IsThemeLine);
    assert(View(raw, a, IsThemeLine) == shared + lookA);
    assert(View(raw, guest, IsThemeLine) == shared + base);

    // A complete empty look remains empty, rather than re-inheriting global.
    raw = Merge(raw, shared, c, IsThemeLine);
    assert(Has(raw, c));
    assert(View(raw, c, IsThemeLine) == shared);
    const std::string guestLook = "theme: xbox360\n";
    raw = Merge(raw, shared + guestLook, guest, IsThemeLine);
    assert(View(raw, a, IsThemeLine) == shared + lookA);
    assert(View(raw, b, IsThemeLine) == shared + lookB);
    assert(View(raw, c, IsThemeLine) == shared);
    assert(View(raw, guest, IsThemeLine) == shared + guestLook);

    // One malformed look entry never exposes another profile or shared keys.
    raw += a + "games-path: bad\n";
    assert(View(raw, a, IsThemeLine) == shared + lookA);
    const std::string malformed = "profile-look-not-an-id: do not discard\n";
    assert(View(malformed, guest, IsThemeLine) == malformed);
    assert(Merge(raw, shared + lookA, a, IsThemeLine).find(b + "theme: light") != std::string::npos);
    std::cout << "profile look isolation tests passed\n";
}
