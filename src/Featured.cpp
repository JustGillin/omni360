/*
FILE : Featured.cpp
PROJECT : Omni360
DESCRIPTION : The Store's featured games, from featured.json in the
              repository. See Featured.h.
*/

#include "Featured.h"
#include "HomebrewCatalog.h" // HomebrewKind - the featured homebrew's kinds
#include "Strings.h" // Tr() - every string the UI shows
#include "StoreCatalog.h" // StoreGameByTitleId: only games the Store has
#include "ServiceCheck.h" // GetProbeNotice, when the file hasn't set one
#include "downloadFile.h" // HttpsSession
#include "OutputConsole.h"
#include "cJSON.h"

#include <xtl.h>
#include <stdio.h>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

// The file as it is on the default branch, raw. api.github.com rather than
// raw.githubusercontent.com: it's the host the update check already trusts
// (USERTrust ECC, in TrustAnchors.h).
#define FEATURED_URL    "https://api.github.com/repos/JustGillin/omni360/contents/featured.json"
#define FEATURED_ACCEPT "Accept: application/vnd.github.raw+json\r\n"
#define FEATURED_CACHE  "game:\\Store\\featured.json"
// A copy to try a change with before it's on GitHub: read instead of the
// fetch while it's there, and never kept as the cache.
#define FEATURED_TEST   "game:\\Store\\featured-test.json"
// 0.45.0 and older read featured.json into 64 KB, and keep their old copy
// when it's bigger - so it stays under that (tools/featured.py check), and
// this has room to spare.
#define FEATURED_MAX    (128 * 1024)
// The lists those apps never read - "pc_ports" and "listed_ports" - are in
// ports.json beside it, so they can grow. Fetched after featured.json, and
// kept and tested the same way. An old featured.json that still has them
// is read as before when there's no ports.json.
#define PORTS_URL       "https://api.github.com/repos/JustGillin/omni360/contents/ports.json"
#define PORTS_CACHE     "game:\\Store\\ports.json"
#define PORTS_TEST      "game:\\Store\\ports-test.json"
#define PORTS_MAX       (256 * 1024)

// Until a file says otherwise.
static const unsigned long kBuiltIn[] = { 0x4D5307E6, 0x545407D8, 0x4D530AA4 }; // Halo 3, BioShock, Forza Horizon 2

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static FeaturedSet g_set;
static unsigned long g_changes = 0;
static char g_notice[NOTICE_MAX] = "";

// The featured homebrew, and its releases once they're asked for.
static FeaturedHomebrew g_homebrew[FEATURED_HOMEBREW_MAX];
static int g_homebrewCount = 0;
static unsigned long g_homebrewChanges = 0;
static HANDLE g_fetchDone = NULL;   // set once the file's fetch is over, however it went
static bool g_lookingUp = false;

// ---------------------------------------------------------------------------
// Dates
// ---------------------------------------------------------------------------

