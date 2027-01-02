#include "PhoneSignIn.h"
#include "ArchiveOrgSignIn.h"
#include "ArchiveOrgDLC.h" // BuildIas3AuthHeader, CheckArchiveOrgKeys
#include "StoreArt.h"     // SteamGridCheckKey
#include "DownloadQueue.h" // PHONE_FILE_PREFIX, PhoneFilePath
#include "Strings.h"
#include "OutputConsole.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define XBOX_SO_BYPASS_SECURITY 0x5801
#define REQUEST_MAX (16 * 1024) // a browser's headers and a small form
#define KEYS_URL "archive.org/account/s3.php"
#define SETTINGS_URL "archive.org/account/settings" // where an account made with Google can add a password (#63)
#define STEAMGRID_KEY_URL "www.steamgriddb.com/profile/preferences/api"

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static SOCKET g_listen = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_stop = 0;
static char g_code[16];
static PhoneForm g_form = PHONE_FORM_ARCHIVE_ORG;
static std::string g_copyName, g_copyBy, g_copyPost; // PHONE_FORM_COPY's - see SetPhoneCopy
static std::string g_copyKindFolder, g_copyFolder;
static volatile LONG g_copyPercent = -1;

// What the phone signed in with, until the question takes it.
static bool g_done = false;
static std::string g_access, g_secret, g_screenName;

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
}

static void Wipe(std::string &s)
{
    if (!s.empty())
        SecureZeroMemory(&s[0], s.size());
    s.clear();
}

// ---------------------------------------------------------------------------
// The page
// ---------------------------------------------------------------------------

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

static void PageStart(std::string &page, const char *title)
{
    page = "<!doctype html><html><head><meta charset=\"utf-8\">"
           "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>";
    AppendEscaped(page, title);
    page += "</title><style>"
            "body{margin:0;background:#111;color:#eee;font:17px/1.45 system-ui,-apple-system,'Segoe UI',sans-serif}"
            "main{max-width:420px;margin:0 auto;padding:28px 22px 40px}"
            ".brand{font-weight:700;letter-spacing:.02em;color:#9bd88f;margin-bottom:18px}"
            "h1{font-size:24px;margin:0 0 8px}p{color:#bbb;margin:0 0 18px}"
            "label{display:block;margin:0 0 14px;font-size:15px;color:#ccc}"
            "input{display:block;box-sizing:border-box;width:100%;margin-top:6px;padding:12px;border-radius:8px;"
            "border:1px solid #444;background:#1d1d1d;color:#fff;font-size:17px}"
            "button{width:100%;padding:13px;border:0;border-radius:24px;background:#107c10;color:#fff;"
            "font-size:17px;font-weight:600;margin-top:4px}button:disabled{opacity:.6}"
            ".error{background:#3a2412;border-left:4px solid #e8a33d;padding:10px 12px;border-radius:6px;color:#f3d6ad}"
            "details{margin-top:26px}summary{color:#9bd88f;cursor:pointer;margin-bottom:12px}"
            ".bar{height:8px;border-radius:4px;background:#333;overflow:hidden;margin:0 0 10px}"
            ".bar i{display:block;height:100%;width:0;background:#107c10}"
            "a{color:#9bd88f}.small{font-size:14px;color:#888;margin-top:26px}"
            "a.go{display:block;text-align:center;padding:13px;border-radius:24px;border:1px solid #9bd88f;"
            "text-decoration:none;font-weight:600}"
            "</style></head><body><main><div class=\"brand\">Omni360</div><h1>";
    AppendEscaped(page, title);
    page += "</h1>";
}

static void PageEnd(std::string &page)
{
    page += "</main><script>for(const f of document.forms)f.onsubmit=()=>{const b=f.querySelector('button');"
            "b.disabled=true;b.textContent=";
    // The button's words while it waits, as a JS string: quotes and
    // backslashes escaped, and no "<" that could end the script.
    page += "\"";
    for (const char *p = Tr(g_form == PHONE_FORM_STEAMGRID ? STR_STEAMGRIDDB_CHECKING : STR_PHONE_SIGNING_IN);
         *p != '\0'; ++p)
    {
        if (*p == '"' || *p == '\\')
            page += '\\';
        if (*p == '<')
            page += "\\u003c";
        else
            page += *p;
    }
    page += "\"};</script></body></html>";
}

