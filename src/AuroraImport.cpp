/*
FILE : AuroraImport.cpp
PROJECT : Omni360
DESCRIPTION : Reads Aurora's library, favourites, recents, folders, covers, wallpapers and the
              title updates turned on. See AuroraImport.h.
*/

#ifdef _XBOX
#include <xtl.h>
#else
#include <windows.h>
#endif

#include "AuroraImport.h"
#include "AuroraAsset.h"
#include "SqliteRead.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AURORA_DB_MAX    (32UL << 20)
#define AURORA_ASSET_MAX (8UL << 20)
#define MAX_DEVICES      16

static bool Exists(const char *path)
{
    return GetFileAttributesA(path) != (DWORD)-1;
}

static bool IsAuroraFolder(const char *dir)
{
    char db[300];
    _snprintf(db, sizeof(db), "%s\\Data\\Databases\\content.db", dir);
    db[sizeof(db) - 1] = '\0';
    return Exists(db);
}

// Each folder in dir, one level down, holding Aurora.
static bool FindIn(const char *dir, char *root, int rootSize)
{
    char pattern[300];
    _snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    pattern[sizeof(pattern) - 1] = '\0';
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    do
    {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.')
            continue;
        char sub[300];
        _snprintf(sub, sizeof(sub), "%s\\%s", dir, fd.cFileName);
        sub[sizeof(sub) - 1] = '\0';
        if (IsAuroraFolder(sub))
        {
            _snprintf(root, rootSize, "%s", sub);
            root[rootSize - 1] = '\0';
            found = true;
        }
    } while (!found && FindNextFileA(h, &fd));
    FindClose(h);
    return found;
}

bool FindAurora(char *root, int rootSize)
{
    static const char *kDrives[] = { "Hdd1:", "Usb0:", "Usb1:", "Usb2:", "UsbMu0:", "UsbMu1:", "UsbMu2:" };
    const int drives = sizeof(kDrives) / sizeof(kDrives[0]);
    // The usual places first, on every drive; then a look around.
    for (int i = 0; i < drives; ++i)
    {
        static const char *kPlaces[] = { "Aurora", "Apps\\Aurora", "Dashboards\\Aurora", "Dashboard\\Aurora" };
        for (int p = 0; p < 4; ++p)
        {
            char dir[300];
            _snprintf(dir, sizeof(dir), "%s\\%s", kDrives[i], kPlaces[p]);
            dir[sizeof(dir) - 1] = '\0';
            if (IsAuroraFolder(dir))
            {
                _snprintf(root, rootSize, "%s", dir);
                root[rootSize - 1] = '\0';
                return true;
            }
        }
    }
    for (int i = 0; i < drives; ++i)
    {
        char apps[64];
        _snprintf(apps, sizeof(apps), "%s\\Apps", kDrives[i]);
        apps[sizeof(apps) - 1] = '\0';
        if (FindIn(apps, root, rootSize) || FindIn(kDrives[i], root, rootSize))
            return true;
    }
    return false;
}

// ---- Reading the tables ----------------------------------------------------

struct Device
{
    char id[64];
    char mount[16]; // "Hdd1:"
};

struct ScanPathRow
{
    long long id;
    char device[64];
};

struct ReadCtx
{
    AuroraData *data;
    Device devices[MAX_DEVICES];
    int deviceCount;
    ScanPathRow scan[AURORA_MAX_PATHS];
    int scanCount;
    long long active[AURORA_MAX_UPDATES]; // ActiveTitleUpdates' TitleUpdateIds
    int activeCount;
};

static const char *MountOf(const ReadCtx &c, const char *deviceId)
{
    for (int i = 0; i < c.deviceCount; ++i)
        if (_stricmp(c.devices[i].id, deviceId) == 0)
            return c.devices[i].mount;
    return NULL;
}

static bool DeviceRow(void *ctx, const SqlValue *v, int n, long long)
{
    ReadCtx *c = (ReadCtx *)ctx;
    if (n < 4 || c->deviceCount >= MAX_DEVICES)
        return true;
    Device &d = c->devices[c->deviceCount];
    SqlText(v[0], d.id, sizeof(d.id));
    SqlText(v[3], d.mount, sizeof(d.mount));
    // Aurora's own "Game:" is where it runs from, not a drive.
    if (d.mount[0] != '\0' && _stricmp(d.mount, "Game:") != 0)
        c->deviceCount++;
    return true;
}

static void Join(char *out, int size, const char *mount, const char *dir)
{
    // Directory starts at the drive's root: "\content\...".
    _snprintf(out, size, "%s%s%s", mount, dir[0] == '\\' ? "" : "\\", dir);
    out[size - 1] = '\0';
    const int len = (int)strlen(out);
    if (len > 0 && out[len - 1] == '\\' && len > 1 && out[len - 2] != ':')
        out[len - 1] = '\0';
}

