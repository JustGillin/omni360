/*
FILE : GameMarks.cpp
PROJECT : Omni360
DESCRIPTION : Favourites, hidden and renamed games - see GameMarks.h.
*/

#include "GameMarks.h"
#include "OutputConsole.h"
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#ifndef GAME_MARKS_FILE
#define GAME_MARKS_FILE "game:\\GameMarks.txt"
#endif
#define GAME_MARKS_MAX  2048 // a collection holds a line a game
#define MARK_NAME_SIZE  256 // a launch file's or a preferred disc's path, at the most

enum MarkKind
{
    MARK_FAVOURITE,
    MARK_HIDDEN, // kept out of the library's lists (issue #73)
    MARK_HIDDEN_PAGE, // an app off its own page too, beside its MARK_HIDDEN (issue #210)
    MARK_RENAME,
    MARK_LAUNCH_FILE, // name: the game's folder; shown: the file it starts from
    MARK_SOCKETS_ASKED, // name: the app's path; see SocketsAsked
    MARK_PREFERRED_DISC, // name: stripped base name; shown: path; list: media ID; disc: number
    MARK_COLLECTION,    // a collection: titleId its ID, name its name
    MARK_IN_COLLECTION, // a game in one: list the collection's ID
    MARK_PIN            // name: full .xex/.xbe path; shown: target word (games/apps/...)
};

static const char *const kPinTargetWords[PIN_TARGET_COUNT] = { "games", "apps", "homebrew", "emulators", "ports" };

