// The From your phone page - see PhonePicture.h. Its server is the sign-in
// page's (PhoneSignIn.cpp), with a body big enough for a picture.

#include "PhonePicture.h"
#include "Strings.h"
#include "OutputConsole.h"
#include "downloadFile.h"

#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

#define XBOX_SO_BYPASS_SECURITY 0x5801
#define HEADER_MAX (16 * 1024)

static CRITICAL_SECTION g_lock;
static bool g_lockReady = false;
static SOCKET g_listen = INVALID_SOCKET;
static HANDLE g_thread = NULL;
static volatile LONG g_stop = 0;
static char g_code[16];

// What the page is for now - the picker that pressed X last - all under
// g_lock: StartPhonePicture changes it while the page is up. n counts the
// changes, so an open page sees a new one and follows it.
static PhonePictureKind g_kind = PHONE_PICTURE_COVER;
static std::string g_name, g_heading, g_path;
static bool g_waiting = false; // a picker's waiting for a picture: else uploads are refused
static bool g_arrived = false;
static int g_serial = 0;
static char g_url[96]; // the page's address, the same while it's up

static void EnsureLock()
{
    if (!g_lockReady)
    {
        InitializeCriticalSection(&g_lock);
        g_lockReady = true;
    }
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

// As a JS string in single quotes: quotes and backslashes escaped, and no
// "<" that could end the script.
static void AppendJsString(std::string &out, const char *text)
{
    out += '\'';
    for (const char *p = text; p != NULL && *p != '\0'; ++p)
    {
        if (*p == '\'' || *p == '\\')
            out += '\\';
        if (*p == '<')
            out += "\\u003c";
        else if (*p == '\n')
            out += "\\n";
        else
            out += *p;
    }
    out += '\'';
}

static void AppendJsonString(std::string &out, const char *text)
{
    out += '"';
    for (const unsigned char *p = (const unsigned char *)text; p != NULL && *p != '\0'; ++p)
    {
        if (*p == '"' || *p == '\\')
        {
            out += '\\';
            out += (char)*p;
        }
        else if (*p < 0x20 || *p == '<')
        {
            char esc[8];
            _snprintf(esc, sizeof(esc), "\\u%04x", *p);
            esc[sizeof(esc) - 1] = '\0';
            out += esc;
        }
        else
            out += (char)*p;
    }
    out += '"';
}

static void AppendUrlEncoded(std::string &out, const char *text)
{
    static const char hex[] = "0123456789ABCDEF";
    for (const unsigned char *p = (const unsigned char *)text; p != NULL && *p != '\0'; ++p)
    {
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' ||
            *p == '_' || *p == '.')
            out += (char)*p;
        else if (*p == ' ')
            out += '+';
        else
        {
            out += '%';
            out += hex[*p >> 4];
            out += hex[*p & 15];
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
            "main{max-width:520px;margin:0 auto;padding:28px 22px 40px}"
            ".brand{font-weight:700;letter-spacing:.02em;color:#9bd88f;margin-bottom:18px}"
            "h1{font-size:24px;margin:0 0 8px}p{color:#bbb;margin:0 0 18px}"
            ".btn,button{display:block;box-sizing:border-box;width:100%;padding:13px;border:0;border-radius:24px;"
            "background:#107c10;color:#fff;font:600 17px system-ui,sans-serif;text-align:center;"
            "text-decoration:none;margin:0 0 12px;cursor:pointer}"
            ".alt{background:#2a2a2a;border:1px solid #444}button:disabled{opacity:.6}"
            "canvas{display:block;width:100%;height:auto;touch-action:none;border-radius:6px;margin:6px 0 14px;"
            "background:#000}"
            "canvas.clear{background:repeating-conic-gradient(#2c2c2c 0 25%,#1c1c1c 0 50%) 0 0/20px 20px}"
            "input[type=range]{width:100%;margin:0 0 18px}"
            ".small{font-size:14px;color:#888}#msg{margin-top:14px;color:#cde8c6}"
            "#paste{min-height:48px;box-sizing:border-box;padding:13px;border:1px dashed #555;border-radius:12px;"
            "color:#ddd;margin:0 0 16px;overflow:hidden;word-break:break-all;outline:none}"
            "#paste:empty:before{content:attr(data-hint);color:#888}"
            "</style></head><body><main><div class=\"brand\">Omni360</div><h1>";
    AppendEscaped(page, title);
    page += "</h1>";
}

// What each kind is drawn at, and what's added to its name to search.
static void KindSize(PhonePictureKind kind, int *w, int *h)
{
    switch (kind)
    {
    case PHONE_PICTURE_BACKGROUND: *w = 1280; *h = 720; break;
    case PHONE_PICTURE_LOGO:       *w = 800;  *h = 400; break;
    default:                       *w = 418;  *h = 512; break; // CoverArt.h's COVER_FRONT_W x COVER_SIZE
    }
}

static const char *KindSearchWords(PhonePictureKind kind)
{
    switch (kind)
    {
    case PHONE_PICTURE_BACKGROUND: return " wallpaper";
    case PHONE_PICTURE_LOGO:       return " logo png";
    default:                       return " cover art";
    }
}

// The crop: the picture under a frame of the art's own shape, drawn at the
// size it's sent at - the canvas is that size, scaled to the screen by CSS.
// Drag moves it, pinch or the wheel or the slider zooms about a point. A
// logo can zoom out past fitting, its clear background round it. The page
// asks <code>/state every second and a half, and follows the picker that's
// waiting: its name, its search, its frame's shape.
static const char kScript[] =
    "const c=document.getElementById('c'),x=c.getContext('2d'),z=document.getElementById('zoom'),"
    "m=document.getElementById('msg'),s=document.getElementById('send'),P=new Map(),hd=document.querySelector('h1'),"
    "sr=document.getElementById('search'),wt=document.getElementById('wait'),ui=document.getElementById('ui');"
    "let W=418,H=512,PNG=false,TYPE='image/jpeg',N=-1,im=null,sc=1,ox=0,oy=0,lo=1,hi=2;"
    "function draw(){x.clearRect(0,0,W,H);if(!PNG){x.fillStyle='#000';x.fillRect(0,0,W,H);}"
    "if(im){x.imageSmoothingQuality='high';x.drawImage(im,ox,oy,im.width*sc,im.height*sc);}}"
    "function k(){return W/c.getBoundingClientRect().width;}"
    "function zoomAt(n,px,py){n=Math.max(lo,Math.min(hi,n));ox=px-(px-ox)*n/sc;oy=py-(py-oy)*n/sc;sc=n;"
    "z.value=Math.round(1000*Math.log(sc/lo)/Math.log(hi/lo));draw();}"
    "function fit(){const i=im,a=Math.min(W/i.width,H/i.height),b=Math.max(W/i.width,H/i.height);"
    "lo=PNG?a/4:a;hi=b*8;sc=PNG?a:b;ox=(W-i.width*sc)/2;oy=(H-i.height*sc)/2;zoomAt(sc,W/2,H/2);}"
    "function apply(t){if(t.n!==N){N=t.n;W=t.w;H=t.h;PNG=t.png;TYPE=PNG?'image/png':'image/jpeg';"
    "c.width=W;c.height=H;c.className=PNG?'clear':'';hd.textContent=t.heading;document.title=t.heading;"
    "sr.href='https://www.google.com/search?udm=2&q='+encodeURIComponent(t.query);"
    "if(im)fit();else draw();m.textContent='';}ui.hidden=!t.waiting;wt.hidden=t.waiting;}"
    "function poll(){fetch(location.pathname+'/state',{cache:'no-store'}).then(r=>r.json()).then(apply)"
    ".catch(()=>{});}poll();setInterval(poll,1500);"
    "function load(src,bad){const i=new Image();i.onload=()=>{im=i;fit();document.getElementById('edit').hidden=false;"
    "m.textContent='';c.scrollIntoView({behavior:'smooth',block:'center'});};"
    "i.onerror=()=>{m.textContent=bad;};i.src=src;}"
    "document.getElementById('file').onchange=e=>{const f=e.target.files[0];if(f)load(URL.createObjectURL(f),T.bad);"
    "e.target.value='';};"
    // Pasted: a picture itself, else a link to one - a data: link is a
    // picture already; any other goes through the console (/fetch).
    "const pa=document.getElementById('paste');let last='';"
    "function link(u){u=(u||'').trim();if(!u||u==last)return;last=u;"
    "if(/^data:image\\//i.test(u)){load(u,T.bad);return;}"
    "if(!/^https?:\\/\\/\\S+$/i.test(u))return;m.textContent=T.getting;"
    "load(location.pathname+'/fetch?u='+encodeURIComponent(u),T.nolink);}"
    "pa.addEventListener('paste',e=>{e.preventDefault();const d=e.clipboardData;if(!d)return;"
    "for(const it of d.items||[]){if(it.kind=='file'&&it.type.indexOf('image/')==0){const f=it.getAsFile();"
    "if(f){last='';load(URL.createObjectURL(f),T.bad);pa.textContent='';return;}}}"
    "const t=d.getData('text/plain')||d.getData('text/uri-list');pa.textContent=t;link(t);});"
    "pa.addEventListener('input',()=>{const t=pa.textContent;const g=pa.querySelector('img');"
    "if(g&&g.src){const u=g.src;pa.textContent='';link(u);return;}link(t);});"
    "z.oninput=()=>zoomAt(lo*Math.pow(hi/lo,z.value/1000),W/2,H/2);"
    "c.onpointerdown=e=>{c.setPointerCapture(e.pointerId);P.set(e.pointerId,{x:e.clientX,y:e.clientY});};"
    "c.onpointermove=e=>{const p=P.get(e.pointerId);if(!p||!im)return;const f=k();"
    "if(P.size==1){ox+=(e.clientX-p.x)*f;oy+=(e.clientY-p.y)*f;p.x=e.clientX;p.y=e.clientY;draw();return;}"
    "const q=[...P.values()],d0=Math.hypot(q[0].x-q[1].x,q[0].y-q[1].y);p.x=e.clientX;p.y=e.clientY;"
    "const d1=Math.hypot(q[0].x-q[1].x,q[0].y-q[1].y),r=c.getBoundingClientRect();"
    "if(d0>0)zoomAt(sc*d1/d0,((q[0].x+q[1].x)/2-r.left)*f,((q[0].y+q[1].y)/2-r.top)*f);};"
    "c.onpointerup=c.onpointercancel=e=>P.delete(e.pointerId);"
    "c.onwheel=e=>{if(!im)return;e.preventDefault();const r=c.getBoundingClientRect(),f=k();"
    "zoomAt(sc*Math.exp(-e.deltaY/300),(e.clientX-r.left)*f,(e.clientY-r.top)*f);};"
    "s.onclick=()=>{if(!im)return;s.disabled=true;s.textContent=T.sending;m.textContent='';"
    "c.toBlob(b=>{if(!b){m.textContent=T.bad;s.disabled=false;s.textContent=T.send;return;}"
    "fetch(location.pathname+'/picture?n='+N,{method:'POST',body:b,headers:{'Content-Type':TYPE}})"
    ".then(r=>{if(r.status==409){m.textContent=T.wait;poll();return;}if(!r.ok)throw 0;m.textContent=T.sent;})"
    ".catch(()=>{m.textContent=T.failed;}).finally(()=>{s.disabled=false;s.textContent=T.send;});},TYPE,0.9);};";

// The page itself is the same for every picker: what it's for comes from
// /state, so one left open follows them.
static void PickerPage(std::string &page)
{
    PageStart(page, "Omni360");
    page += "<p id=\"wait\" hidden>";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_WAITING));
    page += "</p><div id=\"ui\" hidden><p>";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_INTRO));
    page += "</p><a class=\"btn\" id=\"search\" target=\"_blank\" rel=\"noreferrer\" href=\"#\">";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_SEARCH));
    page += "</a><label class=\"btn alt\">";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_CHOOSE));
    page += "<input type=\"file\" id=\"file\" accept=\"image/*\" hidden></label><div id=\"paste\" "
            "contenteditable=\"true\" data-hint=\"";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_PASTE));
    page += "\"></div><div id=\"edit\" hidden><p class=\"small\">";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_CROP_HELP));
    page += "</p><canvas id=\"c\"></canvas><input type=\"range\" id=\"zoom\" min=\"0\" max=\"1000\" value=\"0\">"
            "<button id=\"send\">";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_SEND));
    page += "</button></div></div><p id=\"msg\" aria-live=\"polite\"></p></main><script>const T={send:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_SEND));
    page += ",sending:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_SENDING));
    page += ",sent:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_SENT));
    page += ",failed:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_FAILED));
    page += ",bad:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_UNREADABLE));
    page += ",wait:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_WAITING));
    page += ",getting:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_FETCHING));
    page += ",nolink:";
    AppendJsString(page, Tr(STR_PHONE_PICTURE_LINK_FAILED));
    page += "};";
    page += kScript;
    page += "</script></body></html>";
}