// Days since 1970-01-01 (Howard Hinnant's days_from_civil).
static long DaysFromCivil(int y, int m, int d)
{
    y -= (m <= 2) ? 1 : 0;
    const long era = (y >= 0 ? y : y - 399) / 400;
    const long yoe = y - era * 400;
    const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

struct Today
{
    bool known;
    int y, m, d;
};

// An HTTP date: "Mon, 05 Oct 2026 15:20:00 GMT".
static bool ParseHttpDate(const char *text, Today *out)
{
    static const char *const kMonths[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const char *comma = strchr(text, ',');
    if (comma == NULL)
        return false;
    int d = 0, y = 0;
    char month[4] = "";
    if (sscanf(comma + 1, " %d %3s %d", &d, month, &y) != 3)
        return false;
    for (int m = 0; m < 12; ++m)
    {
        if (_stricmp(month, kMonths[m]) == 0 && d >= 1 && d <= 31 && y >= 2020)
        {
            out->known = true;
            out->y = y;
            out->m = m + 1;
            out->d = d;
            return true;
        }
    }
    return false;
}

// The console's own clock - unknown if it's plainly never been set.
static Today ConsoleToday()
{
    SYSTEMTIME now;
    GetSystemTime(&now);
    Today t;
    t.known = (now.wYear >= 2025);
    t.y = now.wYear;
    t.m = now.wMonth;
    t.d = now.wDay;
    return t;
}

// "2026-10-05" as 20261005; 0 if it isn't one.
static long DateNumber(const char *text)
{
    int y = 0, m = 0, d = 0;
    if (text == NULL || sscanf(text, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12 || d < 1 || d > 31)
        return 0;
    return y * 10000L + m * 100L + d;
}

// ---------------------------------------------------------------------------
// Choosing
// ---------------------------------------------------------------------------

// One to five title IDs from a JSON array of hex strings - false unless
// every one is a game the Store has. Past five are left off.
static bool ReadGames(const cJSON *games, FeaturedSet *out)
{
    const int count = cJSON_IsArray(games) ? cJSON_GetArraySize(games) : 0;
    if (count < 1)
        return false;
    out->count = count < FEATURED_MAX_GAMES ? count : FEATURED_MAX_GAMES;
    unsigned long *ids = out->titleIds;
    for (int i = 0; i < out->count; ++i)
    {
        const cJSON *id = cJSON_GetArrayItem(games, i);
        if (!cJSON_IsString(id) || id->valuestring == NULL)
            return false;
        char *end = NULL;
        ids[i] = strtoul(id->valuestring, &end, 16);
        StoreGame game;
        if (end == NULL || *end != '\0' || ids[i] == 0 || !StoreGameByTitleId(ids[i], &game))
        {
            dprintf("[featured] %s isn't a game the Store has - set passed over\n", id->valuestring);
            return false;
        }
    }
    return true;
}

// The notice running today, if there is one, into out - "" otherwise. Its
// dates are optional; a notice without them stands until it leaves the file.
static void ReadNotice(const cJSON *root, const Today &today, char *out, size_t outSize)
{
    out[0] = '\0';
    const cJSON *notice = cJSON_GetObjectItemCaseSensitive(root, "notice");
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(notice, "text");
    if (!cJSON_IsString(text) || text->valuestring == NULL || text->valuestring[0] == '\0')
        return;

    const cJSON *from = cJSON_GetObjectItemCaseSensitive(notice, "from");
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(notice, "to");
    const long first = DateNumber(cJSON_IsString(from) ? from->valuestring : NULL);
    const long last = DateNumber(cJSON_IsString(to) ? to->valuestring : NULL);
    if (first != 0 || last != 0)
    {
        // Dated, so it needs a day to be judged against. Saying nothing
        // beats a notice that outstays the trouble it described.
        if (!today.known)
            return;
        const long now = today.y * 10000L + today.m * 100L + today.d;
        if ((first != 0 && now < first) || (last != 0 && now > last))
            return;
    }

    _snprintf(out, outSize, "%s", text->valuestring);
    out[outSize - 1] = '\0';
    dprintf("[featured] notice: %s\n", out);
}

// ---------------------------------------------------------------------------
// The featured homebrew
// ---------------------------------------------------------------------------

// A repo's "owner/name": letters, digits, '.', '-' and '_', one '/'. It goes
// into a URL, so nothing else.
static bool RepoIsPlain(const char *repo)
{
    int slashes = 0;
    if (repo[0] == '\0' || repo[0] == '/')
        return false;
    for (const char *c = repo; *c != '\0'; ++c)
    {
        if (*c == '/')
            slashes++;
        else if (!isalnum((unsigned char)*c) && *c != '.' && *c != '-' && *c != '_')
            return false;
    }
    return slashes == 1 && repo[strlen(repo) - 1] != '/';
}

// A folder name: it's joined onto a path, so no separators, drive or '..'.
static bool FolderIsPlain(const char *folder)
{
    return folder[0] != '\0' && folder[0] != '.' && strpbrk(folder, "\\/:*?\"<>|") == NULL;
}

static void CopyString(const cJSON *item, const char *key, char *out, size_t outSize)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    _snprintf(out, outSize, "%s", cJSON_IsString(value) ? value->valuestring : "");
    out[outSize - 1] = '\0';
}

// A number the file gives as a JSON number or a hex string ("B428D8A7", for
// a CRC-32): 0 if neither.
static unsigned long long ReadNumber(const cJSON *item, const char *key, bool hex)
{
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(item, key);
    if (cJSON_IsNumber(value) && value->valuedouble > 0)
        return (unsigned long long)value->valuedouble;
    if (cJSON_IsString(value))
        return _strtoui64(value->valuestring, NULL, hex ? 16 : 10);
    return 0;
}

// One file of a port's game, from one "game" object. False if it can't be
// fetched as given: only from Internet Archive - the keys go nowhere else.
static bool ReadPortGameFile(const cJSON *game, PortGameFile &file)
{
    if (!cJSON_IsObject(game))
        return false;
    CopyString(game, "url", file.url, sizeof(file.url));
    CopyString(game, "take", file.types, sizeof(file.types));
    CopyString(game, "save_as", file.saveAs, sizeof(file.saveAs));
    file.size = (unsigned long)ReadNumber(game, "size", false);
    file.crc = (unsigned long)ReadNumber(game, "crc", true);
    file.zipSize = ReadNumber(game, "zip_size", false);
    // A .zip to take the game from, or the game's file itself - ending in
    // the first type, and saved by save_as's name.
    const size_t urlLen = strlen(file.url);
    const size_t typeLen = strcspn(file.types, ";");
    // A port that reads its game as a zip (a MAME set) takes ".zip": that's
    // the game's own file, kept as it is, not one to take files out of.
    const bool zip = urlLen > 4 && _stricmp(file.url + urlLen - 4, ".zip") == 0 &&
                     !(typeLen == 4 && _strnicmp(file.types, ".zip", 4) == 0);
    const bool bare = !zip && file.saveAs[0] != '\0' && typeLen > 1 && urlLen > typeLen &&
                      _strnicmp(file.url + urlLen - typeLen, file.types, typeLen) == 0;
    // A bare file may go in one folder of the port's ("roms\vf.zip"); what
    // comes out of a zip lands beside the port.
    bool savePlain = file.saveAs[0] == '\0' || FolderIsPlain(file.saveAs);
    const char *slash = strchr(file.saveAs, '\\');
    if (!savePlain && bare && slash != NULL && slash - file.saveAs < 48)
    {
        char folder[48];
        memcpy(folder, file.saveAs, slash - file.saveAs);
        folder[slash - file.saveAs] = '\0';
        savePlain = FolderIsPlain(folder) && FolderIsPlain(slash + 1);
    }
    return strncmp(file.url, "https://archive.org/download/", 29) == 0 && urlLen > 33 && (zip || bare) &&
           file.types[0] == '.' && savePlain;
}

// A port's game, from its "game": one object, or a list of them for a game
// of several files (Killer Instinct's zips and discs) - the name is the
// first's. False if any can't be fetched as given. No "game" is a port that
// brings its own (Tomb Raider on OpenLara). An app from before lists left a
// port with one out, rather than fetch only its first file.
static bool ReadPortGame(const cJSON *item, FeaturedHomebrew &hb)
{
    // A plain folder name, or one ending in '*' for a folder whose name
    // starts so (a zip's batrider360_v0.43, as "batrider360_*").
    CopyString(item, "unpack", hb.unpack, sizeof(hb.unpack));
    char unpackName[sizeof(hb.unpack)];
    memcpy(unpackName, hb.unpack, sizeof(unpackName));
    const size_t unpackLen = strlen(unpackName);
    if (unpackLen > 1 && unpackName[unpackLen - 1] == '*')
        unpackName[unpackLen - 1] = '\0';
    if (hb.unpack[0] != '\0' && !FolderIsPlain(unpackName))
        return false;
    // The .xex to start, when the port has several (FOLDER_GAME_XEX_NOTE):
    // a plain file name.
    CopyString(item, "xex", hb.xex, sizeof(hb.xex));
    const size_t xexLen = strlen(hb.xex);
    if (hb.xex[0] != '\0' && (!FolderIsPlain(hb.xex) || xexLen <= 4 || _stricmp(hb.xex + xexLen - 4, ".xex") != 0))
        return false;
    const cJSON *game = cJSON_GetObjectItemCaseSensitive(item, "game");
    hb.gameCount = 0;
    if (game == NULL)
        return true;
    const cJSON *first = cJSON_IsArray(game) ? cJSON_GetArrayItem(game, 0) : game;
    if (!cJSON_IsObject(first))
        return false;
    CopyString(first, "name", hb.gameName, sizeof(hb.gameName));
    if (!cJSON_IsArray(game))
        return ReadPortGameFile(game, hb.games[hb.gameCount++]);
    const cJSON *file = NULL;
    cJSON_ArrayForEach(file, game)
    {
        if (hb.gameCount == PORT_GAME_FILES_MAX || !ReadPortGameFile(file, hb.games[hb.gameCount++]))
            return false;
    }
    return true;
}

// The file's "homebrew" and "ports" lists, and ports.json's "pc_ports" and
// "listed_ports" (featured.json's own, before ports.json, when there's none
// of that) - none if it has none, so taking
// one out of the file takes it off the page. A release already found for the
// same repo and file is kept.
static void ReadHomebrew(const cJSON *root, const cJSON *portsRoot)
{
    // On the heap: the whole list is 750 KB, too much for a thread's stack.
    FeaturedHomebrew *list = (FeaturedHomebrew *)malloc(FEATURED_HOMEBREW_MAX * sizeof(FeaturedHomebrew));
    if (list == NULL)
        return;
    int count = 0;
    static const char *const kLists[4] = { "homebrew", "ports", "pc_ports", "listed_ports" };
    for (int l = 0; l < 4; ++l)
    {
        const bool ports = (l >= 1);
        const bool pc = (l == 2);
        const bool listed = (l == 3);
        const cJSON *from = (pc || listed) && portsRoot != NULL ? portsRoot : root;
        const cJSON *item = NULL;
        cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(from, kLists[l]))
        {
            if (count == FEATURED_HOMEBREW_MAX)
                break;
            FeaturedHomebrew &hb = list[count];
            memset(&hb, 0, sizeof(hb));
            CopyString(item, "name", hb.name, sizeof(hb.name));
            CopyString(item, "author", hb.author, sizeof(hb.author));
            CopyString(item, "description", hb.description, sizeof(hb.description));
            CopyString(item, "repo", hb.repo, sizeof(hb.repo));
            CopyString(item, "asset", hb.asset, sizeof(hb.asset));
            CopyString(item, "folder", hb.folder, sizeof(hb.folder));
            char kind[16];
            CopyString(item, "kind", kind, sizeof(kind));
            hb.kind = ports                             ? HOMEBREW_KIND_PORT
                      : _stricmp(kind, "emulator") == 0 ? HOMEBREW_KIND_EMULATOR
                      : _stricmp(kind, "homebrew") == 0 ? HOMEBREW_KIND_HOMEBREW
                                                        : HOMEBREW_KIND_APP;
            // A port kept on Internet Archive rather than GitHub: its own
            // file there, a .zip or .7z, with the version and date the file
            // gives - so there's no release to ask about.
            CopyString(item, "url", hb.url, sizeof(hb.url));
            const size_t urlLen = strlen(hb.url);
            const bool hosted = ports && urlLen > 33 && strncmp(hb.url, "https://archive.org/download/", 29) == 0 &&
                                (_stricmp(hb.url + urlLen - 4, ".zip") == 0 || _stricmp(hb.url + urlLen - 3, ".7z") == 0);
            if (hosted)
            {
                CopyString(item, "version", hb.version, sizeof(hb.version));
                CopyString(item, "date", hb.published, sizeof(hb.published));
                hb.size = ReadNumber(item, "size", false);
                hb.release = FEATURED_RELEASE_FOUND;
            }
            else
            {
                hb.url[0] = '\0';
            }
            // A PC port's release is only for its version and date: any
            // file of it will do, and it may have none.
            hb.pcRequired = pc;
            if (pc)
            {
                CopyString(item, "pc_steps", hb.pc.steps, sizeof(hb.pc.steps));
                hb.pcInstalls = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "installs")) != 0;
                hb.pcUsb = !hb.pcInstalls && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(item, "usb")) != 0;
            }
            if (pc && (hosted || hb.pc.steps[0] == '\0' || (hb.pcInstalls && hb.asset[0] == '\0')))
            {
                dprintf("[featured] PC port \"%s\" left out: it needs a repo, its pc_steps, and to install an asset\n", hb.name);
                continue;
            }
            // A listed port: its maker's page, and nothing to ask GitHub about.
            hb.listed = listed;
            if (listed)
            {
                CopyString(item, "page", hb.pc.page, sizeof(hb.pc.page));
                hb.asset[0] = '\0';
                hb.release = FEATURED_RELEASE_FOUND;
                // A copy someone else built: who, and their page for it.
                const cJSON *copy = cJSON_GetObjectItemCaseSensitive(item, "copy");
                if (cJSON_IsObject(copy))
                {
                    CopyString(copy, "by", hb.copyBy, sizeof(hb.copyBy));
                    CopyString(copy, "post", hb.copyPost, sizeof(hb.copyPost));
                    CopyString(copy, "note", hb.copyNote, sizeof(hb.copyNote));
                    CopyString(copy, "unpack", hb.unpack, sizeof(hb.unpack));
                    // The unpack folder may end in '*', for a name that starts so.
                    char unpack[sizeof(hb.unpack)];
                    memcpy(unpack, hb.unpack, sizeof(unpack));
                    const size_t n = strlen(unpack);
                    if (n > 1 && unpack[n - 1] == '*')
                        unpack[n - 1] = '\0';
                    if (hb.copyBy[0] == '\0' || strncmp(hb.copyPost, "https://", 8) != 0 ||
                        strpbrk(hb.copyPost, "\"<>") != NULL || (hb.unpack[0] != '\0' && !FolderIsPlain(unpack)))
                    {
                        dprintf("[featured] listed port \"%s\": its copy needs a by, an https post and a plain unpack\n",
                                hb.name);
                        hb.copyBy[0] = hb.copyPost[0] = hb.copyNote[0] = hb.unpack[0] = '\0';
                    }
                }
                if (hb.name[0] == '\0' || !FolderIsPlain(hb.folder) || strncmp(hb.pc.page, "https://", 8) != 0)
                {
                    dprintf("[featured] listed port \"%s\" left out: it needs a name, plain folder and https page\n",
                            hb.name);
                    continue;
                }
                count++;
                continue;
            }
            // A port of several loose files: their names, plain.
            const cJSON *files = cJSON_GetObjectItemCaseSensitive(item, "files");
            bool filesOk = true;
            if (ports && !pc && cJSON_IsArray(files))
            {
                const cJSON *file = NULL;
                cJSON_ArrayForEach(file, files)
                {
                    if (!cJSON_IsString(file) || hb.fileCount == PORT_FILES_MAX ||
                        strlen(file->valuestring) >= sizeof(hb.files[0]) || !FolderIsPlain(file->valuestring))
                    {
                        filesOk = false;
                        break;
                    }
                    _snprintf(hb.files[hb.fileCount], sizeof(hb.files[0]), "%s", file->valuestring);
                    hb.files[hb.fileCount][sizeof(hb.files[0]) - 1] = '\0';
                    hb.fileCount++;
                }
                if (hb.fileCount > 0)
                    hb.asset[0] = '\0';
            }
            if (!filesOk || (hosted && hb.fileCount > 0))
            {
                dprintf("[featured] port \"%s\" left out: its files must be plain names, at most %d\n", hb.name,
                        PORT_FILES_MAX);
                continue;
            }
            if (hb.name[0] == '\0' || !FolderIsPlain(hb.folder) ||
                (!hosted && ((hb.asset[0] == '\0' && !pc && hb.fileCount == 0) || !RepoIsPlain(hb.repo))))
            {
                dprintf("[featured] homebrew \"%s\" left out: it needs a name, repo, asset and plain folder\n", hb.name);
                continue;
            }
            if (ports && (!pc || hb.pcInstalls) && !ReadPortGame(item, hb))
            {
                dprintf("[featured] port \"%s\" left out: its game needs an archive.org zip, a type and plain names\n",
                        hb.name);
                continue;
            }
            count++;
        }
    }

    EnterCriticalSection(&g_lock);
    for (int i = 0; i < count; ++i)
    {
        // One on Internet Archive has its release from the file itself.
        for (int j = 0; j < g_homebrewCount && list[i].repo[0] != '\0' && !list[i].listed; ++j)
        {
            const FeaturedHomebrew &was = g_homebrew[j];
            if (_stricmp(was.repo, list[i].repo) == 0 && _stricmp(was.asset, list[i].asset) == 0)
            {
                list[i].release = was.release;
                memcpy(list[i].version, was.version, sizeof(was.version));
                memcpy(list[i].published, was.published, sizeof(was.published));
                memcpy(list[i].url, was.url, sizeof(was.url));
                list[i].size = was.size;
                memcpy(list[i].fileTags, was.fileTags, sizeof(was.fileTags));
                memcpy(list[i].fileSizes, was.fileSizes, sizeof(was.fileSizes));
                break;
            }
        }
    }
    if (count != g_homebrewCount || memcmp(list, g_homebrew, count * sizeof(list[0])) != 0)
    {
        memcpy(g_homebrew, list, count * sizeof(list[0]));
        g_homebrewCount = count;
        g_homebrewChanges++;
    }
    LeaveCriticalSection(&g_lock);
    free(list);
}

