/*
FILE : ThemeStore.cpp
PROJECT : Omni360
DESCRIPTION : The Theme Store's list, previews and downloads, from the
              omni360-themes repository on GitHub. See ThemeStore.h.
*/

#include "ThemeStore.h"
#include "ZipExtract.h"
#include "OutputConsole.h"
#include "cJSON.h"
#include "inc\bearssl.h" // SHA-256, to check a download against the list

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <string>

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1) // the XDK's headers don't have it
#endif

#define THEMES_RAW      "https://raw.githubusercontent.com/JustGillin/omni360-themes/main/"
#define THEMES_INDEX    THEMES_RAW "themes.json"
#define STORE_DIR       "game:\\Store"
#define INDEX_CACHE     STORE_DIR "\\themes.json"
#define INDEX_TEST      STORE_DIR "\\themes-test.json" // read in place of GitHub's, to try a change first
#define PREVIEW_DIR     STORE_DIR "\\ThemePreviews"
#define DOWNLOAD_TEMP   STORE_DIR "\\theme-download.zip"
#define INDEX_MAX       (1024 * 1024)
#define PREVIEW_MAX     (2 * 1024 * 1024)
#define THEME_ZIP_MAX   (24 * 1024 * 1024) // the store's cap is 20 MB

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static StoreTheme g_list[THEME_STORE_MAX];
static int g_count = 0;
static ThemeStoreState g_state = THEME_STORE_LOADING;
static unsigned long g_changes = 0;
static ThemeCategory g_categories[THEME_CATEGORY_MAX];
static int g_categoryCount = 0;
static bool g_fetching = false, g_fetched = false;

static void QuietPrint(const char *format, ...)
{
    char line[512];
    va_list args;
    va_start(args, format);
    _vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    line[sizeof(line) - 1] = '\0';
    if (strstr(line, "ERROR") != NULL || strstr(line, "failed") != NULL)
        dprintf("%s", line);
}

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

// ---------------------------------------------------------------------------
// The list
// ---------------------------------------------------------------------------

static void CopyField(char *out, size_t size, const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    _snprintf(out, size, "%s", cJSON_IsString(v) && v->valuestring != NULL ? v->valuestring : "");
    out[size - 1] = '\0';
}

