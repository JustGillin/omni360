#ifndef WISHLIST_H
#define WISHLIST_H

// ---------------------------------------------------------------------------
// The Store's wishlist (issue #84)
// ---------------------------------------------------------------------------
//
// Games the user means to get later - no room for them yet, say - kept in
// game:\Wishlist.txt beside the XEX, the newest first:
//
//   disc    0  4D5307E6  Halo 3
//   disc    1  4D53004B  Halo: Combat Evolved
//   arcade  Braid.rar
//
// Fields are separated by tabs. A disc game - 360 or Original Xbox, the
// second field's STORE_SYSTEM_* - is kept by its name and title ID, as the
// Store lists it; an arcade or indie game by its RAR, which is unique where
// indie games all share a title ID. A game the Store no longer has stays in
// the file, but isn't listed.
//
// A game stays on the list after it's installed - the Store's grid marks it
// installed, as everywhere - until the user takes it off.

#include "StoreCatalog.h" // StoreHit

#define WISHLIST_MAX 150

// Reads the file. Once at startup; the rest keeps it in memory and writes
// it back on each change.
void LoadWishlist();

bool IsOnWishlist(const StoreHit &hit);

// Adds the game at the top, or takes it off. False if the file couldn't be
// written - the change still holds until Omni360 closes - or the list is
// full (WishlistFull says which).
bool SetOnWishlist(const StoreHit &hit, bool on);
bool WishlistFull();

// The games on the list that the Store has, newest first. Returns how many
// were written, at most maxHits.
int WishlistGames(StoreHit *out, int maxHits);

#endif