// Today's set from the file's text: an event running today, else this week's
// in the rotation. False if the file gives none that can be used. The
// notice is read whatever comes of the set - the two are unrelated, and a
// file with no usable set can still have something to say.
static bool Choose(const char *text, size_t len, const char *portsText, size_t portsLen, const Today &today,
                   FeaturedSet *out, char *notice, size_t noticeSize)
{
    notice[0] = '\0';
    cJSON *root = cJSON_ParseWithLength(text, len);
    if (root == NULL)
    {
        dprintf("[featured] the file isn't JSON\n");
        return false;
    }
    ReadNotice(root, today, notice, noticeSize);
    cJSON *ports = portsText != NULL && portsLen > 0 ? cJSON_ParseWithLength(portsText, portsLen) : NULL;
    if (portsText != NULL && portsLen > 0 && ports == NULL)
        dprintf("[featured] ports.json isn't JSON\n");
    ReadHomebrew(root, ports);
    cJSON_Delete(ports);

    bool chosen = false;
    if (today.known)
    {
        const long now = today.y * 10000L + today.m * 100L + today.d;
        const cJSON *event = NULL;
        cJSON_ArrayForEach(event, cJSON_GetObjectItemCaseSensitive(root, "events"))
        {
            const cJSON *from = cJSON_GetObjectItemCaseSensitive(event, "from");
            const cJSON *to = cJSON_GetObjectItemCaseSensitive(event, "to");
            const long first = DateNumber(cJSON_IsString(from) ? from->valuestring : NULL);
            const long last = DateNumber(cJSON_IsString(to) ? to->valuestring : NULL);
            if (first == 0 || last == 0 || now < first || now > last)
                continue;
            if (!ReadGames(cJSON_GetObjectItemCaseSensitive(event, "games"), out))
                continue;
            const cJSON *label = cJSON_GetObjectItemCaseSensitive(event, "label");
            _snprintf(out->label, sizeof(out->label), "%s",
                      cJSON_IsString(label) && label->valuestring[0] != '\0' ? label->valuestring : "Featured");
            out->label[sizeof(out->label) - 1] = '\0';
            dprintf("[featured] event \"%s\" (%s to %s)\n", out->label, from->valuestring, to->valuestring);
            chosen = true;
            break;
        }
    }

    const cJSON *rotation = cJSON_GetObjectItemCaseSensitive(root, "rotation");
    const int sets = cJSON_IsArray(rotation) ? cJSON_GetArraySize(rotation) : 0;
    if (!chosen && sets > 0)
    {
        // Weeks from Monday 1970-01-05, so it turns over each Monday; the
        // first set while the date isn't known. A set that won't do gives
        // way to the next.
        const long week = today.known ? (DaysFromCivil(today.y, today.m, today.d) - 4) / 7 : 0;
        for (int tried = 0; tried < sets && !chosen; ++tried)
        {
            const int pick = (int)((week + tried) % sets);
            if (ReadGames(cJSON_GetArrayItem(rotation, pick), out))
            {
                _snprintf(out->label, sizeof(out->label), "%s", Tr(STR_STORE_FEATURED));
                dprintf("[featured] week %ld: set %d of %d\n", week, pick + 1, sets);
                chosen = true;
            }
        }
    }

    cJSON_Delete(root);
    return chosen;
}