static bool SameTextCI(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        char ca = (*a >= 'A' && *a <= 'Z') ? (char)(*a + ('a' - 'A')) : *a;
        char cb = (*b >= 'A' && *b <= 'Z') ? (char)(*b + ('a' - 'A')) : *b;
        if (ca != cb)
            return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

static PinTarget ParsePinTarget(const char *word)
{
    if (word == NULL)
        return PIN_NONE;
    for (int i = 0; i < PIN_TARGET_COUNT; ++i)
    {
        if (SameTextCI(word, kPinTargetWords[i]))
            return (PinTarget)i;
    }
    return PIN_NONE;
}

struct GameMark
{
    MarkKind kind;
    unsigned long titleId;
    char name[MARK_NAME_SIZE];   // the package's own
    char shown[MARK_NAME_SIZE];  // a rename's; empty otherwise
    unsigned long list;          // MARK_IN_COLLECTION: the collection's ID; preferred disc: media ID
    unsigned char disc;          // MARK_PREFERRED_DISC: disc number
};

static GameMark g_marks[GAME_MARKS_MAX];
static int g_markCount = 0;
// The next collection's ID, kept in the file ("lists" line) so one deleted
// isn't used again.
static unsigned long g_nextCollection = 1;

// The pins as the reads of the drives take them: those run on threads of
// their own, and g_marks is the UI thread's, moved up whenever a mark goes.
struct PinnedExe
{
    PinTarget target;
    std::string path;
};
static std::vector<PinnedExe> g_pins;
static CRITICAL_SECTION g_pinLock;
static bool g_pinLockReady = false;

static void PublishPins()
{
    std::vector<PinnedExe> pins;
    for (int i = 0; i < g_markCount; ++i)
    {
        if (g_marks[i].kind != MARK_PIN)
            continue;
        PinnedExe pin;
        pin.target = ParsePinTarget(g_marks[i].shown);
        pin.path = g_marks[i].name;
        pins.push_back(pin);
    }
    if (!g_pinLockReady) // the first load, before any other thread starts
    {
        InitializeCriticalSection(&g_pinLock);
        g_pinLockReady = true;
    }
    EnterCriticalSection(&g_pinLock);
    g_pins.swap(pins);
    LeaveCriticalSection(&g_pinLock);
}

static void CopyName(char *out, const char *from)
{
    strncpy(out, from != NULL ? from : "", MARK_NAME_SIZE - 1);
    out[MARK_NAME_SIZE - 1] = '\0';
    // Tabs and line breaks would split the line when it's read back.
    for (char *p = out; *p != '\0'; ++p)
    {
        if (*p == '\t' || *p == '\r' || *p == '\n')
            *p = ' ';
    }
}

static int FindMark(MarkKind kind, unsigned long titleId, const char *name)
{
    char key[MARK_NAME_SIZE];
    CopyName(key, name);
    for (int i = 0; i < g_markCount; ++i)
    {
        if (g_marks[i].kind == kind && g_marks[i].titleId == titleId && strcmp(g_marks[i].name, key) == 0)
            return i;
    }
    return -1;
}

void LoadGameMarks()
{
    g_markCount = 0;
    g_nextCollection = 1;
    // Binary: a package name with byte 0x1A (Ctrl-Z) must not end the file.
    FILE *f = fopen(GAME_MARKS_FILE, "rb");
    if (f == NULL)
    {
        PublishPins();
        return;
    }

    char line[1024];
    while (fgets(line, sizeof(line), f) != NULL && g_markCount < GAME_MARKS_MAX)
    {
        line[strcspn(line, "\r\n")] = '\0';
        char *fields[6] = { NULL, NULL, NULL, NULL, NULL, NULL };
        int n = 0;
        for (char *p = line; n < 6;)
        {
            fields[n++] = p;
            char *tab = strchr(p, '\t');
            if (tab == NULL)
                break;
            *tab = '\0';
            p = tab + 1;
        }
        if (n < 3)
            continue;

        GameMark &mark = g_marks[g_markCount];
        if (strcmp(fields[0], "lists") == 0)
        {
            g_nextCollection = strtoul(fields[1], NULL, 16);
            if (g_nextCollection == 0)
                g_nextCollection = 1;
            continue;
        }
        if (strcmp(fields[0], "fav") == 0)
            mark.kind = MARK_FAVOURITE;
        else if (strcmp(fields[0], "hide") == 0)
            mark.kind = MARK_HIDDEN;
        else if (strcmp(fields[0], "page") == 0)
            mark.kind = MARK_HIDDEN_PAGE;
        else if (strcmp(fields[0], "net") == 0)
            mark.kind = MARK_SOCKETS_ASKED;
        else if (strcmp(fields[0], "name") == 0 && n >= 4 && fields[3][0] != '\0')
            mark.kind = MARK_RENAME;
        else if (strcmp(fields[0], "exe") == 0 && n >= 4 && fields[3][0] != '\0')
            mark.kind = MARK_LAUNCH_FILE;
        else if (strcmp(fields[0], "disc") == 0 && n >= 4 && fields[3][0] != '\0')
            mark.kind = MARK_PREFERRED_DISC;
        else if (strcmp(fields[0], "list") == 0)
            mark.kind = MARK_COLLECTION;
        else if (strcmp(fields[0], "in") == 0 && n >= 4 && fields[3][0] != '\0')
            mark.kind = MARK_IN_COLLECTION;
        else if (strcmp(fields[0], "pin") == 0 && n >= 4 && ParsePinTarget(fields[3]) != PIN_NONE)
            mark.kind = MARK_PIN;
        else
            continue;
        mark.titleId = strtoul(fields[1], NULL, 16);
        CopyName(mark.name, fields[2]);
        CopyName(mark.shown, (mark.kind == MARK_RENAME || mark.kind == MARK_LAUNCH_FILE ||
                              mark.kind == MARK_PREFERRED_DISC || mark.kind == MARK_PIN) && n >= 4
                                 ? fields[3]
                                 : "");
        mark.list = mark.kind == MARK_IN_COLLECTION ? strtoul(fields[3], NULL, 16)
                    : mark.kind == MARK_PREFERRED_DISC && n >= 5 ? strtoul(fields[4], NULL, 16)
                                                                : 0;
        mark.disc = mark.kind == MARK_PREFERRED_DISC && n >= 6 ? (unsigned char)strtoul(fields[5], NULL, 10) : 0;
        g_markCount++;
    }
    fclose(f);
    PublishPins();
    dprintf("[marks] %d favourites, hidden games and renames\n", g_markCount);
}

// The whole file again, to a temporary first so a failed write can't leave
// it half there.
static bool SaveGameMarks()
{
    const char *temp = GAME_MARKS_FILE ".tmp";
    // Binary with explicit CRLF, so 0x1A in a name is written as a byte.
    FILE *f = fopen(temp, "wb");
    if (f == NULL)
    {
        dprintf("[marks] couldn't write %s\n", temp);
        return false;
    }
    bool ok = true;
    if (g_nextCollection > 1)
        ok = fprintf(f, "lists\t%08lX\t-\r\n", g_nextCollection) > 0;
    for (int i = 0; i < g_markCount && ok; ++i)
    {
        const GameMark &mark = g_marks[i];
        if (mark.kind == MARK_FAVOURITE || mark.kind == MARK_HIDDEN || mark.kind == MARK_HIDDEN_PAGE ||
            mark.kind == MARK_SOCKETS_ASKED)
            ok = fprintf(f, "%s\t%08lX\t%s\r\n",
                         mark.kind == MARK_FAVOURITE     ? "fav"
                         : mark.kind == MARK_HIDDEN      ? "hide"
                         : mark.kind == MARK_HIDDEN_PAGE ? "page"
                                                         : "net",
                         mark.titleId, mark.name) > 0;
        else if (mark.kind == MARK_COLLECTION)
            ok = fprintf(f, "list\t%08lX\t%s\r\n", mark.titleId, mark.name) > 0;
        else if (mark.kind == MARK_IN_COLLECTION)
            ok = fprintf(f, "in\t%08lX\t%s\t%08lX\r\n", mark.titleId, mark.name, mark.list) > 0;
        else if (mark.kind == MARK_PREFERRED_DISC)
            ok = fprintf(f, "disc\t%08lX\t%s\t%s\t%08lX\t%u\r\n", mark.titleId, mark.name, mark.shown, mark.list,
                         (unsigned)mark.disc) > 0;
        else if (mark.kind == MARK_PIN)
            ok = fprintf(f, "pin\t%08lX\t%s\t%s\r\n", mark.titleId, mark.name, mark.shown) > 0;
        else
            ok = fprintf(f, "%s\t%08lX\t%s\t%s\r\n", mark.kind == MARK_RENAME ? "name" : "exe", mark.titleId,
                         mark.name, mark.shown) > 0;
    }
    if (fclose(f) != 0)
        ok = false;
    if (!ok)
    {
        DeleteFileA(temp);
        dprintf("[marks] couldn't write %s\n", temp);
        return false;
    }
    DeleteFileA(GAME_MARKS_FILE);
    if (!MoveFileA(temp, GAME_MARKS_FILE))
    {
        dprintf("[marks] couldn't replace %s: %lu\n", GAME_MARKS_FILE, GetLastError());
        return false;
    }
    return true;
}

static void RemoveMark(int i)
{
    for (int j = i; j + 1 < g_markCount; ++j)
        g_marks[j] = g_marks[j + 1];
    g_markCount--;
}

bool IsFavourite(unsigned long titleId, const char *name)
{
    return FindMark(MARK_FAVOURITE, titleId, name) >= 0;
}

int FavouriteCount()
{
    int count = 0;
    for (int i = 0; i < g_markCount; ++i)
    {
        if (g_marks[i].kind == MARK_FAVOURITE)
            count++;
    }
    return count;
}

// A mark with no value - a favourite, a hidden game - put on or taken off.
static bool SetFlagMark(MarkKind kind, unsigned long titleId, const char *name, bool on)
{
    const int at = FindMark(kind, titleId, name);
    if (on == (at >= 0))
        return true;
    if (on)
    {
        if (g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        mark.kind = kind;
        mark.titleId = titleId;
        CopyName(mark.name, name);
        mark.shown[0] = '\0';
    }
    else
    {
        RemoveMark(at);
    }
    return SaveGameMarks();
}

bool SetFavourite(unsigned long titleId, const char *name, bool favourite)
{
    return SetFlagMark(MARK_FAVOURITE, titleId, name, favourite);
}

bool SocketsAsked(unsigned long titleId, const char *path)
{
    return FindMark(MARK_SOCKETS_ASKED, titleId, path) >= 0;
}

bool SetSocketsAsked(unsigned long titleId, const char *path)
{
    return SetFlagMark(MARK_SOCKETS_ASKED, titleId, path, true);
}

bool IsHidden(unsigned long titleId, const char *name)
{
    return FindMark(MARK_HIDDEN, titleId, name) >= 0;
}

bool SetHidden(unsigned long titleId, const char *name, bool hidden)
{
    return SetFlagMark(MARK_HIDDEN, titleId, name, hidden);
}

AppHidden AppHiddenFrom(unsigned long titleId, const char *name)
{
    if (!IsHidden(titleId, name))
        return APP_HIDDEN_NOWHERE;
    return FindMark(MARK_HIDDEN_PAGE, titleId, name) >= 0 ? APP_HIDDEN_EVERYWHERE : APP_HIDDEN_FROM_HOME;
}

bool SetAppHidden(unsigned long titleId, const char *name, AppHidden from)
{
    const bool page = SetFlagMark(MARK_HIDDEN_PAGE, titleId, name, from == APP_HIDDEN_EVERYWHERE);
    const bool home = SetFlagMark(MARK_HIDDEN, titleId, name, from != APP_HIDDEN_NOWHERE);
    return page && home;
}

const char *RenamedTo(unsigned long titleId, const char *name)
{
    const int at = FindMark(MARK_RENAME, titleId, name);
    return at >= 0 ? g_marks[at].shown : NULL;
}

const char *LaunchFileFor(unsigned long titleId, const char *folder)
{
    const int at = FindMark(MARK_LAUNCH_FILE, titleId, folder);
    return at >= 0 ? g_marks[at].shown : NULL;
}

bool PreferredDiscFor(unsigned long titleId, const char *baseName, PreferredDisc *out)
{
    if (out == NULL)
        return false;
    memset(out, 0, sizeof(*out));
    const int at = FindMark(MARK_PREFERRED_DISC, titleId, baseName);
    if (at < 0)
        return false;
    strncpy(out->path, g_marks[at].shown, sizeof(out->path) - 1);
    out->path[sizeof(out->path) - 1] = '\0';
    out->mediaId = g_marks[at].list;
    out->discNumber = g_marks[at].disc;
    return out->path[0] != '\0' || out->mediaId != 0 || out->discNumber != 0;
}

bool SetPreferredDisc(unsigned long titleId, const char *baseName, const char *path, unsigned long mediaId,
                      unsigned char discNumber)
{
    const int at = FindMark(MARK_PREFERRED_DISC, titleId, baseName);
    if (path == NULL || path[0] == '\0')
    {
        if (at < 0)
            return true;
        RemoveMark(at);
        return SaveGameMarks();
    }
    if (at >= 0)
    {
        CopyName(g_marks[at].shown, path);
        g_marks[at].list = mediaId;
        g_marks[at].disc = discNumber;
    }
    else
    {
        if (g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        memset(&mark, 0, sizeof(mark));
        mark.kind = MARK_PREFERRED_DISC;
        mark.titleId = titleId;
        CopyName(mark.name, baseName);
        CopyName(mark.shown, path);
        mark.list = mediaId;
        mark.disc = discNumber;
    }
    return SaveGameMarks();
}

bool SetLaunchFile(unsigned long titleId, const char *folder, const char *file)
{
    const int at = FindMark(MARK_LAUNCH_FILE, titleId, folder);
    if (file == NULL || file[0] == '\0')
    {
        if (at < 0)
            return true;
        RemoveMark(at);
    }
    else if (at >= 0)
    {
        CopyName(g_marks[at].shown, file);
    }
    else
    {
        if (g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        mark.kind = MARK_LAUNCH_FILE;
        mark.titleId = titleId;
        CopyName(mark.name, folder);
        CopyName(mark.shown, file);
    }
    return SaveGameMarks();
}

bool SetRename(unsigned long titleId, const char *name, const char *newName)
{
    const int at = FindMark(MARK_RENAME, titleId, name);
    char shown[MARK_NAME_SIZE];
    CopyName(shown, newName);
    // Spaces alone, or the original again, is no rename at all.
    const bool clearing = shown[strspn(shown, " ")] == '\0' || strcmp(shown, name) == 0;

    if (clearing)
    {
        if (at < 0)
            return true;
        RemoveMark(at);
    }
    else if (at >= 0)
    {
        strcpy(g_marks[at].shown, shown);
    }
    else
    {
        if (g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        mark.kind = MARK_RENAME;
        mark.titleId = titleId;
        CopyName(mark.name, name);
        strcpy(mark.shown, shown);
    }
    return SaveGameMarks();
}

// ---------------------------------------------------------------------------
// Collections (issue #107)
// ---------------------------------------------------------------------------

static int FindCollection(unsigned long id)
{
    for (int i = 0; i < g_markCount; ++i)
        if (g_marks[i].kind == MARK_COLLECTION && g_marks[i].titleId == id)
            return i;
    return -1;
}

int CollectionCount()
{
    int count = 0;
    for (int i = 0; i < g_markCount; ++i)
        if (g_marks[i].kind == MARK_COLLECTION)
            count++;
    return count;
}

unsigned long CollectionIdAt(int index)
{
    for (int i = 0; i < g_markCount; ++i)
        if (g_marks[i].kind == MARK_COLLECTION && index-- == 0)
            return g_marks[i].titleId;
    return 0;
}

const char *CollectionName(unsigned long id)
{
    const int at = FindCollection(id);
    return at >= 0 ? g_marks[at].name : NULL;
}

int CollectionSize(unsigned long id)
{
    int count = 0;
    for (int i = 0; i < g_markCount; ++i)
        if (g_marks[i].kind == MARK_IN_COLLECTION && g_marks[i].list == id)
            count++;
    return count;
}

unsigned long AddCollection(const char *name)
{
    if (name == NULL || name[strspn(name, " ")] == '\0' || g_markCount >= GAME_MARKS_MAX ||
        CollectionCount() >= COLLECTIONS_MAX)
        return 0;
    // Past any yet: an ID never comes back once used, so a carousel left
    // showing a deleted collection doesn't show a new one.
    unsigned long id = g_nextCollection;
    for (int i = 0; i < g_markCount; ++i)
    {
        if (g_marks[i].kind == MARK_COLLECTION && g_marks[i].titleId >= id)
            id = g_marks[i].titleId + 1;
        if (g_marks[i].kind == MARK_IN_COLLECTION && g_marks[i].list >= id)
            id = g_marks[i].list + 1;
    }
    g_nextCollection = id + 1;
    GameMark &mark = g_marks[g_markCount++];
    mark.kind = MARK_COLLECTION;
    mark.titleId = id;
    CopyName(mark.name, name);
    mark.name[COLLECTION_NAME_MAX] = '\0';
    mark.shown[0] = '\0';
    mark.list = 0;
    return SaveGameMarks() ? id : 0;
}

bool RenameCollection(unsigned long id, const char *name)
{
    const int at = FindCollection(id);
    if (at < 0 || name == NULL || name[strspn(name, " ")] == '\0')
        return false;
    CopyName(g_marks[at].name, name);
    g_marks[at].name[COLLECTION_NAME_MAX] = '\0';
    return SaveGameMarks();
}

bool DeleteCollection(unsigned long id)
{
    for (int i = g_markCount - 1; i >= 0; --i)
        if ((g_marks[i].kind == MARK_COLLECTION && g_marks[i].titleId == id) ||
            (g_marks[i].kind == MARK_IN_COLLECTION && g_marks[i].list == id))
            RemoveMark(i);
    return SaveGameMarks();
}

static int FindInCollection(unsigned long id, unsigned long titleId, const char *name)
{
    char key[MARK_NAME_SIZE];
    CopyName(key, name);
    for (int i = 0; i < g_markCount; ++i)
        if (g_marks[i].kind == MARK_IN_COLLECTION && g_marks[i].list == id && g_marks[i].titleId == titleId &&
            strcmp(g_marks[i].name, key) == 0)
            return i;
    return -1;
}

bool InCollection(unsigned long id, unsigned long titleId, const char *name)
{
    return FindInCollection(id, titleId, name) >= 0;
}

bool SetInCollection(unsigned long id, unsigned long titleId, const char *name, bool in)
{
    const int at = FindInCollection(id, titleId, name);
    if (in == (at >= 0))
        return true;
    if (in)
    {
        if (FindCollection(id) < 0 || g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        mark.kind = MARK_IN_COLLECTION;
        mark.titleId = titleId;
        CopyName(mark.name, name);
        mark.shown[0] = '\0';
        mark.list = id;
    }
    else
        RemoveMark(at);
    return SaveGameMarks();
}

// ---------------------------------------------------------------------------
// Pinned executables from Files
// ---------------------------------------------------------------------------

static int FindPin(const char *exePath)
{
    if (exePath == NULL || exePath[0] == '\0')
        return -1;
    char key[MARK_NAME_SIZE];
    CopyName(key, exePath);
    for (int i = 0; i < g_markCount; ++i)
    {
        if (g_marks[i].kind == MARK_PIN && SameTextCI(g_marks[i].name, key))
            return i;
    }
    return -1;
}

PinTarget PinnedTargetFor(const char *exePath)
{
    const int at = FindPin(exePath);
    return at >= 0 ? ParsePinTarget(g_marks[at].shown) : PIN_NONE;
}

bool SetPinnedExecutable(const char *exePath, PinTarget target)
{
    if (exePath == NULL || exePath[0] == '\0' || strlen(exePath) > PINNED_PATH_MAX)
        return false;
    const int at = FindPin(exePath);
    if (target < 0 || target >= PIN_TARGET_COUNT)
    {
        if (at < 0)
            return true;
        RemoveMark(at);
        PublishPins();
        return SaveGameMarks();
    }
    if (at >= 0)
    {
        CopyName(g_marks[at].shown, kPinTargetWords[target]);
    }
    else
    {
        if (g_markCount >= GAME_MARKS_MAX)
            return false;
        GameMark &mark = g_marks[g_markCount++];
        memset(&mark, 0, sizeof(mark));
        mark.kind = MARK_PIN;
        mark.titleId = 0;
        CopyName(mark.name, exePath);
        CopyName(mark.shown, kPinTargetWords[target]);
    }
    PublishPins();
    return SaveGameMarks();
}

void PinnedExecutables(PinTarget target, std::vector<std::string> &out)
{
    out.clear();
    if (!g_pinLockReady)
        return;
    EnterCriticalSection(&g_pinLock);
    for (size_t i = 0; i < g_pins.size(); ++i)
    {
        if (g_pins[i].target == target)
            out.push_back(g_pins[i].path);
    }
    LeaveCriticalSection(&g_pinLock);
}

static bool FileIsThere(const char *path)
{
    const DWORD attrs = GetFileAttributesA(path);
    return attrs != (DWORD)-1 && !(attrs & FILE_ATTRIBUTE_DIRECTORY);
}

bool MovePinnedExecutables(const char *from, const char *to)
{
    const size_t fromLength = strlen(from);
    bool changed = false;
    for (int i = g_markCount - 1; i >= 0; --i)
    {
        GameMark &mark = g_marks[i];
        if (mark.kind != MARK_PIN || _strnicmp(mark.name, from, fromLength) != 0 ||
            (mark.name[fromLength] != '\0' && mark.name[fromLength] != '\\'))
            continue;
        // Not there any more, or it's as it was: a move that stopped partway,
        // or left it for a file of its name already there.
        if (FileIsThere(mark.name))
            continue;
        if (to == NULL)
        {
            dprintf("[marks] a pinned file was deleted\n");
            RemoveMark(i);
            changed = true;
            continue;
        }
        const std::string moved = std::string(to) + (mark.name + fromLength);
        const size_t length = moved.size();
        const bool starts = length > 4 && (_stricmp(moved.c_str() + length - 4, ".xex") == 0 ||
                                           _stricmp(moved.c_str() + length - 4, ".xbe") == 0);
        // Renamed to something that doesn't start - a .bak, say - it's kept
        // as it was, for when it's renamed back.
        if (!starts || length > PINNED_PATH_MAX || !FileIsThere(moved.c_str()))
            continue;
        if (FindPin(moved.c_str()) >= 0)
            RemoveMark(i);
        else
            CopyName(mark.name, moved.c_str());
        changed = true;
    }
    if (changed)
    {
        PublishPins();
        SaveGameMarks();
    }
    return changed;
}