// A Tr() text with its {1} made a link to url.
static void AppendWithLink(std::string &page, StringId id, const char *url)
{
    char text[320];
    TrFormat(text, sizeof(text), id, "\x01"); // the link goes where \x01 is
    text[sizeof(text) - 1] = '\0';
    const char *mark = strchr(text, '\x01');
    if (mark == NULL)
    {
        AppendEscaped(page, text);
        return;
    }
    std::string before(text, mark - text);
    AppendEscaped(page, before.c_str());
    page += "<a href=\"https://";
    page += url;
    page += "\">";
    page += url;
    page += "</a>";
    AppendEscaped(page, mark + 1);
}

// The SteamGridDB form: one field, the key.
static void SteamGridFormPage(std::string &page, const char *error)
{
    PageStart(page, Tr(STR_STEAMGRIDDB_KEY_TITLE));
    page += "<p>";
    AppendWithLink(page, STR_PHONE_STEAMGRIDDB_INTRO, STEAMGRID_KEY_URL);
    page += "</p>";
    if (error != NULL && error[0] != '\0')
    {
        page += "<p class=\"error\">";
        AppendEscaped(page, error);
        page += "</p>";
    }
    page += "<form method=\"post\"><input type=\"hidden\" name=\"mode\" value=\"steamgrid\"><label>";
    AppendEscaped(page, Tr(STR_PHONE_API_KEY));
    page += "<input name=\"key\" autocomplete=\"off\" autocapitalize=\"off\" spellcheck=\"false\" required></label><button>";
    AppendEscaped(page, Tr(STR_PHONE_SAVE_KEY));
    page += "</button></form>";
    PageEnd(page);
}

// One of the copy page's words, where its script finds it.
static void AppendData(std::string &page, const char *name, StringId id)
{
    page += std::string(" data-") + name + "=\"";
    AppendEscaped(page, Tr(id));
    page += "\"";
}