static void Publish(const FeaturedSet &set)
{
    EnterCriticalSection(&g_lock);
    const bool changed = memcmp(&g_set, &set, sizeof(set)) != 0;
    g_set = set;
    if (changed)
        g_changes++;
    LeaveCriticalSection(&g_lock);
}

static void PublishNotice(const char *notice)
{
    EnterCriticalSection(&g_lock);
    _snprintf(g_notice, sizeof(g_notice), "%s", notice != NULL ? notice : "");
    g_notice[sizeof(g_notice) - 1] = '\0';
    LeaveCriticalSection(&g_lock);
}

// ---------------------------------------------------------------------------
// Fetching
// ---------------------------------------------------------------------------

// The HTTP client's chatter, failures only.
static void QuietPrint(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    _vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    line[sizeof(line) - 1] = '\0';
    if (strstr(line, "ERROR") != NULL || strstr(line, "Failed") != NULL || strstr(line, "failed") != NULL)
        dprintf("%s", line);
}

static DWORD WINAPI FetchOnce(LPVOID);

// A kept or test copy, read whole into out (max bytes, plus room for a NUL).
// 0 if it isn't there.
static size_t ReadKept(const char *path, char *out, size_t max)
{
    FILE *in = fopen(path, "rb");
    if (in == NULL)
        return 0;
    const size_t len = fread(out, 1, max, in);
    fclose(in);
    out[len] = '\0';
    return len;
}