// themes.json into list; false unless it's the store's list, in a format this
// app can read.
static bool ParseIndex(const char *text, StoreTheme *list, int *count)
{
    *count = 0;
    cJSON *root = cJSON_Parse(text);
    if (root == NULL)
        return false;
    const cJSON *format = cJSON_GetObjectItemCaseSensitive(root, "format");
    const cJSON *themes = cJSON_GetObjectItemCaseSensitive(root, "themes");
    if (!cJSON_IsNumber(format) || format->valueint != 1 || !cJSON_IsArray(themes))
    {
        cJSON_Delete(root);
        return false;
    }
    const cJSON *featured = cJSON_GetObjectItemCaseSensitive(root, "featured");

    // The categories: kept apart from the list, under the lock.
    ThemeCategory categories[THEME_CATEGORY_MAX];
    int categoryCount = 0;
    const cJSON *c = NULL;
    cJSON_ArrayForEach(c, cJSON_GetObjectItemCaseSensitive(root, "categories"))
    {
        if (categoryCount >= THEME_CATEGORY_MAX)
            break;
        ThemeCategory &k = categories[categoryCount];
        memset(&k, 0, sizeof(k));
        CopyField(k.id, sizeof(k.id), c, "id");
        CopyField(k.name, sizeof(k.name), c, "name");
        if (k.id[0] != '\0' && k.name[0] != '\0')
            categoryCount++;
    }
    EnsureLock();
    EnterCriticalSection(&g_lock);
    memcpy(g_categories, categories, sizeof(categories[0]) * categoryCount);
    g_categoryCount = categoryCount;
    LeaveCriticalSection(&g_lock);

    const cJSON *t = NULL;
    cJSON_ArrayForEach(t, themes)
    {
        if (*count >= THEME_STORE_MAX)
            break;
        StoreTheme &s = list[*count];
        memset(&s, 0, sizeof(s));
        CopyField(s.id, sizeof(s.id), t, "id");
        CopyField(s.name, sizeof(s.name), t, "name");
        CopyField(s.author, sizeof(s.author), t, "author");
        CopyField(s.version, sizeof(s.version), t, "version");
        CopyField(s.description, sizeof(s.description), t, "description");
        CopyField(s.minApp, sizeof(s.minApp), t, "minApp");
        CopyField(s.preview, sizeof(s.preview), t, "preview");
        CopyField(s.download, sizeof(s.download), t, "download");
        CopyField(s.sha256, sizeof(s.sha256), t, "sha256");
        CopyField(s.added, sizeof(s.added), t, "added");
        CopyField(s.updated, sizeof(s.updated), t, "updated");
        CopyField(s.category, sizeof(s.category), t, "category");
        static const char *const kParts[THEME_PART_COUNT] = { "sounds", "font", "icons", "buttons", "wallpaper",
                                                              "pictures" };
        const cJSON *part = NULL;
        cJSON_ArrayForEach(part, cJSON_GetObjectItemCaseSensitive(t, "has"))
        {
            for (int p = 0; p < THEME_PART_COUNT; ++p)
                if (cJSON_IsString(part) && part->valuestring != NULL && strcmp(part->valuestring, kParts[p]) == 0)
                    s.has |= 1u << p;
        }
        const cJSON *size = cJSON_GetObjectItemCaseSensitive(t, "size");
        const cJSON *downloads = cJSON_GetObjectItemCaseSensitive(t, "downloads");
        s.size = cJSON_IsNumber(size) && size->valuedouble > 0 ? (unsigned long)size->valuedouble : 0;
        s.downloads = cJSON_IsNumber(downloads) ? (long)downloads->valuedouble : 0;
        const cJSON *tag = NULL;
        cJSON_ArrayForEach(tag, cJSON_GetObjectItemCaseSensitive(t, "tags"))
        {
            if (s.tagCount < THEME_STORE_TAGS && cJSON_IsString(tag) && tag->valuestring != NULL)
            {
                _snprintf(s.tags[s.tagCount], sizeof(s.tags[0]), "%s", tag->valuestring);
                s.tags[s.tagCount][sizeof(s.tags[0]) - 1] = '\0';
                s.tagCount++;
            }
        }
        const cJSON *f = NULL;
        int rank = 0;
        s.featuredRank = -1;
        cJSON_ArrayForEach(f, featured)
        {
            if (cJSON_IsString(f) && f->valuestring != NULL && strcmp(f->valuestring, s.id) == 0)
            {
                s.featured = true;
                s.featuredRank = rank;
            }
            rank++;
        }
        // Only what can be downloaded and checked, from GitHub, over HTTPS.
        if (s.id[0] == '\0' || s.name[0] == '\0' || strlen(s.sha256) != 64 || s.size == 0 ||
            strncmp(s.download, "https://github.com/", 19) != 0)
            continue;
        (*count)++;
    }
    cJSON_Delete(root);
    return true;
}

static void Publish(const StoreTheme *list, int count, ThemeStoreState state)
{
    EnterCriticalSection(&g_lock);
    if (list != NULL)
    {
        memcpy(g_list, list, sizeof(StoreTheme) * count);
        g_count = count;
    }
    g_state = state;
    g_changes++;
    LeaveCriticalSection(&g_lock);
}

