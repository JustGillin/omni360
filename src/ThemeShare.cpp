#include "ThemeShare.h"
#include "Strings.h"
#include "OutputConsole.h"
#include "zlib/zlib.h" // crc32, for each file in the zip

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#define XBOX_SO_BYPASS_SECURITY 0x5801
#define THEMES_DIR "game:\\Themes"
#define SUBMIT_URL "https://github.com/JustGillin/omni360-themes/issues/new?template=submit-theme.yml"
#define ZIP_FILES_MAX 512
#define ZIP_DEPTH_MAX 4

// ---------------------------------------------------------------------------
// The zip
// ---------------------------------------------------------------------------

struct ZipMember
{
    std::string name; // inside the zip, with "/"
    unsigned long crc, size, offset;
};

static void Put16(std::string &out, unsigned v)
{
    out += (char)(v & 0xFF);
    out += (char)((v >> 8) & 0xFF);
}

static void Put32(std::string &out, unsigned long v)
{
    Put16(out, (unsigned)(v & 0xFFFF));
    Put16(out, (unsigned)((v >> 16) & 0xFFFF));
}

// A file's bytes - theme.txt's without the store's own lines.
static bool ReadMember(const char *path, bool themeTxt, std::string &out)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return false;
    out.clear();
    char chunk[16384];
    size_t got;
    while ((got = fread(chunk, 1, sizeof(chunk), f)) > 0)
    {
        out.append(chunk, got);
        if (out.size() > THEME_SHARE_MAX)
            break;
    }
    fclose(f);
    if (themeTxt)
    {
        std::string kept;
        size_t at = 0;
        while (at < out.size())
        {
            size_t end = out.find('\n', at);
            end = end == std::string::npos ? out.size() : end + 1;
            const std::string line = out.substr(at, end - at);
            if (line.compare(0, 9, "store-id:") != 0 && line.compare(0, 14, "store-version:") != 0)
                kept += line;
            at = end;
        }
        out = kept;
    }
    return true;
}

// Every file under dir (the zip's names relative to it, prefix first) -
// passing over dot names, as the Themes folder's own are.
static void ListMembers(const std::string &dir, const std::string &prefix, int depth,
                        std::vector<std::string> &paths, std::vector<std::string> &names)
{
    if (depth > ZIP_DEPTH_MAX)
        return;
    WIN32_FIND_DATAA found;
    HANDLE find = FindFirstFileA((dir + "\\*").c_str(), &found);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (found.cFileName[0] == '.' || paths.size() >= ZIP_FILES_MAX)
            continue;
        const std::string path = dir + "\\" + found.cFileName;
        const std::string name = prefix + found.cFileName;
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            ListMembers(path, name + "/", depth + 1, paths, names);
        else
        {
            paths.push_back(path);
            names.push_back(name);
        }
    } while (FindNextFileA(find, &found));
    FindClose(find);
}