// A port copy's page: who built it, a button to their page, and the file
// downloaded there, to send. The script looks at the file's first bytes and
// asks whether there's room before sending any of it: an answer given while
// a browser is still sending never reaches the person.
static void CopyFormPage(std::string &page)
{
    PageStart(page, g_copyName.c_str());
    char text[800];
    TrFormat(text, sizeof(text), STR_PHONE_COPY_INTRO, g_copyBy.c_str());
    text[sizeof(text) - 1] = '\0';
    page += "<div id=\"all\"><p>";
    AppendEscaped(page, text);
    page += "</p><p class=\"error\" id=\"bad\" hidden></p>";
    // Their page, in a tab of its own, so this one stays for the file.
    TrFormat(text, sizeof(text), STR_PHONE_COPY_OPEN, g_copyBy.c_str());
    text[sizeof(text) - 1] = '\0';
    page += "<p><a class=\"go\" target=\"_blank\" rel=\"noopener noreferrer\" href=\"";
    AppendEscaped(page, g_copyPost.c_str());
    page += "\">";
    AppendEscaped(page, text);
    page += "</a></p><p>";
    AppendEscaped(page, Tr(STR_PHONE_COPY_STEPS));
    page += "</p><label>";
    AppendEscaped(page, Tr(STR_PHONE_COPY_CHOOSE));
    page += "<input type=\"file\" id=\"file\"></label><button id=\"send\">";
    AppendEscaped(page, Tr(STR_PHONE_COPY_SEND));
    page += "</button><div id=\"going\" hidden><div class=\"bar\"><i id=\"bar\"></i></div><p>";
    AppendEscaped(page, Tr(STR_PHONE_COPY_SENDING));
    page += " <span id=\"pct\"></span></p></div></div><div id=\"words\" hidden";
    AppendData(page, "not", STR_PHONE_COPY_NOT_ARCHIVE);
    AppendData(page, "rar", STR_PHONE_COPY_IS_RAR);
    AppendData(page, "big", STR_PHONE_COPY_TOO_BIG);
    AppendData(page, "lost", STR_PHONE_COPY_LOST);
    AppendData(page, "title", STR_PHONE_COPY_DONE_TITLE);
    AppendData(page, "done", STR_PHONE_COPY_DONE);
    page += "></div></main><script>(function(){"
            "var $=function(x){return document.getElementById(x)},words=$('words').dataset,"
            "at=location.pathname+'/file';"
            "function show(n){$('bar').style.width=n+'%';$('pct').textContent=n+'%'}"
            "function busy(on){$('send').hidden=on;$('file').disabled=on;$('going').hidden=!on}"
            "function bad(why){busy(false);$('bad').textContent=why;$('bad').hidden=false;"
            "$('bad').scrollIntoView({block:'center'})}"
            "function ask(how,url,body,then){var x=new XMLHttpRequest();x.open(how,url);"
            "x.onerror=function(){bad(words.lost)};"
            "x.onload=function(){if(x.status===200)then();else bad(x.responseText||words.lost)};"
            "if(body)x.upload.onprogress=function(e){if(e.lengthComputable)show(Math.floor(e.loaded*100/e.total))};"
            "x.send(body)}"
            "$('send').onclick=function(){var f=$('file').files[0];if(!f){$('file').click();return}"
            "$('bad').hidden=true;if(f.size>4294967295)return bad(words.big);"
            "var r=new FileReader();r.onerror=function(){bad(words.lost)};"
            "r.onload=function(){var b=new Uint8Array(r.result),starts=function(want){"
            "for(var i=0;i<want.length;i++)if(b[i]!==want[i])return false;return true},"
            "type=starts([80,75,3,4])?'zip':starts([55,122,188,175,39,28])?'7z':'';"
            "if(!type)return bad(starts([82,97,114,33])?words.rar:words.not);"
            "busy(true);show(0);ask('GET',at+'?size='+f.size,null,function(){"
            "ask('POST',at+'?type='+type,f,function(){document.querySelector('h1').textContent=words.title;"
            "var p=document.createElement('p');p.textContent=words.done;"
            "$('all').replaceWith(p)})})};"
            "r.readAsArrayBuffer(f.slice(0,8))}})()</script></body></html>";
}

static void FormPage(std::string &page, const char *error, const char *email)
{
    if (g_form == PHONE_FORM_STEAMGRID)
    {
        SteamGridFormPage(page, error);
        return;
    }
    if (g_form == PHONE_FORM_COPY)
    {
        CopyFormPage(page);
        return;
    }
    PageStart(page, Tr(STR_SIGN_IN_TO_ARCHIVE_ORG));
    page += "<p>";
    AppendEscaped(page, Tr(STR_PHONE_PAGE_INTRO));
    page += "</p>";
    if (error != NULL && error[0] != '\0')
    {
        page += "<p class=\"error\">";
        AppendEscaped(page, error);
        page += "</p>";
    }
    page += "<form method=\"post\"><input type=\"hidden\" name=\"mode\" value=\"password\"><label>";
    AppendEscaped(page, Tr(STR_PHONE_EMAIL));
    page += "<input type=\"email\" name=\"email\" autocomplete=\"username\" autocapitalize=\"off\" required value=\"";
    AppendEscaped(page, email);
    page += "\"></label><label>";
    AppendEscaped(page, Tr(STR_PHONE_PASSWORD));
    page += "<input type=\"password\" name=\"password\" autocomplete=\"current-password\" required></label><button>";
    AppendEscaped(page, Tr(STR_SIGN_IN));
    page += "</button></form><p class=\"small\">";
    // Google's sign-in ends on archive.org's own site, where this page can't
    // see it: such an account signs in with its keys, or adds a password.
    AppendWithLink(page, STR_PHONE_GOOGLE_HELP, SETTINGS_URL);
    page += "</p><details><summary>";
    AppendEscaped(page, Tr(STR_PHONE_USE_KEYS));
    page += "</summary><p>";
    AppendWithLink(page, STR_PHONE_KEYS_HELP, KEYS_URL);
    page += "</p><form method=\"post\"><input type=\"hidden\" name=\"mode\" value=\"keys\"><label>";
    AppendEscaped(page, Tr(STR_PHONE_ACCESS_KEY));
    page += "<input name=\"access\" autocomplete=\"off\" autocapitalize=\"off\" required></label><label>";
    AppendEscaped(page, Tr(STR_PHONE_SECRET_KEY));
    page += "<input name=\"secret\" autocomplete=\"off\" autocapitalize=\"off\" required></label><button>";
    AppendEscaped(page, Tr(STR_PHONE_USE_THESE_KEYS));
    page += "</button></form></details><p class=\"small\">";
    AppendEscaped(page, Tr(STR_SIGN_IN_PRIVACY));
    page += "</p>";
    PageEnd(page);
}