static DWORD WINAPI FetchEntry(LPVOID)
{
    char *reply = (char *)malloc(INDEX_MAX + 1);
    static StoreTheme fresh[THEME_STORE_MAX];
    int count = 0;
    bool ok = false;
    // A test copy on the drive, when there is one: read as it is, and not kept.
    FILE *test = reply != NULL ? fopen(INDEX_TEST, "rb") : NULL;
    if (test != NULL)
    {
        const size_t len = fread(reply, 1, INDEX_MAX, test);
        fclose(test);
        reply[len] = '\0';
        ok = len > 0 && ParseIndex(reply, fresh, &count);
        dprintf("[theme store] %s: %d theme(s)%s\n", INDEX_TEST, count, ok ? "" : " - not read");
        free(reply);
        reply = NULL;
    }
    HttpsSession *session = reply != NULL ? HttpsSessionOpen(QuietPrint) : NULL;
    if (session != NULL)
    {
        unsigned long long len = INDEX_MAX;
        const int status = HttpsSessionGet(session, THEMES_INDEX, "", reply, &len);
        HttpsSessionClose(session);
        if (status == 200 && len <= INDEX_MAX)
        {
            reply[len] = '\0';
            ok = ParseIndex(reply, fresh, &count);
            if (ok)
            {
                CreateDirectoryA(STORE_DIR, NULL);
                FILE *out = fopen(INDEX_CACHE, "wb");
                if (out != NULL)
                {
                    fwrite(reply, 1, (size_t)len, out);
                    fclose(out);
                }
            }
        }
        dprintf("[theme store] themes.json: HTTP %d, %d theme(s)%s\n", status, count, ok ? "" : " - not read");
    }
    free(reply);

    EnterCriticalSection(&g_lock);
    const bool haveList = g_state == THEME_STORE_READY;
    g_fetching = false;
    g_fetched = ok;
    LeaveCriticalSection(&g_lock);
    if (ok)
        Publish(fresh, count, THEME_STORE_READY);
    else if (!haveList)
        Publish(NULL, 0, THEME_STORE_FAILED);
    return 0;
}

void StartThemeStore()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const bool start = !g_fetching && !g_fetched;
    const bool first = g_changes == 0;
    if (start)
        g_fetching = true;
    if (start && g_state == THEME_STORE_FAILED)
        g_state = THEME_STORE_LOADING;
    LeaveCriticalSection(&g_lock);
    if (!start)
        return;

    // The kept list first, so the page has something at once.
    if (first)
    {
        FILE *in = fopen(INDEX_CACHE, "rb");
        if (in != NULL)
        {
            char *kept = (char *)malloc(INDEX_MAX + 1);
            static StoreTheme list[THEME_STORE_MAX];
            int count = 0;
            if (kept != NULL)
            {
                const size_t len = fread(kept, 1, INDEX_MAX, in);
                kept[len] = '\0';
                if (len > 0 && ParseIndex(kept, list, &count))
                    Publish(list, count, THEME_STORE_READY);
                free(kept);
            }
            fclose(in);
        }
    }

    HANDLE thread = CreateThread(NULL, 256 * 1024, FetchEntry, NULL, CREATE_SUSPENDED, NULL);
    if (thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        g_fetching = false;
        LeaveCriticalSection(&g_lock);
        return;
    }
#ifdef _XBOX
    XSetThreadProcessor(thread, 5);
#endif
    ResumeThread(thread);
    CloseHandle(thread);
}

int GetThemeCategories(ThemeCategory *out, int max)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const int n = g_categoryCount < max ? g_categoryCount : max;
    if (out != NULL && n > 0)
        memcpy(out, g_categories, sizeof(ThemeCategory) * n);
    LeaveCriticalSection(&g_lock);
    return n;
}

ThemeStoreState GetThemeStore(StoreTheme *out, int max, int *count, unsigned long *changeCount)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const int n = g_count < max ? g_count : max;
    if (out != NULL && n > 0)
        memcpy(out, g_list, sizeof(StoreTheme) * n);
    *count = n;
    if (changeCount != NULL)
        *changeCount = g_changes;
    const ThemeStoreState state = g_state;
    LeaveCriticalSection(&g_lock);
    return state;
}

// ---------------------------------------------------------------------------
// Previews
// ---------------------------------------------------------------------------