ThemeZipResult ZipThemeFolder(const char *folderName, const char *zipPath)
{
    const std::string dir = std::string(THEMES_DIR "\\") + folderName;
    std::vector<std::string> paths, names;
    ListMembers(dir, std::string(folderName) + "/", 0, paths, names);
    if (paths.empty())
        return THEME_ZIP_FAILED;

    FILE *out = fopen(zipPath, "wb");
    if (out == NULL)
        return THEME_ZIP_FAILED;
    std::vector<ZipMember> members;
    unsigned long written = 0;
    bool ok = true, tooBig = false;
    std::string bytes, head;
    for (size_t i = 0; i < paths.size() && ok; ++i)
    {
        const bool themeTxt = _stricmp(names[i].c_str(), (std::string(folderName) + "/theme.txt").c_str()) == 0;
        if (!ReadMember(paths[i].c_str(), themeTxt, bytes))
        {
            ok = false;
            break;
        }
        if (written + bytes.size() + names[i].size() + 30 > THEME_SHARE_MAX)
        {
            tooBig = true;
            ok = false;
            break;
        }
        ZipMember m;
        m.name = names[i];
        m.size = (unsigned long)bytes.size();
        m.crc = crc32(0L, (const Bytef *)bytes.data(), (uInt)bytes.size());
        m.offset = written;
        head.clear();
        Put32(head, 0x04034B50); // a local file header
        Put16(head, 20);         // version needed
        Put16(head, 0x0800);     // names in UTF-8
        Put16(head, 0);          // stored
        Put16(head, 0);          // time
        Put16(head, (unsigned)((2026 - 1980) << 9 | 1 << 5 | 1)); // a date: 2026-01-01
        Put32(head, m.crc);
        Put32(head, m.size);
        Put32(head, m.size);
        Put16(head, (unsigned)m.name.size());
        Put16(head, 0);
        head += m.name;
        ok = fwrite(head.data(), 1, head.size(), out) == head.size() &&
             (bytes.empty() || fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size());
        written += (unsigned long)(head.size() + bytes.size());
        members.push_back(m);
    }
    if (ok)
    {
        // The central directory, then its end.
        std::string dirBytes;
        for (size_t i = 0; i < members.size(); ++i)
        {
            const ZipMember &m = members[i];
            Put32(dirBytes, 0x02014B50);
            Put16(dirBytes, 20);
            Put16(dirBytes, 20);
            Put16(dirBytes, 0x0800);
            Put16(dirBytes, 0);
            Put16(dirBytes, 0);
            Put16(dirBytes, (unsigned)((2026 - 1980) << 9 | 1 << 5 | 1));
            Put32(dirBytes, m.crc);
            Put32(dirBytes, m.size);
            Put32(dirBytes, m.size);
            Put16(dirBytes, (unsigned)m.name.size());
            Put16(dirBytes, 0); // extra
            Put16(dirBytes, 0); // comment
            Put16(dirBytes, 0); // disk
            Put16(dirBytes, 0); // internal attributes
            Put32(dirBytes, 0); // external attributes
            Put32(dirBytes, m.offset);
            dirBytes += m.name;
        }
        Put32(dirBytes, 0x06054B50);
        Put16(dirBytes, 0);
        Put16(dirBytes, 0);
        Put16(dirBytes, (unsigned)members.size());
        Put16(dirBytes, (unsigned)members.size());
        Put32(dirBytes, 0); // the directory's size: filled below
        Put32(dirBytes, written);
        Put16(dirBytes, 0);
        // The directory's own size: all of it but the end record's 22 bytes.
        const unsigned long dirSize = (unsigned long)dirBytes.size() - 22;
        std::string size;
        Put32(size, dirSize);
        dirBytes.replace(dirBytes.size() - 22 + 12, 4, size);
        ok = fwrite(dirBytes.data(), 1, dirBytes.size(), out) == dirBytes.size();
    }
    ok = (fclose(out) == 0) && ok;
    if (!ok)
    {
        DeleteFileA(zipPath);
        dprintf("[share] couldn't pack %s%s\n", folderName, tooBig ? ": over 20 MB" : "");
        return tooBig ? THEME_ZIP_TOO_BIG : THEME_ZIP_FAILED;
    }
    dprintf("[share] packed %s: %u files, %lu bytes\n", folderName, (unsigned)members.size(), written);
    return THEME_ZIP_OK;
}

// ---------------------------------------------------------------------------
// The page
// ---------------------------------------------------------------------------

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static SOCKET g_listen = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_stop = 0;
static volatile LONG g_downloads = 0;
static char g_code[16];
static char g_zipPath[260];
static char g_fileName[96];
static char g_themeName[96];

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

static void AppendEscaped(std::string &out, const char *text)
{
    for (const char *p = text; p != NULL && *p != '\0'; ++p)
    {
        switch (*p)
        {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        default: out += *p; break;
        }
    }
}

// A path segment percent-encoded, for the zip's link.
static void AppendUrlEncoded(std::string &out, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p)
    {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("-_.~", *p))
            out += (char)*p;
        else
        {
            out += '%';
            out += hex[*p >> 4];
            out += hex[*p & 15];
        }
    }
}