static void MessagePage(std::string &page, const char *title, const char *text)
{
    PageStart(page, title);
    page += "<p>";
    AppendEscaped(page, text);
    page += "</p>";
    PageEnd(page);
}

// ---------------------------------------------------------------------------
// Requests
// ---------------------------------------------------------------------------

static int HexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// One field of an application/x-www-form-urlencoded body, decoded.
static std::string FormField(const char *body, const char *name)
{
    const size_t nameLen = strlen(name);
    for (const char *p = body; p != NULL && *p != '\0';)
    {
        const char *end = strchr(p, '&');
        const size_t len = end != NULL ? (size_t)(end - p) : strlen(p);
        if (len > nameLen && strncmp(p, name, nameLen) == 0 && p[nameLen] == '=')
        {
            std::string value;
            for (size_t i = nameLen + 1; i < len; ++i)
            {
                if (p[i] == '+')
                    value += ' ';
                else if (p[i] == '%' && i + 2 < len && HexValue(p[i + 1]) >= 0 && HexValue(p[i + 2]) >= 0)
                {
                    value += (char)(HexValue(p[i + 1]) * 16 + HexValue(p[i + 2]));
                    i += 2;
                }
                else
                    value += p[i];
            }
            return value;
        }
        p = end != NULL ? end + 1 : NULL;
    }
    return "";
}