// Its file: short enough for FATX (42 characters), and new for each version.
static void PreviewFile(const StoreTheme &t, char *out, size_t size)
{
    unsigned long h = 2166136261UL; // FNV-1a over the id and version
    for (const char *p = t.id; *p; ++p)
        h = (h ^ (unsigned char)*p) * 16777619UL;
    for (const char *p = t.version; *p; ++p)
        h = (h ^ (unsigned char)*p) * 16777619UL;
    char id[29];
    _snprintf(id, sizeof(id), "%s", t.id);
    id[sizeof(id) - 1] = '\0';
    _snprintf(out, size, PREVIEW_DIR "\\%s-%08lx.jpg", id, h);
    out[size - 1] = '\0';
}

static HANDLE g_previewWake = NULL;
static char g_previewUrl[256] = "", g_previewPath[200] = ""; // the newest ask; "" when none waits
static char g_previewFailed[200] = "";                        // the last that couldn't be fetched, not asked again
static char g_previewBusy[200] = "";                          // the one being fetched now

static DWORD WINAPI PreviewEntry(LPVOID)
{
    char *buffer = (char *)malloc(PREVIEW_MAX + 1);
    for (;;)
    {
        WaitForSingleObject(g_previewWake, INFINITE);
        for (;;)
        {
            char url[256], path[200];
            EnterCriticalSection(&g_lock);
            strcpy(url, g_previewUrl);
            strcpy(path, g_previewPath);
            strcpy(g_previewBusy, path);
            g_previewUrl[0] = g_previewPath[0] = '\0';
            LeaveCriticalSection(&g_lock);
            if (url[0] == '\0' || buffer == NULL)
                break;
            unsigned long long len = PREVIEW_MAX;
            const int status = httpRequestHTTPS(url, HTTP_GET, NULL, "", "", buffer, &len, false, NULL, 0, QuietPrint);
            bool saved = false;
            if (status == 200 && len > 0 && len <= PREVIEW_MAX)
            {
                CreateDirectoryA(STORE_DIR, NULL);
                CreateDirectoryA(PREVIEW_DIR, NULL);
                char temp[210];
                _snprintf(temp, sizeof(temp), "%s.part", path);
                temp[sizeof(temp) - 1] = '\0';
                FILE *out = fopen(temp, "wb");
                if (out != NULL)
                {
                    saved = fwrite(buffer, 1, (size_t)len, out) == (size_t)len;
                    saved = (fclose(out) == 0) && saved;
                    saved = saved && MoveFileA(temp, path) != FALSE;
                    if (!saved)
                        DeleteFileA(temp);
                }
            }
            if (!saved)
                dprintf("[theme store] preview %s: HTTP %d\n", url, status);
            EnterCriticalSection(&g_lock);
            if (!saved)
                strcpy(g_previewFailed, path);
            g_previewBusy[0] = '\0';
            LeaveCriticalSection(&g_lock);
        }
    }
}

bool ThemeStorePreview(const StoreTheme &theme, char *out, size_t outSize)
{
    EnsureLock();
    PreviewFile(theme, out, outSize);
    if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES)
        return true;
    if (theme.preview[0] == '\0' || strstr(theme.preview, "..") != NULL)
        return false;

    EnterCriticalSection(&g_lock);
    const bool failed = strcmp(g_previewFailed, out) == 0;
    const bool asked = strcmp(g_previewPath, out) == 0 || strcmp(g_previewBusy, out) == 0;
    if (!failed && !asked)
    {
        _snprintf(g_previewUrl, sizeof(g_previewUrl), THEMES_RAW "%s", theme.preview);
        g_previewUrl[sizeof(g_previewUrl) - 1] = '\0';
        _snprintf(g_previewPath, sizeof(g_previewPath), "%s", out);
        g_previewPath[sizeof(g_previewPath) - 1] = '\0';
    }
    LeaveCriticalSection(&g_lock);
    if (failed || asked)
        return false;

    if (g_previewWake == NULL)
    {
        g_previewWake = CreateEvent(NULL, FALSE, FALSE, NULL);
        HANDLE thread = CreateThread(NULL, 128 * 1024, PreviewEntry, NULL, CREATE_SUSPENDED, NULL);
        if (thread != NULL)
        {
#ifdef _XBOX
            XSetThreadProcessor(thread, 5);
#endif
            ResumeThread(thread);
            CloseHandle(thread);
        }
    }
    SetEvent(g_previewWake);
    return false;
}