static void Page(std::string &page, bool open)
{
    page = "<!doctype html><html><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>";
    AppendEscaped(page, g_themeName);
    page += "</title><style>"
            "body{margin:0;background:#111;color:#eee;font:17px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif}"
            "main{max-width:440px;margin:0 auto;padding:28px 22px 40px}"
            ".brand{font-weight:700;letter-spacing:.02em;color:#9bd88f;margin-bottom:18px}"
            "h1{font-size:24px;margin:0 0 8px}p{color:#bbb;margin:0 0 18px}"
            "a.button{display:block;text-align:center;padding:13px;border-radius:24px;background:#107c10;color:#fff;"
            "font-size:17px;font-weight:600;text-decoration:none;margin:0 0 22px}"
            "a.button.second{background:#2b2b2b;border:1px solid #444}"
            "</style></head><body><main><div class=\"brand\">Omni360</div><h1>";
    AppendEscaped(page, g_themeName);
    page += "</h1>";
    if (!open)
    {
        page += "<p>";
        AppendEscaped(page, Tr(STR_THEME_SHARE_PAGE_CLOSED));
        page += "</p></main></body></html>";
        return;
    }
    page += "<p>";
    AppendEscaped(page, Tr(STR_THEME_SHARE_PAGE_INTRO));
    page += "</p><a class=\"button\" download href=\"/";
    page += g_code;
    page += "/";
    AppendUrlEncoded(page, g_fileName);
    page += "\">";
    char label[160];
    TrFormat(label, sizeof(label), STR_THEME_SHARE_DOWNLOAD, g_fileName);
    AppendEscaped(page, label);
    page += "</a><p>";
    AppendEscaped(page, Tr(STR_THEME_SHARE_STEPS));
    page += "</p><a class=\"button second\" href=\"" SUBMIT_URL "\">";
    AppendEscaped(page, Tr(STR_THEME_SHARE_SUBMIT));
    page += "</a></main></body></html>";
}

static void SendAll(SOCKET s, const char *data, int len)
{
    while (len > 0)
    {
        const int sent = send(s, data, len, 0);
        if (sent <= 0)
            return;
        data += sent;
        len -= sent;
    }
}

static void ReplyPage(SOCKET s, const char *status, const std::string &page)
{
    char head[256];
    _snprintf(head, sizeof(head),
              "HTTP/1.1 %s\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %u\r\n"
              "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",
              status, (unsigned)page.size());
    head[sizeof(head) - 1] = '\0';
    SendAll(s, head, (int)strlen(head));
    SendAll(s, page.data(), (int)page.size());
}

// The zip, from the drive a piece at a time.
static void ReplyZip(SOCKET s)
{
    FILE *f = fopen(g_zipPath, "rb");
    if (f == NULL)
    {
        std::string page;
        Page(page, false);
        ReplyPage(s, "404 Not Found", page);
        return;
    }
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    // The file's name as an ASCII fallback and as UTF-8.
    char ascii[96];
    size_t n = 0;
    for (const char *p = g_fileName; *p != '\0' && n + 1 < sizeof(ascii); ++p)
        ascii[n++] = ((unsigned char)*p < 128 && *p != '"' && *p != '\\') ? *p : '_';
    ascii[n] = '\0';
    std::string head = "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: ";
    char number[24];
    _snprintf(number, sizeof(number), "%ld", size);
    number[sizeof(number) - 1] = '\0';
    head += number;
    head += "\r\nContent-Disposition: attachment; filename=\"";
    head += ascii;
    head += "\"; filename*=UTF-8''";
    AppendUrlEncoded(head, g_fileName);
    head += "\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n";
    SendAll(s, head.data(), (int)head.size());
    static char chunk[32768];
    size_t got;
    long sent = 0;
    while ((got = fread(chunk, 1, sizeof(chunk), f)) > 0 && InterlockedCompareExchange(&g_stop, 0, 0) == 0)
    {
        SendAll(s, chunk, (int)got);
        sent += (long)got;
    }
    fclose(f);
    if (sent == size)
        InterlockedIncrement(&g_downloads);
}

static void Serve(SOCKET client)
{
    DWORD timeout = 5000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    char request[4096];
    int have = 0;
    for (;;)
    {
        const int got = recv(client, request + have, (int)sizeof(request) - 1 - have, 0);
        if (got <= 0)
            break;
        have += got;
        request[have] = '\0';
        if (strstr(request, "\r\n\r\n") != NULL || have >= (int)sizeof(request) - 1)
            break;
    }
    request[have] = '\0';

    // "GET /code" for the page, "GET /code/<file>.zip" for the zip.
    char method[8] = "", path[256] = "";
    sscanf(request, "%7s %255s", method, path);
    const size_t codeLen = strlen(g_code);
    const bool ours = path[0] == '/' && strncmp(path + 1, g_code, codeLen) == 0 &&
                      (path[1 + codeLen] == '\0' || path[1 + codeLen] == '/');
    std::string page;
    if (!ours || strcmp(method, "GET") != 0)
    {
        Page(page, false);
        ReplyPage(client, "404 Not Found", page);
    }
    else if (path[1 + codeLen] == '/' && path[2 + codeLen] != '\0')
        ReplyZip(client);
    else
    {
        Page(page, true);
        ReplyPage(client, "200 OK", page);
    }
}