// The fetch, then word that it's over - the homebrew's releases wait on it.
static DWORD WINAPI FetchEntry(LPVOID param)
{
    const DWORD result = FetchOnce(param);
    if (g_fetchDone != NULL)
        SetEvent(g_fetchDone);
    return result;
}

static DWORD WINAPI FetchOnce(LPVOID)
{
    char *reply = (char *)malloc(FEATURED_MAX + 1);
    char *ports = (char *)malloc(PORTS_MAX + 1);
    HttpsSession *session = HttpsSessionOpen(QuietPrint);
    if (reply == NULL || ports == NULL || session == NULL)
    {
        free(reply);
        free(ports);
        HttpsSessionClose(session);
        return 0;
    }

    unsigned long long len = FEATURED_MAX;
    int status = 0;
    char date[64] = "";
    FILE *test = fopen(FEATURED_TEST, "rb");
    if (test != NULL)
    {
        len = fread(reply, 1, FEATURED_MAX, test);
        fclose(test);
        status = 200;
        dprintf("[featured] reading %s, not GitHub's\n", FEATURED_TEST);
    }
    else
    {
        status = HttpsSessionGet(session, FEATURED_URL, FEATURED_ACCEPT, reply, &len);
        HttpsSessionServerDate(session, date, sizeof(date));
    }

    // ports.json: the test copy beside a test featured.json, else GitHub's,
    // else the one kept last time.
    unsigned long long portsLen = 0;
    bool portsFresh = false;
    if (test != NULL)
    {
        portsLen = ReadKept(PORTS_TEST, ports, PORTS_MAX);
        if (portsLen > 0)
            dprintf("[featured] reading %s, not GitHub's\n", PORTS_TEST);
    }
    else if (status == 200)
    {
        portsLen = PORTS_MAX;
        const int portsStatus = HttpsSessionGet(session, PORTS_URL, FEATURED_ACCEPT, ports, &portsLen);
        portsFresh = portsStatus == 200 && portsLen <= PORTS_MAX;
        if (!portsFresh)
        {
            dprintf("[featured] couldn't fetch ports.json: HTTP %d - using the kept one\n", portsStatus);
            portsLen = 0;
        }
    }
    if (portsLen == 0)
        portsLen = ReadKept(PORTS_CACHE, ports, PORTS_MAX);
    HttpsSessionClose(session);

    Today today;
    memset(&today, 0, sizeof(today));
    if (!ParseHttpDate(date, &today))
        today = ConsoleToday();

    FeaturedSet set;
    memset(&set, 0, sizeof(set));
    char notice[NOTICE_MAX] = "";
    if (status == 200 && len <= FEATURED_MAX)
    {
        reply[len] = '\0';
        ports[portsLen] = '\0';
        const bool chosen = Choose(reply, (size_t)len, ports, (size_t)portsLen, today, &set, notice, sizeof(notice));
        PublishNotice(notice);
        if (chosen)
        {
            Publish(set);
            // Kept for next time, and for offline - not a test copy.
            FILE *out = test == NULL ? fopen(FEATURED_CACHE, "wb") : NULL;
            if (out != NULL)
            {
                fwrite(reply, 1, (size_t)len, out);
                fclose(out);
            }
            out = portsFresh ? fopen(PORTS_CACHE, "wb") : NULL;
            if (out != NULL)
            {
                fwrite(ports, 1, (size_t)portsLen, out);
                fclose(out);
            }
        }
    }
    else
    {
        dprintf("[featured] couldn't fetch featured.json: HTTP %d - keeping what's there\n", status);
    }
    free(reply);
    free(ports);
    return 0;
}

void StartFeatured()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }

    // The built-in three, then the kept file's choice by the console's
    // clock, then - shortly - the fetched file's by GitHub's.
    FeaturedSet set;
    memset(&set, 0, sizeof(set));
    memcpy(set.titleIds, kBuiltIn, sizeof(kBuiltIn));
    set.count = sizeof(kBuiltIn) / sizeof(kBuiltIn[0]);
    _snprintf(set.label, sizeof(set.label), "%s", Tr(STR_STORE_FEATURED));

    char *kept = (char *)malloc(FEATURED_MAX + 1);
    char *keptPorts = (char *)malloc(PORTS_MAX + 1);
    const size_t len = kept != NULL ? ReadKept(FEATURED_CACHE, kept, FEATURED_MAX) : 0;
    if (len > 0)
    {
        const size_t portsLen = keptPorts != NULL ? ReadKept(PORTS_CACHE, keptPorts, PORTS_MAX) : 0;
        FeaturedSet fromFile;
        memset(&fromFile, 0, sizeof(fromFile));
        char notice[NOTICE_MAX] = "";
        if (Choose(kept, len, keptPorts, portsLen, ConsoleToday(), &fromFile, notice, sizeof(notice)))
            set = fromFile;
        PublishNotice(notice);
    }
    free(kept);
    free(keptPorts);
    Publish(set);

    if (g_fetchDone == NULL)
        g_fetchDone = CreateEvent(NULL, TRUE, FALSE, NULL);
    HANDLE thread = CreateThread(NULL, 256 * 1024, FetchEntry, NULL, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        if (g_fetchDone != NULL)
            SetEvent(g_fetchDone);
        return;
    }
#ifdef _XBOX
    XSetThreadProcessor(thread, 5); // with the update check and the art workers: one request
#endif
    ResumeThread(thread);
    CloseHandle(thread);
}

void GetFeatured(FeaturedSet *out, unsigned long *changeCount)
{
    if (!g_lockReady)
    {
        memset(out, 0, sizeof(*out));
        memcpy(out->titleIds, kBuiltIn, sizeof(kBuiltIn));
        out->count = sizeof(kBuiltIn) / sizeof(kBuiltIn[0]);
        _snprintf(out->label, sizeof(out->label), "%s", Tr(STR_STORE_FEATURED));
        if (changeCount != NULL)
            *changeCount = 0;
        return;
    }
    EnterCriticalSection(&g_lock);
    *out = g_set;
    if (changeCount != NULL)
        *changeCount = g_changes;
    LeaveCriticalSection(&g_lock);
}

void GetServiceNotice(char *out, size_t outSize)
{
    if (out == NULL || outSize == 0)
        return;
    out[0] = '\0';
    if (g_lockReady)
    {
        EnterCriticalSection(&g_lock);
        _snprintf(out, outSize, "%s", g_notice);
        out[outSize - 1] = '\0';
        LeaveCriticalSection(&g_lock);
    }

    // The file wins: it can say things no measurement here can know, and
    // it's how a notice gets out without a release. Only when it has
    // nothing to say does the console's own verdict show.
    if (out[0] == '\0')
        GetProbeNotice(out, outSize);
}

