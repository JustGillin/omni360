#ifndef TITLE_OVERRIDES_H
#define TITLE_OVERRIDES_H

// ---------------------------------------------------------------------------
// Names for title IDs from a list beside Omni360
// ---------------------------------------------------------------------------
//
// game:\TitleNames.csv is an optional list of "TitleID,Name" lines, UTF-8,
// one per line. A title ID is up to 8 hex digits (0x is allowed), and the
// name may be quoted and contain commas. Blank lines and lines starting with
// # or ; are ignored. A title listed here takes precedence over the Store's
// and the built-in lists; a game in the library keeps its own shown name.
//
// Community lists can be dropped in beside Omni360 without rebuilding it.

void ReloadTitleOverrides();
const char *TitleOverrideName(unsigned long titleId);

#endif
