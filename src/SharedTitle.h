#ifndef SHARED_TITLE_H
#define SHARED_TITLE_H

// ---------------------------------------------------------------------------
// One title ID, two games: which of them a name is (issue #219)
// ---------------------------------------------------------------------------
//
// 38 title IDs are more than one Store game's: two games that were given the
// same one (Grand Theft Auto IV and Episodes from Liberty City), or one game
// under two regions' names. A library copy of one has only its name to go by
// when Omni360 didn't install it, and that name is whatever its maker typed:
// "GTA IV", "Grand Theft Auto 4", "GTA EFLC". The same goes for a game's
// editions, where they share its title ID.
//
// No Xbox headers, so tools/test_shared_title can run it on a PC over the
// Store's whole list.

// Which of names[0..count) name is, or -1 if it doesn't say. They're compared
// word by word, by the words that tell them apart: "GTA" is Grand Theft Auto,
// IV is 4, and EFLC is the initials of what makes that one different.
int ClosestName(const char *name, const char *const *names, int count);

#endif