static void Trim(std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    s = s.substr(a, b - a);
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

static void Reply(SOCKET s, const char *status, const std::string &page)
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

// The sign-in the phone asked for. True if it worked; error says why not.
static bool SignInFromPhone(const char *body, std::string &error, std::string &email)
{
    std::string access, secret, screenName;
    if (g_form == PHONE_FORM_STEAMGRID)
    {
        // A SteamGridDB key: letters and digits, and only one it says is good.
        access = FormField(body, "key");
        Trim(access);
        bool plain = !access.empty() && access.size() < STEAMGRID_KEY_LEN;
        for (size_t i = 0; plain && i < access.size(); ++i)
            plain = (access[i] >= '0' && access[i] <= '9') || (access[i] >= 'a' && access[i] <= 'z') ||
                    (access[i] >= 'A' && access[i] <= 'Z');
        const int check = plain ? SteamGridCheckKey(access.c_str()) : 0;
        if (check != 1)
        {
            error = Tr(check == 0 ? STR_STEAMGRIDDB_REJECTED : STR_STEAMGRIDDB_UNREACHABLE);
            Wipe(access);
            return false;
        }
        dprintf("[phone] SteamGridDB key accepted from the phone\n");
    }
    else if (FormField(body, "mode") == "keys")
    {
        access = FormField(body, "access");
        secret = FormField(body, "secret");
        Trim(access);
        Trim(secret);
        char header[IAS3_AUTH_HEADER_MAX];
        if (access.empty() || secret.empty() || !BuildIas3AuthHeader(access, secret, header, sizeof(header)))
        {
            error = Tr(STR_THOSE_ARE_TOO_LONG_TO);
            Wipe(secret);
            return false;
        }
        // Only keys Internet Archive says are good. Settings saves keys it
        // couldn't check, so an offline console isn't refused - but here a
        // phone is typing for someone who may already be signed in, and a
        // pair that can't be checked must not replace keys that work.
        char reason[160] = "";
        const KeyCheckResult check = CheckArchiveOrgKeys(header, reason, sizeof(reason), dprintf);
        SecureZeroMemory(header, sizeof(header));
        if (check != KEYS_ACCEPTED)
        {
            error = check == KEYS_REJECTED ? Tr(STR_ARCHIVE_ORG_DIDNT_ACCEPT_THOSE) : Tr(STR_COULDNT_REACH_ARCHIVE_ORG);
            Wipe(secret);
            return false;
        }
        dprintf("[phone] keys accepted from the phone\n");
    }
    else
    {
        email = FormField(body, "email");
        Trim(email);
        std::string password = FormField(body, "password");
        std::string reason;
        const ArchiveOrgSignInResult result =
            ArchiveOrgSignIn(email.c_str(), password.c_str(), access, secret, screenName, reason);
        Wipe(password);
        if (result != SIGN_IN_OK)
        {
            char message[256];
            switch (result)
            {
            case SIGN_IN_NO_ACCOUNT:
                TrFormat(message, sizeof(message), STR_ARCHIVE_ORG_DOESNT_KNOW, email.c_str());
                break;
            case SIGN_IN_BAD_PASSWORD:
                TrFormat(message, sizeof(message), STR_THAT_PASSWORD_ISNT_RIGHT, email.c_str());
                break;
            case SIGN_IN_WRONG_DETAILS:
                TrFormat(message, sizeof(message), STR_EMAIL_OR_PASSWORD_WRONG, email.c_str());
                break;
            case SIGN_IN_REFUSED:
                TrFormat(message, sizeof(message), STR_IT_SAID, reason.c_str());
                break;
            default:
                _snprintf(message, sizeof(message), "%s", Tr(STR_COULDNT_REACH_ARCHIVE_ORG));
                break;
            }
            message[sizeof(message) - 1] = '\0';
            error = message;
            return false;
        }
    }

    EnterCriticalSection(&g_lock);
    Wipe(g_secret);
    g_access = access;
    g_secret = secret;
    g_screenName = screenName;
    g_done = true;
    LeaveCriticalSection(&g_lock);
    Wipe(secret);
    return true;
}

// The headers' Content-Length, its name in any case. -1 if there isn't one.
static long long BodyLength(const char *headers, const char *end)
{
    for (const char *p = strstr(headers, "\r\n"); p != NULL && p < end; p = strstr(p + 2, "\r\n"))
        if (_strnicmp(p + 2, "Content-Length:", 15) == 0)
            return _atoi64(p + 17);
    return -1;
}

// Room for the archive and, beside it, what's in it - at least as much again.
static bool RoomForCopy(long long size)
{
    unsigned long long freeBytes = 0;
    return !DriveFreeSpace(g_copyKindFolder, &freeBytes) || freeBytes / 2 > (unsigned long long)size;
}

#define COPY_BUFFER (256 * 1024) // written to the drive this much at a time
#define COPY_STALL_MS 20000 // nothing at all for this long: the browser's gone

// The archive a browser is sending - what came with the headers, then the
// rest - written beside where it'll be unpacked, and named for the job only
// once it's all here. False, with nothing kept, if it wasn't.
static bool ReceiveCopy(SOCKET client, const char *already, int alreadyLen, long long length, bool sevenZip)
{
    if (length <= 8 || length > 0xFFFFFFFFLL || alreadyLen > length)
        return false;
    CreateDirectoryA(g_copyKindFolder.c_str(), NULL); // the first port; already there is fine
    const std::string part = g_copyKindFolder + "\\Omni360-sent.part";
    char *buffer = (char *)malloc(COPY_BUFFER);
    HANDLE file = buffer != NULL ? CreateFileA(part.c_str(), GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                                               FILE_ATTRIBUTE_NORMAL, NULL)
                                 : INVALID_HANDLE_VALUE;
    if (file == INVALID_HANDLE_VALUE)
    {
        dprintf("[phone] couldn't make the file for a port's copy: %lu\n", GetLastError());
        free(buffer);
        return false;
    }
    // Whatever the headers' read took with them fits: REQUEST_MAX is less.
    memcpy(buffer, already, alreadyLen);
    int filled = alreadyLen;
    long long have = alreadyLen;
    bool ok = true, looked = false;
    const DWORD started = GetTickCount();
    DWORD last = started;
    InterlockedExchange(&g_copyPercent, 0);
    for (;;)
    {
        if (!looked && filled >= 8)
        {
            looked = true;
            ok = memcmp(buffer, sevenZip ? "7z\xBC\xAF\x27\x1C" : "PK\x03\x04", sevenZip ? 6 : 4) == 0;
        }
        if (ok && (filled == COPY_BUFFER || (have == length && filled > 0)))
        {
            DWORD written = 0;
            ok = WriteFile(file, buffer, filled, &written, NULL) && written == (DWORD)filled;
            filled = 0;
            InterlockedExchange(&g_copyPercent, (LONG)(have * 100 / length));
        }
        if (!ok || have == length)
            break;
        // A second at a time, so Not now on the console is never kept waiting.
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(client, &readable);
        timeval wait = { 1, 0 };
        const int ready = select(0, &readable, NULL, NULL, &wait);
        if (InterlockedCompareExchange(&g_stop, 0, 0) != 0 || ready < 0 ||
            (ready == 0 && GetTickCount() - last > COPY_STALL_MS))
            break;
        if (ready == 0)
            continue;
        const long long left = length - have;
        const int room = COPY_BUFFER - filled;
        const int got = recv(client, buffer + filled, left < room ? (int)left : room, 0);
        if (got <= 0)
            break;
        last = GetTickCount();
        filled += got;
        have += got;
    }
    ok = ok && looked && have == length;
    if (!CloseHandle(file))
        ok = false;
    free(buffer);

    // Its url: the page's own code, so it's never another's, and the port's
    // folder, which is what the queue calls it.
    const std::string url = std::string(PHONE_FILE_PREFIX) + g_code + "/" + g_copyFolder + (sevenZip ? ".7z" : ".zip");
    if (ok)
    {
        char kept[600];
        PhoneFilePath(g_copyKindFolder.c_str(), url.c_str(), kept, sizeof(kept));
        DeleteFileA(kept);
        ok = MoveFileA(part.c_str(), kept) != FALSE;
    }
    if (!ok)
        DeleteFileA(part.c_str());
    const DWORD ms = GetTickCount() - started;
    dprintf("[phone] a port's copy: %I64d of %I64d bytes in %lu ms, %s\n", have, length, ms, ok ? "kept" : "not kept");
    InterlockedExchange(&g_copyPercent, -1);
    if (ok)
    {
        EnterCriticalSection(&g_lock);
        Wipe(g_secret);
        g_access = url;
        g_screenName.clear();
        g_done = true;
        LeaveCriticalSection(&g_lock);
    }
    return ok;
}

// The copy page's own requests, under its address: whether there's room for
// a file, then the file. False if it's neither.
static bool ServeCopyFile(SOCKET client, const char *method, const char *rest, const char *request, int have,
                          const char *bodyStart)
{
    if (strcmp(method, "GET") == 0 && strncmp(rest, "/file?size=", 11) == 0)
    {
        const bool room = RoomForCopy(_atoi64(rest + 11));
        Reply(client, room ? "200 OK" : "409 Conflict", room ? "ok" : Tr(STR_PHONE_COPY_NO_ROOM));
        return true;
    }
    if (strcmp(method, "POST") == 0 && strncmp(rest, "/file?type=", 11) == 0 && bodyStart != NULL)
    {
        EnterCriticalSection(&g_lock);
        const bool had = g_done;
        LeaveCriticalSection(&g_lock);
        const bool ok = !had && ReceiveCopy(client, bodyStart, (int)(request + have - bodyStart),
                                            BodyLength(request, bodyStart), strcmp(rest + 11, "7z") == 0);
        Reply(client, ok ? "200 OK" : "400 Bad Request", ok ? "ok" : Tr(STR_PHONE_COPY_LOST));
        return true;
    }
    return false;
}

static void Serve(SOCKET client)
{
    // A few seconds to send it all: a phone, not a slow link.
    DWORD timeout = 5000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));

    static char request[REQUEST_MAX + 1];
    int have = 0;
    char *bodyStart = NULL;
    int contentLength = 0;
    for (;;)
    {
        const int got = recv(client, request + have, REQUEST_MAX - have, 0);
        if (got <= 0)
            break;
        have += got;
        request[have] = '\0';
        if (bodyStart == NULL)
        {
            char *end = strstr(request, "\r\n\r\n");
            if (end != NULL)
            {
                bodyStart = end + 4;
                const char *cl = strstr(request, "\nContent-Length:");
                if (cl == NULL)
                    cl = strstr(request, "\ncontent-length:");
                if (cl != NULL && cl < end)
                    contentLength = atoi(cl + 16);
                if (g_form == PHONE_FORM_COPY)
                    break; // a file isn't read in here
            }
        }
        if (bodyStart != NULL && (request + have) - bodyStart >= contentLength)
            break;
        if (have >= REQUEST_MAX)
            break;
    }
    request[have] = '\0';

    // "GET /code HTTP/1.1" - the path, then the code alone.
    char method[8] = "", path[64] = "";
    sscanf(request, "%7s %63s", method, path);
    std::string page;
    const size_t codeLen = strlen(g_code);
    const bool under = path[0] == '/' && codeLen > 0 && strncmp(path + 1, g_code, codeLen) == 0;
    const bool ours = under && path[1 + codeLen] == '\0';
    const bool steamGrid = g_form == PHONE_FORM_STEAMGRID;
    const bool copy = g_form == PHONE_FORM_COPY;
    if (copy && under && !ours && ServeCopyFile(client, method, path + 1 + codeLen, request, have, bodyStart))
        return;
    if (!ours)
    {
        MessagePage(page,
                    copy ? g_copyName.c_str() : Tr(steamGrid ? STR_STEAMGRIDDB_KEY_TITLE : STR_SIGN_IN_TO_ARCHIVE_ORG),
                    Tr(STR_PHONE_PAGE_CLOSED));
        Reply(client, "404 Not Found", page);
    }
    else if (!copy && strcmp(method, "POST") == 0 && bodyStart != NULL)
    {
        std::string error, email;
        if (SignInFromPhone(bodyStart, error, email))
            MessagePage(page,
                        Tr(steamGrid ? STR_STEAMGRIDDB_KEY_SAVED : STR_PHONE_DONE_TITLE),
                        Tr(steamGrid ? STR_PHONE_STEAMGRIDDB_DONE : STR_PHONE_DONE_TEXT));
        else
            FormPage(page, error.c_str(), email.c_str());
        Reply(client, "200 OK", page);
    }
    else
    {
        FormPage(page, NULL, "");
        Reply(client, "200 OK", page);
    }

    // The form carried a password: gone from the buffer as soon as it's done.
    SecureZeroMemory(request, sizeof(request));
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