static bool ScanPathRowFn(void *ctx, const SqlValue *v, int n, long long rowid)
{
    ReadCtx *c = (ReadCtx *)ctx;
    if (n < 5 || c->scanCount >= AURORA_MAX_PATHS)
        return true;
    char path[260], device[64], script[32];
    SqlText(v[1], path, sizeof(path));
    SqlText(v[2], device, sizeof(device));
    SqlText(v[4], script, sizeof(script));
    ScanPathRow &row = c->scan[c->scanCount++];
    row.id = rowid;
    _snprintf(row.device, sizeof(row.device), "%s", device);
    row.device[sizeof(row.device) - 1] = '\0';

    const char *mount = MountOf(*c, device);
    if (mount == NULL || c->data->pathCount >= AURORA_MAX_PATHS)
        return true;
    AuroraScanPath &p = c->data->paths[c->data->pathCount++];
    Join(p.path, sizeof(p.path), mount, path);
    p.depth = (int)v[3].i;
    // The scan's script says what the folder holds; "" is games.
    p.kind = _stricmp(script, "Emulators") == 0      ? AURORA_PATH_EMULATORS
             : _stricmp(script, "Homebrew") == 0     ? AURORA_PATH_HOMEBREW
             : _stricmp(script, "Applications") == 0 ? AURORA_PATH_APPS
                                                     : AURORA_PATH_GAMES;
    return true;
}

static bool GameRow(void *ctx, const SqlValue *v, int n, long long rowid)
{
    ReadCtx *c = (ReadCtx *)ctx;
    AuroraData *d = c->data;
    if (n < 29 || d->count >= AURORA_MAX_GAMES)
        return d->count < AURORA_MAX_GAMES;
    AuroraGame &g = d->games[d->count];
    memset(&g, 0, sizeof(g));
    g.id = rowid;
    g.titleId = (unsigned long)(v[3].i & 0xFFFFFFFF);
    g.contentType = (unsigned long)(v[22].i & 0xFFFFFFFF);
    SqlText(v[2], g.executable, sizeof(g.executable));
    SqlText(v[8], g.name, sizeof(g.name));
    char dir[260];
    SqlText(v[1], dir, sizeof(dir));
    const long long scanId = v[28].i;
    for (int i = 0; i < c->scanCount; ++i)
        if (c->scan[i].id == scanId)
        {
            const char *mount = MountOf(*c, c->scan[i].device);
            if (mount != NULL)
                Join(g.path, sizeof(g.path), mount, dir);
            break;
        }
    d->count++;
    return true;
}

static AuroraGame *GameById(AuroraData *d, long long id)
{
    for (int i = 0; i < d->count; ++i)
        if (d->games[i].id == id)
            return &d->games[i];
    return NULL;
}

static bool FavouriteRow(void *ctx, const SqlValue *v, int n, long long)
{
    if (n < 2)
        return true;
    AuroraGame *g = GameById(((ReadCtx *)ctx)->data, v[1].i);
    if (g != NULL)
        g->favourite = true;
    return true;
}

static bool RecentRow(void *ctx, const SqlValue *v, int n, long long)
{
    if (n < 3)
        return true;
    AuroraGame *g = GameById(((ReadCtx *)ctx)->data, v[2].i);
    const unsigned long long when = (unsigned long long)v[1].i;
    if (g != NULL && when > g->played)
        g->played = when;
    return true;
}

static bool ActiveUpdateRow(void *ctx, const SqlValue *v, int n, long long)
{
    ReadCtx *c = (ReadCtx *)ctx;
    if (n >= 2 && c->activeCount < AURORA_MAX_UPDATES)
        c->active[c->activeCount++] = v[1].i;
    return true;
}

// TitleUpdates: Id, DisplayName, FileName, LiveDeviceId, LivePath, TitleId,
// MediaId, BaseVersion, Version, Hash, BackupPath, FileSize. Only the ones
// ActiveTitleUpdates names are kept.
static bool UpdateRow(void *ctx, const SqlValue *v, int n, long long rowid)
{
    ReadCtx *c = (ReadCtx *)ctx;
    AuroraData *d = c->data;
    if (n < 11 || d->updateCount >= AURORA_MAX_UPDATES)
        return true;
    bool on = false;
    for (int i = 0; i < c->activeCount && !on; ++i)
        on = c->active[i] == rowid;
    if (!on)
        return true;

    AuroraTitleUpdate &u = d->updates[d->updateCount];
    memset(&u, 0, sizeof(u));
    u.titleId = (unsigned long)(v[5].i & 0xFFFFFFFF);
    SqlText(v[1], u.name, sizeof(u.name));
    SqlText(v[9], u.contentId, sizeof(u.contentId));
    char file[128], device[64], live[260], backup[300];
    SqlText(v[2], file, sizeof(file));
    SqlText(v[3], device, sizeof(device));
    SqlText(v[4], live, sizeof(live));
    SqlText(v[10], backup, sizeof(backup));
    if (file[0] == '\0' || strlen(u.contentId) != 40)
        return true;

    const char *mount = MountOf(*c, device);
    if (mount != NULL)
    {
        char folder[300];
        Join(folder, sizeof(folder), mount, live);
        _snprintf(u.livePath, sizeof(u.livePath), "%s\\%s", folder, file);
        u.livePath[sizeof(u.livePath) - 1] = '\0';
    }
    // "Game:" is Aurora's own folder.
    if (_strnicmp(backup, "Game:", 5) == 0)
        _snprintf(u.backupPath, sizeof(u.backupPath), "%s%s", d->root, backup + 5);
    else
        _snprintf(u.backupPath, sizeof(u.backupPath), "%s", backup);
    u.backupPath[sizeof(u.backupPath) - 1] = '\0';
    d->updateCount++;
    return true;
}