// What the page is for now, as JSON.
static void StateJson(std::string &out)
{
    EnterCriticalSection(&g_lock);
    const PhonePictureKind kind = g_kind;
    const std::string heading = g_heading, query = g_name + KindSearchWords(g_kind);
    const bool waiting = g_waiting;
    const int serial = g_serial;
    LeaveCriticalSection(&g_lock);
    int w = 0, h = 0;
    KindSize(kind, &w, &h);
    char head[128];
    _snprintf(head, sizeof(head), "{\"n\":%d,\"waiting\":%s,\"w\":%d,\"h\":%d,\"png\":%s,\"heading\":", serial,
              waiting ? "true" : "false", w, h, kind == PHONE_PICTURE_LOGO ? "true" : "false");
    head[sizeof(head) - 1] = '\0';
    out = head;
    AppendJsonString(out, heading.c_str());
    out += ",\"query\":";
    AppendJsonString(out, query.c_str());
    out += "}";
}

static void ClosedPage(std::string &page)
{
    PageStart(page, "Omni360");
    page += "<p>";
    AppendEscaped(page, Tr(STR_PHONE_PICTURE_CLOSED));
    page += "</p></main></body></html>";
}

// ---------------------------------------------------------------------------
// Requests
// ---------------------------------------------------------------------------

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