// ---------------------------------------------------------------------------
// The featured homebrew's releases
// ---------------------------------------------------------------------------

#define RELEASE_URL     "https://api.github.com/repos/%s/releases/latest"
// A repo whose every release is a pre-release (VCS360's betas) has no
// "latest": its newest release, of any kind, is the one asked for then.
#define NEWEST_URL      "https://api.github.com/repos/%s/releases?per_page=1"
// A port of several files (Featured.h's "files"): the newest releases, each
// file taken from the newest that has it.
#define RELEASES_LIST_URL "https://api.github.com/repos/%s/releases?per_page=10"
#define RELEASE_ACCEPT  "Accept: application/vnd.github+json\r\n"
#define RELEASE_MAX     (256 * 1024) // a release's notes are in the reply too; Tube360's was 23 KB
// Every entry's latest release in one file, looked up each hour by the
// Releases workflow (tools/resolve_releases.py) and kept on the store-data
// branch, so a start asks GitHub once rather than once per entry: GitHub lets
// a console that doesn't sign in make 60 requests an hour, and there are
// about 50 entries. Only an entry the file doesn't have is asked about here.
#define RELEASES_URL    "https://api.github.com/repos/JustGillin/omni360/contents/releases.json?ref=store-data"
#define RELEASES_CACHE  "game:\\Store\\releases.json"
#define RELEASES_STALE  3 // days: older than this, the workflow has stopped, so ask GitHub

static bool EndsWith(const char *text, const char *end)
{
    const size_t n = strlen(text), m = strlen(end);
    return m <= n && _stricmp(text + n - m, end) == 0;
}

// A release file's name against "asset": how it ends, or with one '*', how
// it starts and ends - "Dusklight-Xbox360-*.zip", where a release has a zip
// for another system beside the Xbox 360's.
static bool AssetMatches(const char *name, const char *asset)
{
    const char *star = strchr(asset, '*');
    if (star == NULL)
        return EndsWith(name, asset);
    const size_t head = (size_t)(star - asset), tail = strlen(star + 1);
    return strlen(name) >= head + tail && _strnicmp(name, asset, head) == 0 && EndsWith(name, star + 1);
}

// The latest release's file for hb from GitHub's reply: version, date,
// address and size into *hb. FEATURED_RELEASE_FOUND or _NO_FILE. The reply
// is one release, or for NEWEST_URL a list of one.
static int ReadRelease(const char *reply, size_t len, FeaturedHomebrew *hb)
{
    cJSON *parsed = cJSON_ParseWithLength(reply, len);
    if (parsed == NULL)
        return FEATURED_RELEASE_FAILED;
    const cJSON *root = cJSON_IsArray(parsed) ? cJSON_GetArrayItem(parsed, 0) : parsed;
    int result = FEATURED_RELEASE_NO_FILE;

    // Only a file of this repo's own releases, on github.com.
    char prefix[160];
    _snprintf(prefix, sizeof(prefix), "https://github.com/%s/releases/download/", hb->repo);
    prefix[sizeof(prefix) - 1] = '\0';

    const cJSON *asset = NULL;
    cJSON_ArrayForEach(asset, cJSON_GetObjectItemCaseSensitive(root, "assets"))
    {
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(asset, "name");
        const cJSON *url = cJSON_GetObjectItemCaseSensitive(asset, "browser_download_url");
        const cJSON *size = cJSON_GetObjectItemCaseSensitive(asset, "size");
        if (!cJSON_IsString(name) || !cJSON_IsString(url) || !AssetMatches(name->valuestring, hb->asset))
            continue;
        if (_strnicmp(url->valuestring, prefix, strlen(prefix)) != 0 ||
            strlen(url->valuestring) >= sizeof(hb->url))
            continue;
        _snprintf(hb->url, sizeof(hb->url), "%s", url->valuestring);
        hb->url[sizeof(hb->url) - 1] = '\0';
        hb->size = cJSON_IsNumber(size) && size->valuedouble > 0 ? (unsigned long long)size->valuedouble : 0;
        CopyString(root, "tag_name", hb->version, sizeof(hb->version));
        CopyString(root, "published_at", hb->published, sizeof(hb->published));
        hb->published[10] = '\0'; // "2026-12-05T14:57:51Z": the date, less the time
        result = FEATURED_RELEASE_FOUND;
        break;
    }
    cJSON_Delete(parsed);
    return result;
}

// A port of several files from GitHub's list of its newest releases: each
// file from the newest full release that has it, with its size; the version
// and date are the newest release's. _NO_FILE if any of them is in none.
static int ReadReleaseFiles(const char *reply, size_t len, FeaturedHomebrew *hb)
{
    cJSON *parsed = cJSON_ParseWithLength(reply, len);
    if (parsed == NULL || !cJSON_IsArray(parsed))
    {
        cJSON_Delete(parsed);
        return FEATURED_RELEASE_FAILED;
    }
    char prefix[160];
    _snprintf(prefix, sizeof(prefix), "https://github.com/%s/releases/download/", hb->repo);
    prefix[sizeof(prefix) - 1] = '\0';

    bool newest = true;
    int found = 0;
    unsigned long long total = 0;
    memset(hb->fileTags, 0, sizeof(hb->fileTags));
    memset(hb->fileSizes, 0, sizeof(hb->fileSizes));
    const cJSON *release = NULL;
    cJSON_ArrayForEach(release, parsed)
    {
        if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(release, "prerelease")) ||
            cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(release, "draft")))
            continue;
        char tag[sizeof(hb->fileTags[0])];
        CopyString(release, "tag_name", tag, sizeof(tag));
        if (tag[0] == '\0' || strpbrk(tag, "/?#% \"") != NULL)
            continue;
        if (newest)
        {
            _snprintf(hb->version, sizeof(hb->version), "%s", tag);
            hb->version[sizeof(hb->version) - 1] = '\0';
            CopyString(release, "published_at", hb->published, sizeof(hb->published));
            hb->published[10] = '\0';
            newest = false;
        }
        const cJSON *asset = NULL;
        cJSON_ArrayForEach(asset, cJSON_GetObjectItemCaseSensitive(release, "assets"))
        {
            const cJSON *name = cJSON_GetObjectItemCaseSensitive(asset, "name");
            const cJSON *url = cJSON_GetObjectItemCaseSensitive(asset, "browser_download_url");
            const cJSON *size = cJSON_GetObjectItemCaseSensitive(asset, "size");
            if (!cJSON_IsString(name) || !cJSON_IsString(url) ||
                _strnicmp(url->valuestring, prefix, strlen(prefix)) != 0)
                continue;
            for (int f = 0; f < hb->fileCount; ++f)
            {
                if (hb->fileTags[f][0] != '\0' || _stricmp(name->valuestring, hb->files[f]) != 0)
                    continue;
                memcpy(hb->fileTags[f], tag, sizeof(tag));
                hb->fileSizes[f] = cJSON_IsNumber(size) && size->valuedouble > 0 ? (unsigned long long)size->valuedouble : 0;
                total += hb->fileSizes[f];
                found++;
            }
        }
    }
    cJSON_Delete(parsed);
    if (found < hb->fileCount)
    {
        memset(hb->fileTags, 0, sizeof(hb->fileTags));
        return FEATURED_RELEASE_NO_FILE;
    }
    hb->size = total;
    // The first file's address, as one asset's would be.
    _snprintf(hb->url, sizeof(hb->url), "%s%s/%s", prefix, hb->fileTags[0], hb->files[0]);
    hb->url[sizeof(hb->url) - 1] = '\0';
    return FEATURED_RELEASE_FOUND;
}