bool ReadAurora(const char *root, AuroraData *out)
{
    memset(out, 0, sizeof(*out));
    _snprintf(out->root, sizeof(out->root), "%s", root);
    out->root[sizeof(out->root) - 1] = '\0';
    out->games = (AuroraGame *)malloc(sizeof(AuroraGame) * AURORA_MAX_GAMES);
    out->updates = (AuroraTitleUpdate *)malloc(sizeof(AuroraTitleUpdate) * AURORA_MAX_UPDATES);
    if (out->games == NULL || out->updates == NULL)
    {
        FreeAurora(out);
        return false;
    }

    static ReadCtx c;
    memset(&c, 0, sizeof(c));
    c.data = out;
    char path[300];
    SqlDb content, settings;
    _snprintf(path, sizeof(path), "%s\\Data\\Databases\\content.db", root);
    path[sizeof(path) - 1] = '\0';
    if (!SqlOpen(&content, path, AURORA_DB_MAX))
    {
        FreeAurora(out);
        return false;
    }
    _snprintf(path, sizeof(path), "%s\\Data\\Databases\\settings.db", root);
    path[sizeof(path) - 1] = '\0';
    const bool haveSettings = SqlOpen(&settings, path, AURORA_DB_MAX);

    SqlForEachRow(&content, "MountedDevices", DeviceRow, &c);
    if (haveSettings)
        SqlForEachRow(&settings, "ScanPaths", ScanPathRowFn, &c);
    const bool ok = SqlForEachRow(&content, "ContentItems", GameRow, &c);
    if (haveSettings)
    {
        SqlForEachRow(&settings, "UserFavorites", FavouriteRow, &c);
        SqlForEachRow(&settings, "UserRecentGames", RecentRow, &c);
        SqlForEachRow(&settings, "ActiveTitleUpdates", ActiveUpdateRow, &c);
        SqlClose(&settings);
    }
    if (c.activeCount > 0)
        SqlForEachRow(&content, "TitleUpdates", UpdateRow, &c);
    SqlClose(&content);
    if (!ok)
    {
        FreeAurora(out);
        return false;
    }
    return true;
}

void FreeAurora(AuroraData *data)
{
    free(data->games);
    data->games = NULL;
    data->count = 0;
    free(data->updates);
    data->updates = NULL;
    data->updateCount = 0;
}

// kind: "GC" the cover, "BK" the background.
static void AssetPath(const AuroraData &data, const AuroraGame &game, const char *kind, char *path, size_t size)
{
    _snprintf(path, size, "%s\\Data\\GameData\\%08X_%08X\\%s%08X.asset", data.root, game.titleId,
              (unsigned long)game.id, kind, game.titleId);
    path[size - 1] = '\0';
}

static bool HasAsset(const AuroraData &data, const AuroraGame &game, const char *kind, int slot)
{
    char path[400];
    AssetPath(data, game, kind, path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    // Only its header: some have the file but an empty slot.
    static unsigned char header[0x800];
    const DWORD size = GetFileSize(f, NULL);
    DWORD got = 0;
    const bool read = ReadFile(f, header, sizeof(header), &got, NULL) && got == sizeof(header);
    CloseHandle(f);
    return read && AuroraAssetHasSlot(header, got, size, slot);
}

static unsigned long *ReadAsset(const AuroraData &data, const AuroraGame &game, const char *kind, int slot, int *w,
                                int *h)
{
    *w = *h = 0;
    char path[400];
    AssetPath(data, game, kind, path, sizeof(path));
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE)
        return NULL;
    const DWORD size = GetFileSize(f, NULL);
    unsigned char *buf = size > 0 && size <= AURORA_ASSET_MAX ? (unsigned char *)malloc(size) : NULL;
    DWORD got = 0;
    const bool read = buf != NULL && ReadFile(f, buf, size, &got, NULL) && got == size;
    CloseHandle(f);
    unsigned long *px = read ? DecodeAuroraAsset(buf, size, slot, w, h) : NULL;
    free(buf);
    return px;
}

bool AuroraHasCover(const AuroraData &data, const AuroraGame &game)
{
    return HasAsset(data, game, "GC", AURORA_SLOT_COVER);
}

unsigned long *ReadAuroraCover(const AuroraData &data, const AuroraGame &game, int *w, int *h)
{
    return ReadAsset(data, game, "GC", AURORA_SLOT_COVER, w, h);
}

bool AuroraHasBackground(const AuroraData &data, const AuroraGame &game)
{
    return HasAsset(data, game, "BK", AURORA_SLOT_BACKGROUND);
}

unsigned long *ReadAuroraBackground(const AuroraData &data, const AuroraGame &game, int *w, int *h)
{
    return ReadAsset(data, game, "BK", AURORA_SLOT_BACKGROUND, w, h);
}