static void Reply(SOCKET s, const char *status, const char *type, const std::string &body)
{
    char head[256];
    _snprintf(head, sizeof(head),
              "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
              "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",
              status, type, (unsigned)body.size());
    head[sizeof(head) - 1] = '\0';
    SendAll(s, head, (int)strlen(head));
    SendAll(s, body.data(), (int)body.size());
}

// A header's value as a number, its name in any case. -1 if it isn't there.
static long HeaderNumber(const char *headers, const char *end, const char *name)
{
    const size_t len = strlen(name);
    for (const char *p = headers; p != NULL && p < end; )
    {
        const char *line = strstr(p, "\r\n");
        if (line == NULL || line >= end)
            break;
        line += 2;
        if (_strnicmp(line, name, len) == 0 && line[len] == ':')
            return atol(line + len + 1);
        p = line;
    }
    return -1;
}

static int HexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static std::string UrlDecoded(const char *text)
{
    std::string out;
    for (const char *p = text; *p != '\0'; ++p)
    {
        if (*p == '%' && HexValue(p[1]) >= 0 && HexValue(p[2]) >= 0)
        {
            out += (char)(HexValue(p[1]) * 16 + HexValue(p[2]));
            p += 2;
        }
        else
            out += *p == '+' ? ' ' : *p;
    }
    return out;
}