// ---------------------------------------------------------------------------
// Downloading a theme
// ---------------------------------------------------------------------------

static bool Sha256Matches(const char *data, unsigned long long len, const char *expectHex)
{
    br_sha256_context sha;
    br_sha256_init(&sha);
    br_sha256_update(&sha, data, (size_t)len);
    unsigned char hash[32];
    br_sha256_out(&sha, hash);
    char hex[65];
    for (int i = 0; i < 32; ++i)
        _snprintf(hex + i * 2, 3, "%02x", hash[i]);
    hex[64] = '\0';
    return _stricmp(hex, expectHex) == 0;
}

ThemeInstallResult DownloadStoreTheme(const StoreTheme &theme, const char *destDir, DownloadProgressFn progress)
{
    if (theme.size == 0 || theme.size > THEME_ZIP_MAX)
        return THEME_INSTALL_BAD_FILE;
    const unsigned long long capacity = (unsigned long long)theme.size + 64 * 1024;
    char *buffer = (char *)malloc((size_t)capacity + 1);
    if (buffer == NULL)
        return THEME_INSTALL_DOWNLOAD_FAILED;

    // GitHub sends a Release's file on from github.com to its file host.
    std::string at = theme.download;
    int status = -1;
    unsigned long long len = 0;
    for (int hop = 0; hop < 5; ++hop)
    {
        len = capacity;
        status = httpRequestHTTPS(at, HTTP_GET, NULL, "", "", buffer, &len, false, NULL, 0, QuietPrint,
                                  theme.size, progress);
        if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308)
        {
            static char next[4096];
            strncpy(next, buffer, sizeof(next) - 1);
            next[sizeof(next) - 1] = '\0';
            if (strncmp(next, "https://", 8) != 0)
                break;
            at = next;
            continue;
        }
        break;
    }
    if (status == HTTP_STATUS_CANCELLED)
    {
        free(buffer);
        return THEME_INSTALL_CANCELLED;
    }
    if (status != 200)
    {
        dprintf("[theme store] %s: HTTP %d\n", theme.id, status);
        free(buffer);
        return THEME_INSTALL_DOWNLOAD_FAILED;
    }
    if (len != theme.size || !Sha256Matches(buffer, len, theme.sha256))
    {
        dprintf("[theme store] %s: %llu bytes, not what the list says (%lu) - or its SHA-256 differs\n", theme.id,
                len, theme.size);
        free(buffer);
        return THEME_INSTALL_BAD_FILE;
    }

    CreateDirectoryA(STORE_DIR, NULL);
    FILE *out = fopen(DOWNLOAD_TEMP, "wb");
    bool written = false;
    if (out != NULL)
    {
        written = fwrite(buffer, 1, (size_t)len, out) == (size_t)len;
        written = (fclose(out) == 0) && written;
    }
    free(buffer);
    if (!written)
    {
        dprintf("[theme store] %s: couldn't save the zip to " DOWNLOAD_TEMP " (error %lu)\n", theme.id,
                GetLastError());
        DeleteFileA(DOWNLOAD_TEMP);
        return THEME_INSTALL_UNPACK_FAILED;
    }
    int skipped = 0;
    const ZipResult unzipped = ExtractZip(DOWNLOAD_TEMP, destDir, NULL, NULL, &skipped);
    DeleteFileA(DOWNLOAD_TEMP);
    char check[300];
    _snprintf(check, sizeof(check), "%s\\theme.txt", destDir);
    check[sizeof(check) - 1] = '\0';
    if (unzipped != ZIP_OK || GetFileAttributesA(check) == INVALID_FILE_ATTRIBUTES)
    {
        dprintf("[theme store] %s: unpacking: %s\n", theme.id, ZipResultText(unzipped));
        return THEME_INSTALL_UNPACK_FAILED;
    }
    if (skipped > 0)
        dprintf("[theme store] %s: %d file(s) with names too long for the drive left out\n", theme.id, skipped);
    return THEME_INSTALL_OK;
}