// hb's release from releases.json's entry for it: FEATURED_RELEASE_FOUND,
// _NO_FILE, or _ASKING when the entry won't do and GitHub is to be asked.
static int ReadListedRelease(const cJSON *r, FeaturedHomebrew *hb)
{
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r, "none")))
        return FEATURED_RELEASE_NO_FILE;
    char prefix[160];
    _snprintf(prefix, sizeof(prefix), "https://github.com/%s/releases/download/", hb->repo);
    prefix[sizeof(prefix) - 1] = '\0';
    const cJSON *url = cJSON_GetObjectItemCaseSensitive(r, "url");
    const cJSON *size = cJSON_GetObjectItemCaseSensitive(r, "size");
    if (!cJSON_IsString(url) || _strnicmp(url->valuestring, prefix, strlen(prefix)) != 0 ||
        strlen(url->valuestring) >= sizeof(hb->url))
        return FEATURED_RELEASE_ASKING;
    _snprintf(hb->url, sizeof(hb->url), "%s", url->valuestring);
    hb->url[sizeof(hb->url) - 1] = '\0';
    hb->size = cJSON_IsNumber(size) && size->valuedouble > 0 ? (unsigned long long)size->valuedouble : 0;
    CopyString(r, "version", hb->version, sizeof(hb->version));
    CopyString(r, "published", hb->published, sizeof(hb->published));
    return FEATURED_RELEASE_FOUND;
}

// Fills in every entry of list that releases.json answers, as
// FEATURED_RELEASE_FOUND or _NO_FILE; the rest stay _ASKING. The file is
// fetched, else the copy kept from last time is read; either is ignored once
// it's older than RELEASES_STALE days. Returns how many it answered.
static int ApplyReleasesFile(HttpsSession *session, char *reply, FeaturedHomebrew *list, int count)
{
    unsigned long long len = RELEASE_MAX;
    int status = HttpsSessionGet(session, RELEASES_URL, FEATURED_ACCEPT, reply, &len);
    Today today;
    memset(&today, 0, sizeof(today));
    char date[64] = "";
    if (status == 200 && len <= RELEASE_MAX)
    {
        HttpsSessionServerDate(session, date, sizeof(date));
        FILE *out = fopen(RELEASES_CACHE, "wb");
        if (out != NULL)
        {
            fwrite(reply, 1, (size_t)len, out);
            fclose(out);
        }
    }
    else
    {
        FILE *in = fopen(RELEASES_CACHE, "rb");
        len = in != NULL ? fread(reply, 1, RELEASE_MAX, in) : 0;
        if (in != NULL)
            fclose(in);
        dprintf("[featured] releases.json: HTTP %d - %s\n", status, len > 0 ? "reading the kept copy" : "none kept");
        if (len == 0)
            return 0;
    }
    if (!ParseHttpDate(date, &today))
        today = ConsoleToday();
    reply[len] = '\0';

    cJSON *root = cJSON_ParseWithLength(reply, (size_t)len);
    if (root == NULL)
        return 0;
    char updated[16] = "";
    CopyString(root, "updated", updated, sizeof(updated));
    int y = 0, m = 0, d = 0;
    if (sscanf(updated, "%d-%d-%d", &y, &m, &d) != 3 ||
        (today.known && DaysFromCivil(today.y, today.m, today.d) - DaysFromCivil(y, m, d) > RELEASES_STALE))
    {
        dprintf("[featured] releases.json is from %s: too old, asking GitHub\n", updated);
        cJSON_Delete(root);
        return 0;
    }
    int answered = 0;
    const cJSON *r = NULL;
    cJSON_ArrayForEach(r, cJSON_GetObjectItemCaseSensitive(root, "releases"))
    {
        char repo[sizeof(list[0].repo)], asset[sizeof(list[0].asset)];
        CopyString(r, "repo", repo, sizeof(repo));
        CopyString(r, "asset", asset, sizeof(asset));
        for (int i = 0; i < count; ++i)
        {
            FeaturedHomebrew &hb = list[i];
            // One of several files is asked about itself: the file has one asset each.
            if (hb.release != FEATURED_RELEASE_ASKING || hb.fileCount > 0 || _stricmp(hb.repo, repo) != 0 ||
                _stricmp(hb.asset, asset) != 0)
                continue;
            hb.release = ReadListedRelease(r, &hb);
            if (hb.release != FEATURED_RELEASE_ASKING)
                answered++;
        }
    }
    cJSON_Delete(root);
    dprintf("[featured] releases.json (%s) answered %d of %d\n", updated, answered, count);
    return answered;
}

static void SetRelease(const char *repo, const char *asset, const FeaturedHomebrew *from, int release)
{
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < g_homebrewCount; ++i)
    {
        FeaturedHomebrew &hb = g_homebrew[i];
        if (_stricmp(hb.repo, repo) != 0 || _stricmp(hb.asset, asset) != 0)
            continue;
        hb.release = release;
        if (from != NULL)
        {
            memcpy(hb.version, from->version, sizeof(hb.version));
            memcpy(hb.published, from->published, sizeof(hb.published));
            memcpy(hb.url, from->url, sizeof(hb.url));
            hb.size = from->size;
            memcpy(hb.fileTags, from->fileTags, sizeof(hb.fileTags));
            memcpy(hb.fileSizes, from->fileSizes, sizeof(hb.fileSizes));
        }
    }
    g_homebrewChanges++;
    LeaveCriticalSection(&g_lock);
}