static void QuietPrint(const char *, ...)
{
}

// What a picture's first bytes say it is, as a Content-Type; NULL for none
// of the ones a phone's browser opens.
static const char *PictureType(const unsigned char *b, unsigned long long n)
{
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF)
        return "image/jpeg";
    if (n >= 8 && memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0)
        return "image/png";
    if (n >= 6 && (memcmp(b, "GIF87a", 6) == 0 || memcmp(b, "GIF89a", 6) == 0))
        return "image/gif";
    if (n >= 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WEBP", 4) == 0)
        return "image/webp";
    if (n >= 12 && memcmp(b + 4, "ftyp", 4) == 0 && (memcmp(b + 8, "avif", 4) == 0 || memcmp(b + 8, "heic", 4) == 0))
        return memcmp(b + 8, "avif", 4) == 0 ? "image/avif" : "image/heic";
    return NULL;
}

// A pasted link's picture, fetched by the console and handed back: the
// phone can't crop a picture from another site itself - a browser won't let
// a page read another site's pixels - but from this page's own address it
// can. HTTPS only (an http:// link is tried as https://), a few redirects
// followed, and only something that's a picture is passed on. The link
// isn't logged: it's whatever was on the phone's clipboard.
static void ServeFetch(SOCKET client, const char *query)
{
    std::string url = UrlDecoded(query);
    if (_strnicmp(url.c_str(), "http://", 7) == 0)
        url = "https://" + url.substr(7);
    std::string body;
    if (_strnicmp(url.c_str(), "https://", 8) != 0 || url.size() > 2000)
    {
        Reply(client, "400 Bad Request", "text/plain", body);
        return;
    }
    char *buffer = (char *)malloc(PHONE_PICTURE_MAX + 1);
    if (buffer == NULL)
    {
        Reply(client, "500 Internal Server Error", "text/plain", body);
        return;
    }
    int status = 0;
    unsigned long long len = 0;
    for (int hop = 0; hop < 4; ++hop)
    {
        len = PHONE_PICTURE_MAX;
        status = httpRequestHTTPS(url, HTTP_GET, NULL, NULL, "", buffer, &len, false, NULL, 0, QuietPrint);
        if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308)
            break;
        // Handed back in the buffer: where it went.
        buffer[len < PHONE_PICTURE_MAX ? (size_t)len : PHONE_PICTURE_MAX] = '\0';
        std::string next = buffer;
        while (!next.empty() && (next[next.size() - 1] == '\r' || next[next.size() - 1] == '\n' ||
                                 next[next.size() - 1] == ' '))
            next.erase(next.size() - 1);
        if (next.compare(0, 2, "//") == 0)
            next = "https:" + next;
        else if (!next.empty() && next[0] == '/')
        {
            const size_t host = url.find('/', 8);
            next = (host == std::string::npos ? url : url.substr(0, host)) + next;
        }
        if (_strnicmp(next.c_str(), "http://", 7) == 0)
            next = "https://" + next.substr(7);
        if (_strnicmp(next.c_str(), "https://", 8) != 0)
            break;
        url = next;
    }
    const char *type = status == 200 ? PictureType((const unsigned char *)buffer, len) : NULL;
    dprintf("[phone] pasted link: HTTP %d, %I64u bytes, %s\n", status, len, type != NULL ? type : "not a picture");
    if (type == NULL)
    {
        free(buffer);
        Reply(client, "502 Bad Gateway", "text/plain", body);
        return;
    }
    body.assign(buffer, (size_t)len);
    free(buffer);
    Reply(client, "200 OK", type, body);
}