static DWORD WINAPI ListenThread(LPVOID)
{
    while (InterlockedCompareExchange(&g_stop, 0, 0) == 0)
    {
        EnterCriticalSection(&g_lock);
        const SOCKET listening = g_listen;
        LeaveCriticalSection(&g_lock);
        if (listening == INVALID_SOCKET)
            break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(listening, &readable);
        timeval wait = { 1, 0 };
        if (select(0, &readable, NULL, NULL, &wait) <= 0)
            continue;
        SOCKET client = accept(listening, NULL, NULL);
        if (client == INVALID_SOCKET)
            continue;
        BOOL yes = TRUE;
        setsockopt(client, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
        Serve(client);
        shutdown(client, SD_SEND);
        closesocket(client);
    }
    return 0;
}

bool StartThemeShare(const char *zipPath, const char *fileName, const char *themeName, char *url,
                     unsigned int urlSize)
{
    EnsureLock();
    StopThemeShare();

    XNADDR xna;
    memset(&xna, 0, sizeof(xna));
    const DWORD flags = XNetGetTitleXnAddr(&xna);
    if (flags == XNET_GET_XNADDR_PENDING || (flags & XNET_GET_XNADDR_NONE) || xna.ina.s_addr == 0)
        return false;

    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    BYTE random[8];
    XNetRandom(random, sizeof(random));
    for (int i = 0; i < 8; ++i)
        g_code[i] = alphabet[random[i] % (sizeof(alphabet) - 1)];
    g_code[8] = '\0';
    _snprintf(g_zipPath, sizeof(g_zipPath), "%s", zipPath);
    g_zipPath[sizeof(g_zipPath) - 1] = '\0';
    _snprintf(g_fileName, sizeof(g_fileName), "%s", fileName);
    g_fileName[sizeof(g_fileName) - 1] = '\0';
    _snprintf(g_themeName, sizeof(g_themeName), "%s", themeName);
    g_themeName[sizeof(g_themeName) - 1] = '\0';

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (PCSTR)&yes, sizeof(yes));
    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(THEME_SHARE_PORT);
    sa.sin_addr.s_addr = INADDR_ANY;
    if (bind(s, (sockaddr *)&sa, sizeof(sa)) != 0 || listen(s, 4) != 0)
    {
        dprintf("[share] couldn't listen on port %d: WSA error %d\n", THEME_SHARE_PORT, WSAGetLastError());
        closesocket(s);
        return false;
    }

    EnterCriticalSection(&g_lock);
    g_listen = s;
    LeaveCriticalSection(&g_lock);
    InterlockedExchange(&g_stop, 0);
    InterlockedExchange(&g_downloads, 0);
    g_thread = CreateThread(NULL, 64 * 1024, ListenThread, NULL, 0, NULL);
    if (g_thread != NULL)
        XSetThreadProcessor(g_thread, 5); // the housekeeping core, clear of the UI's
    if (g_thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        LeaveCriticalSection(&g_lock);
        return false;
    }

    const unsigned char *ip = (const unsigned char *)&xna.ina.s_addr;
    _snprintf(url, urlSize, "http://%u.%u.%u.%u:%d/%s", ip[0], ip[1], ip[2], ip[3], THEME_SHARE_PORT, g_code);
    url[urlSize - 1] = '\0';
    dprintf("[share] page up on port %d for %s\n", THEME_SHARE_PORT, g_themeName);
    return true;
}

int ThemeShareDownloads()
{
    return (int)InterlockedCompareExchange(&g_downloads, 0, 0);
}

void StopThemeShare()
{
    EnsureLock();
    if (g_thread == NULL)
        return;
    InterlockedExchange(&g_stop, 1);
    EnterCriticalSection(&g_lock);
    if (g_listen != INVALID_SOCKET)
    {
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
    }
    LeaveCriticalSection(&g_lock);
    WaitForSingleObject(g_thread, 8000);
    CloseHandle(g_thread);
    g_thread = NULL;
    memset(g_code, 0, sizeof(g_code));
    dprintf("[share] page closed\n");
}