void SetPhoneCopy(const char *name, const char *by, const char *post, const char *kindFolder, const char *folder)
{
    EnsureLock();
    StopPhoneSignIn(); // never changed under a page that's up
    g_copyName = name != NULL ? name : "";
    g_copyBy = by != NULL ? by : "";
    g_copyPost = post != NULL ? post : "";
    g_copyKindFolder = kindFolder != NULL ? kindFolder : "";
    g_copyFolder = folder != NULL ? folder : "";
    DeleteFileA((g_copyKindFolder + "\\Omni360-sent.part").c_str()); // one cut off by the console going off
}

int PhoneCopyPercent()
{
    return (int)InterlockedCompareExchange(&g_copyPercent, 0, 0);
}

bool StartPhoneSignIn(char *url, unsigned int urlSize, PhoneForm form)
{
    EnsureLock();
    StopPhoneSignIn();
    g_form = form;

    XNADDR xna;
    memset(&xna, 0, sizeof(xna));
    const DWORD flags = XNetGetTitleXnAddr(&xna);
    if (flags == XNET_GET_XNADDR_PENDING || (flags & XNET_GET_XNADDR_NONE) || xna.ina.s_addr == 0)
        return false;

    // A new code each time: 8 characters, no look-alikes, for an address that
    // can be typed as well as scanned.
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
    BYTE random[8];
    XNetRandom(random, sizeof(random));
    for (int i = 0; i < 8; ++i)
        g_code[i] = alphabet[random[i] % (sizeof(alphabet) - 1)];
    g_code[8] = '\0';

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (PCSTR)&yes, sizeof(yes));
    if (form == PHONE_FORM_COPY)
    {
        // A whole port is coming: room to take it in big pieces, and a little
        // beside a download, as the FTP server's sockets have
        // (FTP_WINDOW_KB). Set here, as what's accepted gets the same.
        int receive = LineInUse() ? 32 * 1024 : 128 * 1024;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, (PCSTR)&receive, sizeof(receive));
    }
    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(PHONE_SIGN_IN_PORT);
    sa.sin_addr.s_addr = INADDR_ANY;
    if (bind(s, (sockaddr *)&sa, sizeof(sa)) != 0 || listen(s, 4) != 0)
    {
        dprintf("[phone] couldn't listen on port %d: WSA error %d\n", PHONE_SIGN_IN_PORT, WSAGetLastError());
        closesocket(s);
        return false;
    }

    EnterCriticalSection(&g_lock);
    g_listen = s;
    g_done = false;
    LeaveCriticalSection(&g_lock);
    InterlockedExchange(&g_stop, 0);
    // The page is built in strings and a sign-in runs TLS on this thread.
    g_thread = CreateThread(NULL, 128 * 1024, ListenThread, NULL, 0, NULL);
    // The housekeeping core, clear of the UI's core 0.
    if (g_thread != NULL)
        XSetThreadProcessor(g_thread, 5);
    if (g_thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        LeaveCriticalSection(&g_lock);
        return false;
    }

    const unsigned char *ip = (const unsigned char *)&xna.ina.s_addr;
    _snprintf(url, urlSize, "http://%u.%u.%u.%u:%d/%s", ip[0], ip[1], ip[2], ip[3], PHONE_SIGN_IN_PORT, g_code);
    url[urlSize - 1] = '\0';
    dprintf("[phone] sign-in page up on port %d\n", PHONE_SIGN_IN_PORT); // not the code
    return true;
}

bool PhoneSignInDone(std::string &accessKey, std::string &secretKey, std::string &screenName)
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const bool done = g_done;
    if (done)
    {
        accessKey = g_access;
        secretKey = g_secret;
        screenName = g_screenName;
        Wipe(g_access);
        Wipe(g_secret);
        g_screenName.clear();
        g_done = false;
    }
    LeaveCriticalSection(&g_lock);
    return done;
}

void StopPhoneSignIn()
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
    // A sign-in in flight can take a few seconds; past that, it's left to end
    // by itself - it only ever writes g_done, which the next start clears.
    WaitForSingleObject(g_thread, 8000);
    CloseHandle(g_thread);
    g_thread = NULL;
    EnterCriticalSection(&g_lock);
    Wipe(g_access);
    Wipe(g_secret);
    g_screenName.clear();
    g_done = false;
    LeaveCriticalSection(&g_lock);
    memset(g_code, 0, sizeof(g_code));
    dprintf("[phone] sign-in page closed\n");
}