static bool LooksLikePicture(const unsigned char *b, long n)
{
    if (n >= 3 && b[0] == 0xFF && b[1] == 0xD8 && b[2] == 0xFF)
        return true; // JPEG
    return n >= 8 && memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0;
}

// The picture's body - what came with the headers, then the rest - written
// to the waiting picker's file. False if it didn't all come or isn't a
// picture. serial is the picker the page was showing: a picture cropped for
// one that's since closed isn't another's.
static bool ReceivePicture(SOCKET client, const char *already, int alreadyLen, long length)
{
    if (length <= 0 || length > PHONE_PICTURE_MAX || alreadyLen > length)
        return false;
    EnterCriticalSection(&g_lock);
    const std::string path = g_path;
    LeaveCriticalSection(&g_lock);
    unsigned char *body = (unsigned char *)malloc((size_t)length);
    if (body == NULL)
        return false;
    memcpy(body, already, (size_t)alreadyLen);
    long have = alreadyLen;
    while (have < length)
    {
        const int got = recv(client, (char *)body + have, (int)min(length - have, 64L * 1024), 0);
        if (got <= 0)
            break;
        have += got;
    }
    bool ok = have == length && LooksLikePicture(body, length);
    if (ok)
    {
        FILE *f = fopen(path.c_str(), "wb");
        ok = f != NULL && fwrite(body, 1, (size_t)length, f) == (size_t)length;
        if (f != NULL)
            fclose(f);
        if (!ok)
            DeleteFileA(path.c_str());
    }
    free(body);
    dprintf("[phone] picture: %ld bytes, %s\n", length, ok ? "kept" : "not kept");
    if (ok)
    {
        EnterCriticalSection(&g_lock);
        g_arrived = true;
        LeaveCriticalSection(&g_lock);
    }
    return ok;
}