static DWORD WINAPI LookUpEntry(LPVOID)
{
    // The file first: a first start has no list until it's fetched.
    if (g_fetchDone != NULL)
        WaitForSingleObject(g_fetchDone, 30 * 1000);

    // On the heap, as ReadHomebrew's.
    FeaturedHomebrew *list = (FeaturedHomebrew *)malloc(FEATURED_HOMEBREW_MAX * sizeof(FeaturedHomebrew));
    int count = 0;
    EnterCriticalSection(&g_lock);
    for (int i = 0; list != NULL && i < g_homebrewCount; ++i)
    {
        if (g_homebrew[i].release == FEATURED_RELEASE_FOUND || g_homebrew[i].release == FEATURED_RELEASE_NO_FILE)
            continue;
        g_homebrew[i].release = FEATURED_RELEASE_ASKING;
        list[count++] = g_homebrew[i];
    }
    g_homebrewChanges++;
    LeaveCriticalSection(&g_lock);

    char *reply = count > 0 ? (char *)malloc(RELEASE_MAX + 1) : NULL;
    HttpsSession *session = reply != NULL ? HttpsSessionOpen(QuietPrint) : NULL;
    if (session != NULL)
        ApplyReleasesFile(session, reply, list, count);
    for (int i = 0; i < count; ++i)
    {
        FeaturedHomebrew &hb = list[i];
        if (hb.release != FEATURED_RELEASE_ASKING)
        {
            SetRelease(hb.repo, hb.asset, hb.release == FEATURED_RELEASE_FOUND ? &hb : NULL, hb.release);
            continue;
        }
        int release = FEATURED_RELEASE_FAILED;
        if (session != NULL && hb.fileCount > 0)
        {
            // Several files: its newest releases, in one request.
            char url[200];
            _snprintf(url, sizeof(url), RELEASES_LIST_URL, hb.repo);
            url[sizeof(url) - 1] = '\0';
            unsigned long long len = RELEASE_MAX;
            const int status = HttpsSessionGet(session, url, RELEASE_ACCEPT, reply, &len);
            if (status == 200 && len <= RELEASE_MAX)
            {
                reply[len] = '\0';
                release = ReadReleaseFiles(reply, (size_t)len, &hb);
            }
            dprintf("[featured] %s: HTTP %d, %s, %d files\n", hb.repo, status,
                    release == FEATURED_RELEASE_FOUND ? hb.version : "not all its files", hb.fileCount);
        }
        else if (session != NULL)
        {
            char url[200];
            _snprintf(url, sizeof(url), RELEASE_URL, hb.repo);
            url[sizeof(url) - 1] = '\0';
            unsigned long long len = RELEASE_MAX;
            int status = HttpsSessionGet(session, url, RELEASE_ACCEPT, reply, &len);
            if (status == 404)
            {
                _snprintf(url, sizeof(url), NEWEST_URL, hb.repo);
                url[sizeof(url) - 1] = '\0';
                len = RELEASE_MAX;
                status = HttpsSessionGet(session, url, RELEASE_ACCEPT, reply, &len);
                if (status == 200 && len <= RELEASE_MAX && len < 8)
                    status = 404; // "[]": no release at all
            }
            if (status == 200 && len <= RELEASE_MAX)
            {
                reply[len] = '\0';
                release = ReadRelease(reply, (size_t)len, &hb);
            }
            else if (status == 404)
            {
                release = FEATURED_RELEASE_NO_FILE; // no release at all
            }
            dprintf("[featured] %s: HTTP %d, %s %s\n", hb.repo, status,
                    release == FEATURED_RELEASE_FOUND ? hb.version : "no file ending",
                    release == FEATURED_RELEASE_FOUND ? hb.url : hb.asset);
        }
        SetRelease(hb.repo, hb.asset, release == FEATURED_RELEASE_FOUND ? &hb : NULL, release);
    }
    HttpsSessionClose(session);
    free(reply);
    free(list);

    EnterCriticalSection(&g_lock);
    g_lookingUp = false;
    LeaveCriticalSection(&g_lock);
    return 0;
}

void LookUpFeaturedHomebrew()
{
    if (!g_lockReady)
        return;
    EnterCriticalSection(&g_lock);
    bool needed = !g_lookingUp;
    if (needed)
    {
        // Something to ask about - or a list that may yet come.
        needed = (g_homebrewCount == 0);
        for (int i = 0; i < g_homebrewCount && !needed; ++i)
            needed = g_homebrew[i].release == FEATURED_RELEASE_NOT_ASKED ||
                     g_homebrew[i].release == FEATURED_RELEASE_FAILED;
    }
    if (needed)
        g_lookingUp = true;
    LeaveCriticalSection(&g_lock);
    if (!needed)
        return;

    HANDLE thread = CreateThread(NULL, 256 * 1024, LookUpEntry, NULL, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        g_lookingUp = false;
        LeaveCriticalSection(&g_lock);
        return;
    }
#ifdef _XBOX
    XSetThreadProcessor(thread, 5);
#endif
    ResumeThread(thread);
    CloseHandle(thread);
}

int GetFeaturedHomebrew(FeaturedHomebrew *out, int max, unsigned long *changeCount)
{
    if (!g_lockReady)
    {
        if (changeCount != NULL)
            *changeCount = 0;
        return 0;
    }
    EnterCriticalSection(&g_lock);
    const int count = g_homebrewCount < max ? g_homebrewCount : max;
    memcpy(out, g_homebrew, count * sizeof(out[0]));
    if (changeCount != NULL)
        *changeCount = g_homebrewChanges;
    LeaveCriticalSection(&g_lock);
    return count;
}

#define PORT_GAME_NOTE "Omni360-game.txt"

void NotePortGame(const char *folder, const char *gameUrl)
{
    char path[700];
    _snprintf(path, sizeof(path), "%s\\" PORT_GAME_NOTE, folder);
    path[sizeof(path) - 1] = '\0';
    FILE *f = fopen(path, "wb");
    if (f == NULL)
        return;
    fputs(gameUrl, f);
    fclose(f);
}

bool PortGameNoted(const char *folder, const char *gameUrl)
{
    char path[700];
    _snprintf(path, sizeof(path), "%s\\" PORT_GAME_NOTE, folder);
    path[sizeof(path) - 1] = '\0';
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    char noted[320];
    const size_t n = fread(noted, 1, sizeof(noted) - 1, f);
    fclose(f);
    noted[n] = '\0';
    return gameUrl[0] != '\0' && strcmp(noted, gameUrl) == 0;
}