static void Serve(SOCKET client)
{
    // Ten seconds for a picture to come: a phone on the home network.
    DWORD timeout = 10000;
    setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));

    static char request[HEADER_MAX + 1];
    int have = 0;
    char *end = NULL;
    while (end == NULL && have < HEADER_MAX)
    {
        const int got = recv(client, request + have, HEADER_MAX - have, 0);
        if (got <= 0)
            break;
        have += got;
        request[have] = '\0';
        end = strstr(request, "\r\n\r\n");
    }
    if (end == NULL)
        return;

    // A pasted link rides in the path, so room for a long one.
    static char path[2304];
    char method[8] = "";
    path[0] = '\0';
    sscanf(request, "%7s %2303s", method, path);
    const size_t codeLen = strlen(g_code);
    const bool ours = path[0] == '/' && strncmp(path + 1, g_code, codeLen) == 0 && codeLen > 0;
    const char *rest = ours ? path + 1 + codeLen : "";
    std::string page;
    if (ours && strcmp(method, "POST") == 0 && strncmp(rest, "/picture?n=", 11) == 0)
    {
        EnterCriticalSection(&g_lock);
        const bool forThisOne = g_waiting && atoi(rest + 11) == g_serial;
        LeaveCriticalSection(&g_lock);
        if (!forThisOne)
        {
            Reply(client, "409 Conflict", "text/plain", "not waiting");
            return;
        }
        const char *body = end + 4;
        const long length = HeaderNumber(request, end + 2, "Content-Length");
        const bool ok = ReceivePicture(client, body, (int)(request + have - body), length);
        Reply(client, ok ? "200 OK" : "400 Bad Request", "text/plain", ok ? "ok" : "no");
    }
    else if (ours && strcmp(method, "GET") == 0 && strncmp(rest, "/fetch?u=", 9) == 0)
    {
        ServeFetch(client, rest + 9);
    }
    else if (ours && strcmp(method, "GET") == 0 && strcmp(rest, "/state") == 0)
    {
        StateJson(page);
        Reply(client, "200 OK", "application/json", page);
    }
    else if (ours && rest[0] == '\0')
    {
        PickerPage(page);
        Reply(client, "200 OK", "text/html; charset=utf-8", page);
    }
    else
    {
        ClosedPage(page);
        Reply(client, "404 Not Found", "text/html; charset=utf-8", page);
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

bool StartPhonePicture(PhonePictureKind kind, const char *name, const char *heading, const char *path, char *url,
                       unsigned int urlSize)
{
    EnsureLock();
    // Up already: the same address, now for this picker.
    if (g_thread != NULL)
    {
        EnterCriticalSection(&g_lock);
        g_kind = kind;
        g_name = name != NULL ? name : "";
        g_heading = heading != NULL ? heading : "Omni360";
        g_path = path;
        g_waiting = true;
        g_arrived = false;
        ++g_serial;
        LeaveCriticalSection(&g_lock);
        _snprintf(url, urlSize, "%s", g_url);
        url[urlSize - 1] = '\0';
        return true;
    }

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

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET)
        return false;
    BOOL yes = TRUE;
    setsockopt(s, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY, (PCSTR)&yes, sizeof(yes));
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (PCSTR)&yes, sizeof(yes));
    // A picture's a few hundred KB: room to take it in big pieces (as the
    // FTP server's listening socket has).
    int rcvbuf = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvbuf, sizeof(rcvbuf));
    sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(PHONE_PICTURE_PORT);
    sa.sin_addr.s_addr = INADDR_ANY;
    if (bind(s, (sockaddr *)&sa, sizeof(sa)) != 0 || listen(s, 4) != 0)
    {
        dprintf("[phone] couldn't listen on port %d: WSA error %d\n", PHONE_PICTURE_PORT, WSAGetLastError());
        closesocket(s);
        return false;
    }

    EnterCriticalSection(&g_lock);
    g_kind = kind;
    g_name = name != NULL ? name : "";
    g_heading = heading != NULL ? heading : "Omni360";
    g_path = path;
    g_waiting = true;
    ++g_serial;
    g_listen = s;
    g_arrived = false;
    LeaveCriticalSection(&g_lock);
    InterlockedExchange(&g_stop, 0);
    g_thread = CreateThread(NULL, 128 * 1024, ListenThread, NULL, 0, NULL); // a pasted link's fetch runs TLS here
    if (g_thread != NULL)
        XSetThreadProcessor(g_thread, 5); // the housekeeping core, clear of the UI's core 0
    if (g_thread == NULL)
    {
        EnterCriticalSection(&g_lock);
        closesocket(g_listen);
        g_listen = INVALID_SOCKET;
        LeaveCriticalSection(&g_lock);
        return false;
    }

    const unsigned char *ip = (const unsigned char *)&xna.ina.s_addr;
    _snprintf(g_url, sizeof(g_url), "http://%u.%u.%u.%u:%d/%s", ip[0], ip[1], ip[2], ip[3], PHONE_PICTURE_PORT, g_code);
    g_url[sizeof(g_url) - 1] = '\0';
    _snprintf(url, urlSize, "%s", g_url);
    url[urlSize - 1] = '\0';
    dprintf("[phone] picture page up on port %d\n", PHONE_PICTURE_PORT); // not the code
    return true;
}

void PhonePictureIdle()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    g_waiting = false;
    g_arrived = false;
    LeaveCriticalSection(&g_lock);
}

bool PhonePictureArrived()
{
    EnsureLock();
    EnterCriticalSection(&g_lock);
    const bool arrived = g_arrived;
    g_arrived = false;
    LeaveCriticalSection(&g_lock);
    return arrived;
}

void StopPhonePicture()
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
    WaitForSingleObject(g_thread, 12000); // an upload in flight: its ten seconds
    CloseHandle(g_thread);
    g_thread = NULL;
    memset(g_code, 0, sizeof(g_code));
    g_url[0] = '\0';
    g_waiting = false;
    dprintf("[phone] picture page closed\n");
}
