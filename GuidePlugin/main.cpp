/*
FILE : main.cpp
PROJECT : Omni360Guide
DESCRIPTION : A system module Omni360 loads itself (through DashLaunch), for
              an "Omni360 Home" button in the Xbox Guide.

Step 2 of the proof of concept: it watches the Guide build its screens and
writes down each one's name - nothing on screen changes. The Guide (hud.xex)
calls XAM's XuiSceneCreate through an import stub of its own; that stub is
pointed at SceneCreateHook here, which calls the real XuiSceneCreate and
logs what was made. The log is Omni360Guide.log beside the plugin.

The stub is found by what it is, not where: four instructions loading XAM's
XuiSceneCreate address and jumping to it. Exactly one such stub in hud.xex,
or nothing is touched - so another Guide plugin (Aurora's Nova) having
changed it first, or a hud.xex laid out differently, leaves the Guide as it
was and says why in the log.

It also brings the console's Avatar Editor back to Omni360. Omni360 opens
the editor (LaunchAvatarEditor), and the editor's Save and exit starts the
stock dashboard by its path - past DashLaunch's Default=, seen 2026-12-08.
So while the plugin is loaded, it watches for the editor and points the
editor's own loader imports here the same way; a dashboard launch from it
starts Omni360 instead - only when Omni360 opened it, as a marker file it
leaves beside the plugin says (AVATAR_RETURN_FILE). Opened from the stock
dashboard, the editor goes back there as it always did.

Omni360 loads the plugin for the editor even with Omni360 Home in the
Guide switched off; it then leaves a second marker (NO_GUIDE_FILE), and the
Guide is left alone until that's gone.

And it counts the time played in each game (issue #119): Omni360 loads it at
start for that too, unless "play-time: off". See PlayTick.
*/

#include <xtl.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <xkelib.h>
#include <winsockx.h>
#include "TrainerMenu.h"

#define XAM_XUI_SCENE_CREATE 855 // 0x357, as xkelib's export tables have it

#define LOG_MOUNT "Omni360Guide:"
#define OMNI_GAME_MOUNT "Omni360Game:" // Omni360's own folder, for settings.txt and Languages

typedef HRESULT (*XuiSceneCreateFn)(LPCWSTR basePath, LPCWSTR scenePath, void *initData, PVOID *outScene);

static char g_logPath[MAX_PATH] = "";
static XuiSceneCreateFn g_realSceneCreate = NULL;
static volatile LONG g_sceneCount = 0;

// A drive name for the plugin's folder, for its log. A system thread looks
// names up in \System??, a title's in \??: both, as the input bridge does.
static void LinkDrive(const char *name, const char *target)
{
    char systemName[64], titleName[64];
    _snprintf(systemName, sizeof(systemName) - 1, "\\System??\\%s", name);
    systemName[sizeof(systemName) - 1] = '\0';
    _snprintf(titleName, sizeof(titleName) - 1, "\\??\\%s", name);
    titleName[sizeof(titleName) - 1] = '\0';

    STRING link, device;
    RtlInitAnsiString(&device, target);
    RtlInitAnsiString(&link, titleName);
    ObDeleteSymbolicLink(&link);
    ObCreateSymbolicLink(&link, &device);
    RtlInitAnsiString(&link, systemName);
    ObDeleteSymbolicLink(&link);
    ObCreateSymbolicLink(&link, &device);
}

// A line to the debug channel and the log, flushed and closed each time so
// the last line survives a freeze.
void GuideLog(const char *format, ...)
{
    char message[512];
    va_list args;
    va_start(args, format);
    _vsnprintf(message, sizeof(message) - 1, format, args);
    va_end(args);
    message[sizeof(message) - 1] = '\0';

    DbgPrint("[Omni360Guide] %s\n", message);
    if (g_logPath[0] == '\0')
        return;

    char line[600];
    int length = _snprintf(line, sizeof(line) - 1, "[%lu] %s\r\n", GetTickCount(), message);
    if (length < 0)
        length = sizeof(line) - 1;
    line[sizeof(line) - 1] = '\0';

    HANDLE file = CreateFileA(g_logPath, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    SetFilePointer(file, 0, NULL, FILE_END);
    DWORD written = 0;
    WriteFile(file, line, (DWORD)length, &written, NULL);
    FlushFileBuffers(file);
    CloseHandle(file);
}

static void Narrow(LPCWSTR in, char *out, size_t outSize)
{
    if (in == NULL)
    {
        _snprintf(out, outSize - 1, "(null)");
        out[outSize - 1] = '\0';
        return;
    }
    size_t i = 0;
    for (; i < outSize - 1 && in[i] != 0; ++i)
        out[i] = (in[i] < 0x80) ? (char)in[i] : '?';
    out[i] = '\0';
}

// ---------------------------------------------------------------------------
// Reading a scene's elements, through XAM's own XUI (the Guide's), by ordinal
// ---------------------------------------------------------------------------

// As the XDK's xuibase.h and xuimessage.h lay them out; the plugin can't use
// the title-side XUI those headers link to.
struct XuiMessageBlock
{
    DWORD cbSize;
    DWORD dwMessage;
    BOOL bHandled;
    size_t cbData;
    void *pvData;
};

struct XuiSourceText
{
    int iItem;
    int iData;
    BOOL bItemData;
    LPCWSTR szText;
    float fPointSizeOverride;
    BOOL bDisplay;
    float fVScroll;
    DWORD dwStyleFlags;
    int nTextFormatInfo;
    void *pTextFormatInfo;
};


typedef PVOID (*XuiGetOuterFn)(PVOID obj);
typedef HRESULT (*XuiSendMessageFn)(PVOID obj, XuiMessageBlock *message);

typedef struct
{
    float x, y, z;
} XuiVec3;

typedef struct
{
    float x, y;
} XuiPoint2;

typedef struct
{
    XuiPoint2 point;
    XuiPoint2 ptCtl1;
    XuiPoint2 ptCtl2;
    BOOL bSmooth;
} XUIFigurePoint;


// XuiObjectGetProperty's value, as laid out in the XDK's xuibase.h. Bigger
// than the real one on purpose: the extra bytes cost nothing and keep the
// union safe if the runtime writes a quaternion or a custom value.
typedef struct
{
    int type;
    union
    {
        BOOL bVal;
        int nVal;
        unsigned int uVal;
        float fVal;
        WCHAR *szVal;
        XuiVec3 vecVal;
        struct
        {
            void *pvCustomData;
            void *pHandler;
        } customVal;
        unsigned char raw[32];
    };
} XuiPropVal;

typedef HRESULT (*XuiCreateObjectFn)(LPCWSTR className, PVOID *outObj);
typedef HRESULT (*XuiDestroyObjectFn)(PVOID obj);
typedef HRESULT (*XuiElementAddChildFn)(PVOID parent, PVOID child);
typedef HRESULT (*XuiElementGetChildByIdFn)(PVOID obj, LPCWSTR id, PVOID *child);
typedef HRESULT (*XuiElementGetPositionFn)(PVOID obj, XuiVec3 *pos);
typedef HRESULT (*XuiElementSetPositionFn)(PVOID obj, const XuiVec3 *pos);
typedef HRESULT (*XuiElementSetBoundsFn)(PVOID obj, float width, float height);
typedef HRESULT (*XuiObjectGetPropertyIdFn)(PVOID obj, LPCWSTR name, DWORD *id);
typedef HRESULT (*XuiObjectGetPropertyFn)(PVOID obj, DWORD id, DWORD index, XuiPropVal *val);
typedef HRESULT (*XuiObjectSetPropertyFn)(PVOID obj, DWORD id, DWORD index, const XuiPropVal *val);
typedef void (*XuiPropValConstructFn)(XuiPropVal *val);
typedef void (*XuiPropValDestructFn)(XuiPropVal *val);
typedef HRESULT (*XuiPropValSetStringFn)(XuiPropVal *val, LPCWSTR str);
typedef void (*XuiPropValSetFloatFn)(XuiPropVal *val, float f);
typedef void (*XuiPropValSetUintFn)(XuiPropVal *val, unsigned int u);
typedef void (*XuiPropValSetColorFn)(XuiPropVal *val, unsigned int color);
typedef HRESULT (*XuiTextElementSetTextFn)(PVOID obj, LPCWSTR text);
typedef HRESULT (*XuiFigureSetFillFn)(PVOID obj, int fillType, DWORD fillColor, void *stops, int numStops,
                                      float gradientAngle, const void *scale, const void *trans);
typedef struct
{
    DWORD color;
    float pos;
} XuiGradientStop;
typedef HRESULT (*XuiFigureCloseFn)(PVOID obj, BOOL close);
typedef HRESULT (*XuiFigureSetShapeFn)(PVOID obj, const void *points, int numPoints);

// Registering a tiny XUI class lets the Guide's own UI loop tick our
// temperature panel (XuiSetTimer -> XM_TIMER), with no hooks in xam or hud.
#define XM_DESTROY 10
#define XM_INIT 19
#define XM_TIMER 39
#define XM_OMNI360_TEMPS 0x4F4D4E49
typedef HRESULT (APIENTRY *XuiObjectProcFn)(PVOID obj, XuiMessageBlock *message, PVOID instance);
typedef HRESULT (APIENTRY *XuiCreateInstanceFn)(PVOID obj, PVOID *instance);
typedef HRESULT (APIENTRY *XuiDestroyInstanceFn)(PVOID instance);
typedef struct
{
    XuiObjectProcFn ObjectProc;
    XuiCreateInstanceFn CreateInstance;
    XuiDestroyInstanceFn DestroyInstance;
} XuiObjectMethods;
typedef struct
{
    DWORD cbSize;
    LPCWSTR szClassName;
    LPCWSTR szBaseClassName;
    LPCWSTR szClassDetails;
    XuiObjectMethods Methods;
    const void *pPropDefs;
    DWORD dwPropDefCount;
    BOOL bExtensionClass;
} XuiClass;
typedef HRESULT (APIENTRY *XuiRegisterClassFn)(const XuiClass *cls, PVOID *outClass);
typedef HRESULT (APIENTRY *XuiSetTimerFn)(PVOID obj, DWORD id, DWORD ms);
typedef HRESULT (APIENTRY *XuiKillTimerFn)(PVOID obj, DWORD id);
typedef DWORD (*GetLanguageFn)(void);
typedef DWORD (NTAPI *ExGetXConfigSettingFn)(WORD category, WORD setting, PVOID buffer, WORD size, WORD *actualSize);

static XuiGetOuterFn g_getOuter;
static XuiSendMessageFn g_sendMessage;
static bool g_xuiReady = false;

static XuiCreateObjectFn g_createObject;
static XuiDestroyObjectFn g_destroyObject;
static XuiElementAddChildFn g_addChild;
static XuiElementGetChildByIdFn g_childById;
static XuiElementGetPositionFn g_getPosition;
static XuiElementSetPositionFn g_setPosition;
static XuiElementSetBoundsFn g_setBounds;
static XuiObjectGetPropertyIdFn g_propId;
static XuiObjectGetPropertyFn g_getProp;
static XuiObjectSetPropertyFn g_setProp;
static XuiPropValConstructFn g_valConstruct;
static XuiPropValDestructFn g_valDestruct;
static XuiPropValSetStringFn g_valSetString;
static XuiPropValSetFloatFn g_valSetFloat;
static XuiPropValSetUintFn g_valSetUint;
static XuiPropValSetColorFn g_valSetColor;
static XuiTextElementSetTextFn g_textSetText;
static XuiFigureSetFillFn g_figureSetFill;
static XuiFigureCloseFn g_figureClose;
static XuiFigureSetShapeFn g_figureSetShape;
static XuiRegisterClassFn g_registerClass;
static XuiSetTimerFn g_setTimer;
static XuiKillTimerFn g_killTimer;
static GetLanguageFn g_getLanguage;
static ExGetXConfigSettingFn g_exGetXConfig;
static bool g_xuiTextReady = false;

typedef DWORD (*GetTitleIdFn)(VOID);

static PVOID XamExport(HANDLE xam, DWORD ordinal)
{
    PVOID address = NULL;
    XexGetProcedureAddress(xam, ordinal, &address);
    return address;
}

static bool LoadXuiFunctions(HANDLE xam)
{
    g_getOuter = (XuiGetOuterFn)XamExport(xam, 831);
    g_sendMessage = (XuiSendMessageFn)XamExport(xam, 863);
    g_xuiReady = g_getOuter && g_sendMessage;

    g_childById = (XuiElementGetChildByIdFn)XamExport(xam, 810);
    g_createObject = (XuiCreateObjectFn)XamExport(xam, 805);
    g_destroyObject = (XuiDestroyObjectFn)XamExport(xam, 806);
    g_addChild = (XuiElementAddChildFn)XamExport(xam, 808);
    g_getPosition = (XuiElementGetPositionFn)XamExport(xam, 991);
    g_setPosition = (XuiElementSetPositionFn)XamExport(xam, 945);
    g_setBounds = (XuiElementSetBoundsFn)XamExport(xam, 822);
    g_propId = (XuiObjectGetPropertyIdFn)XamExport(xam, 840);
    g_getProp = (XuiObjectGetPropertyFn)XamExport(xam, 839);
    g_setProp = (XuiObjectSetPropertyFn)XamExport(xam, 892);
    g_valConstruct = (XuiPropValConstructFn)XamExport(xam, 889);
    g_valDestruct = (XuiPropValDestructFn)XamExport(xam, 890);
    g_valSetString = (XuiPropValSetStringFn)XamExport(xam, 891);
    g_valSetFloat = (XuiPropValSetFloatFn)XamExport(xam, 2093);
    g_valSetUint = (XuiPropValSetUintFn)XamExport(xam, 922);
    g_valSetColor = (XuiPropValSetColorFn)XamExport(xam, 909);
    g_textSetText = (XuiTextElementSetTextFn)XamExport(xam, 867);
    g_figureSetFill = (XuiFigureSetFillFn)XamExport(xam, 910);
    g_figureClose = (XuiFigureCloseFn)XamExport(xam, 995);
    g_figureSetShape = (XuiFigureSetShapeFn)XamExport(xam, 1017);
    g_registerClass = (XuiRegisterClassFn)XamExport(xam, 842);
    g_setTimer = (XuiSetTimerFn)XamExport(xam, 868);
    g_killTimer = (XuiKillTimerFn)XamExport(xam, 881);
    g_getLanguage = (GetLanguageFn)XamExport(xam, 973);
    HANDLE kernel = NULL;
    PVOID configSetting = NULL;
    if (XexGetModuleHandle("xboxkrnl.exe", &kernel) >= 0 && kernel != NULL &&
        XexGetProcedureAddress(kernel, 16, &configSetting) >= 0 && configSetting != NULL)
        g_exGetXConfig = (ExGetXConfigSettingFn)configSetting;
    g_xuiTextReady = g_createObject && g_destroyObject && g_addChild && g_childById && g_setPosition &&
                     g_setBounds && g_propId && g_getProp && g_setProp && g_valConstruct && g_valDestruct &&
                     g_valSetString && g_valSetFloat && g_valSetUint && g_valSetColor && g_textSetText &&
                     g_registerClass && g_setTimer && g_killTimer;
    return g_xuiReady;
}

// ---------------------------------------------------------------------------
// Issues #36 and #117: console temperatures, the game's Title ID and title
// update version on the Guide's Home tab
// ---------------------------------------------------------------------------

extern "C" VOID HalSendSMCMessage(LPVOID input, LPVOID output);

static bool GetPropValue(PVOID obj, LPCWSTR name, XuiPropVal *val, DWORD *outId)
{
    *outId = 0;
    if (!g_propId || !g_getProp || !g_valConstruct || !g_valDestruct || obj == NULL)
        return false;
    if (FAILED(g_propId(obj, name, outId)))
        return false;
    memset(val, 0, sizeof(*val));
    g_valConstruct(val);
    if (FAILED(g_getProp(obj, *outId, 0, val)))
    {
        g_valDestruct(val);
        return false;
    }
    return true;
}

static bool GetFloatProp(PVOID obj, LPCWSTR name, float *out)
{
    DWORD id = 0;
    XuiPropVal val;
    if (!GetPropValue(obj, name, &val, &id))
        return false;
    bool ok = false;
    if (val.type == 4)
    {
        *out = val.fVal;
        ok = true;
    }
    else if (val.type == 2)
    {
        *out = (float)val.nVal;
        ok = true;
    }
    else if (val.type == 3)
    {
        *out = (float)val.uVal;
        ok = true;
    }
    g_valDestruct(&val);
    return ok;
}

static HRESULT SetStringProp(PVOID obj, LPCWSTR name, LPCWSTR value)
{
    DWORD id = 0;
    if (!g_propId || !g_setProp || FAILED(g_propId(obj, name, &id)))
        return E_FAIL;
    XuiPropVal val;
    memset(&val, 0, sizeof(val));
    g_valConstruct(&val);
    g_valSetString(&val, value);
    const HRESULT hr = g_setProp(obj, id, 0, &val);
    g_valDestruct(&val);
    return hr;
}

static HRESULT SetFloatProp(PVOID obj, LPCWSTR name, float value)
{
    DWORD id = 0;
    if (!g_propId || !g_setProp || FAILED(g_propId(obj, name, &id)))
        return E_FAIL;
    XuiPropVal val;
    memset(&val, 0, sizeof(val));
    g_valConstruct(&val);
    g_valSetFloat(&val, value);
    const HRESULT hr = g_setProp(obj, id, 0, &val);
    g_valDestruct(&val);
    return hr;
}

static HRESULT SetUintProp(PVOID obj, LPCWSTR name, unsigned int value)
{
    DWORD id = 0;
    if (!g_propId || !g_setProp || FAILED(g_propId(obj, name, &id)))
        return E_FAIL;
    XuiPropVal val;
    memset(&val, 0, sizeof(val));
    g_valConstruct(&val);
    g_valSetUint(&val, value);
    const HRESULT hr = g_setProp(obj, id, 0, &val);
    g_valDestruct(&val);
    return hr;
}

static HRESULT SetColorProp(PVOID obj, LPCWSTR name, unsigned int value)
{
    DWORD id = 0;
    if (!g_propId || !g_setProp || FAILED(g_propId(obj, name, &id)))
        return E_FAIL;
    XuiPropVal val;
    memset(&val, 0, sizeof(val));
    g_valConstruct(&val);
    g_valSetColor(&val, value);
    const HRESULT hr = g_setProp(obj, id, 0, &val);
    g_valDestruct(&val);
    return hr;
}

static bool ReadWholeFile(const char *path, char *out, size_t outSize, DWORD *gotOut)
{
    if (outSize < 2)
        return false;
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    DWORD got = 0;
    const BOOL ok = ReadFile(file, out, (DWORD)(outSize - 1), &got, NULL);
    CloseHandle(file);
    if (!ok)
        return false;
    out[got] = '\0';
    if (gotOut != NULL)
        *gotOut = got;
    return true;
}

static char *TrimInPlace(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
        *--end = '\0';
    return s;
}

static bool NormalizeCode(const char *in, char *out, size_t outSize)
{
    if (outSize < 2)
        return false;
    size_t n = 0;
    for (; in != NULL && *in != '\0' && n + 1 < outSize; ++in)
    {
        char c = *in;
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')
            out[n++] = c;
        else if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            break;
        else
            return false;
    }
    out[n] = '\0';
    return n > 0;
}

// Read from both the Guide's thread and the worker's, so each read has its
// own copy of the file.
static bool ReadSettingsValueIn(char *file, const char *key, char *out, size_t outSize);

bool ReadSettingsValue(const char *key, char *out, size_t outSize)
{
    if (out != NULL && outSize > 0)
        out[0] = '\0';
    char *file = (char *)malloc(65536);
    if (file == NULL)
        return false;
    const bool found = ReadSettingsValueIn(file, key, out, outSize);
    free(file);
    return found;
}

static bool ReadSettingsValueIn(char *file, const char *key, char *out, size_t outSize)
{
    if (out == NULL || outSize == 0)
        return false;
    out[0] = '\0';
    if (!ReadWholeFile(OMNI_GAME_MOUNT "\\settings.txt", file, 65536, NULL))
        return false;
    char *p = file;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
        p += 3;
    const size_t keyLen = strlen(key);
    while (*p != '\0')
    {
        char *line = p;
        char *nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
            p = nl + 1;
        }
        else
            p += strlen(p);
        if (line[0] == '#' || strncmp(line, key, keyLen) != 0)
            continue;
        char *v = line + keyLen;
        while (*v == ' ' || *v == '\t')
            v++;
        size_t n = 0;
        while (*v != '\0' && *v != ' ' && *v != '\t' && *v != '\r' && *v != '\n' && n + 1 < outSize)
            out[n++] = *v++;
        out[n] = '\0';
        return n > 0;
    }
    return false;
}

static bool ReadSettingsLanguage(char *out, size_t outSize)
{
    char token[32];
    if (!ReadSettingsValue("language: ", token, sizeof(token)))
        return false;
    return NormalizeCode(token, out, outSize);
}

// Whether the Guide's Home tab shows temperatures. On unless Omni360's
// settings say otherwise; the same "guide-temps: " key its Settings writes.
static bool GuideTempsOn(void)
{
    char value[16];
    if (!ReadSettingsValue("guide-temps: ", value, sizeof(value)))
        return true;
    return _stricmp(value, "off") != 0;
}

// Live telemetry is opt-in: absent or off means no network poll and no status
// for OmniDash. Omni360 writes "yes" when the user turns it on.
static bool GuideLiveOn(void)
{
    char value[16];
    if (!ReadSettingsValue("guide-live: ", value, sizeof(value)))
        return false;
    return _stricmp(value, "on") == 0 || _stricmp(value, "yes") == 0;
}

static const char *ConsoleLanguageCode()
{
    DWORD language = 0;
    if (g_exGetXConfig != NULL)
    {
        DWORD value = 0;
        WORD actual = 0;
        if (g_exGetXConfig(3, 9, &value, sizeof(value), &actual) == 0 && actual >= sizeof(DWORD) && value != 0)
            language = value;
    }
    if (language == 0 && g_getLanguage != NULL)
        language = g_getLanguage();
    switch (language)
    {
    case 0x02: return "ja";
    case 0x03: return "de";
    case 0x04: return "fr";
    case 0x05: return "es";
    case 0x06: return "it";
    case 0x07: return "ko";
    case 0x08: return "zh-tw";
    case 0x09: return "pt";
    case 0x0B: return "pl";
    case 0x0C: return "ru";
    case 0x0D: return "sv";
    case 0x0E: return "tr";
    case 0x0F: return "nb";
    case 0x10: return "nl";
    case 0x11: return "zh";
    default:   return "en";
    }
}

void SelectedLanguageCode(char *out, size_t outSize)
{
    out[0] = '\0';
    if (!ReadSettingsLanguage(out, outSize))
        NormalizeCode(ConsoleLanguageCode(), out, outSize);
    if (out[0] == '\0')
    {
        _snprintf(out, outSize, "en");
        out[outSize - 1] = '\0';
    }
}

static void CopyWideLabel(const char *utf8, WCHAR *out, size_t chars)
{
    if (out == NULL || chars == 0)
        return;
    out[0] = '\0';
    if (utf8 == NULL)
        return;
    const unsigned char *s = (const unsigned char *)utf8;
    size_t n = 0;
    while (*s != 0 && n + 1 < chars)
    {
        const DWORD c = *s++;
        DWORD cp = '?';
        if (c < 0x80)
            cp = c;
        else if ((c & 0xE0) == 0xC0 && s[0] != 0)
        {
            cp = ((c & 0x1F) << 6) | (s[0] & 0x3F);
            s += 1;
        }
        else if ((c & 0xF0) == 0xE0 && s[0] != 0 && s[1] != 0)
        {
            cp = ((c & 0x0F) << 12) | ((s[0] & 0x3F) << 6) | (s[1] & 0x3F);
            s += 2;
        }
        else if ((c & 0xF8) == 0xF0 && s[0] != 0 && s[1] != 0 && s[2] != 0)
        {
            cp = ((c & 0x07) << 18) | ((s[0] & 0x3F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
            s += 3;
            if (cp >= 0x10000)
            {
                if (n + 2 >= chars)
                    break;
                cp -= 0x10000;
                out[n++] = (WCHAR)(0xD800 + (cp >> 10));
                out[n++] = (WCHAR)(0xDC00 + (cp & 0x3FF));
                continue;
            }
        }
        out[n++] = (WCHAR)cp;
    }
    out[n] = '\0';
}

static const char *const kEnglishGuideLabels[6] = { "CPU", "GPU", "Memory", "Case", "ID", "TU" };

struct GuideLanguage
{
    const char *code;
    const char *labels[6]; // CPU, GPU, Memory, Case, ID, TU
};

static const GuideLanguage kGuideLanguages[] =
{
    { "en",    { "CPU", "GPU", "Memory", "Case", "ID", "TU" } },
    { "de",    { "CPU", "GPU", "Speicher", "Geh\xC3\xA4use", "ID", "TU" } },
    { "en-ca", { "CPU", "GPU", "Memory", "Case", "ID", "TU" } },
    { "es",    { "CPU", "GPU", "Memoria", "Carcasa", "ID", "TU" } },
    { "fr",    { "CPU", "GPU", "M\xC3\xA9moire", "Bo\xC3\xAEtier", "ID", "TU" } },
    { "hu",    { "CPU", "GPU", "Mem\xC3\xB3ria", "H\xC3\xA1z", "ID", "TU" } },
    { "it",    { "CPU", "GPU", "Memoria", "Scocca", "ID", "TU" } },
    { "pl",    { "CPU", "GPU", "Pami\xC4\x99\xC4\x87", "Obudowa", "ID", "TU" } },
    { "pt-br", { "CPU", "GPU", "Mem\xC3\xB3ria", "Gabinete", "ID", "TU" } },
    { "ru",    { "CPU", "GPU", "\xD0\x9F\xD0\xB0\xD0\xBC\xD1\x8F\xD1\x82\xD1\x8C", "\xD0\x9A\xD0\xBE\xD1\x80\xD0\xBF\xD1\x83\xD1\x81", "ID", "TU" } },
    { "tr",    { "CPU", "GPU", "Bellek", "Kasa", "ID", "TU" } },
    { "zh-cn", { "CPU", "GPU", "\xE5\x86\x85\xE5\xAD\x98", "\xE6\x9C\xBA\xE7\xAE\xB1", "ID", "TU" } },
};

static bool CodeEquals(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0')
    {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z')
            x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z')
            y = (char)(y - 'A' + 'a');
        if (x != y)
            return false;
    }
    return *a == '\0' && *b == '\0';
}

static int FindGuideLanguage(const char *code)
{
    const int count = (int)(sizeof(kGuideLanguages) / sizeof(kGuideLanguages[0]));
    for (int i = 0; i < count; ++i)
        if (CodeEquals(kGuideLanguages[i].code, code))
            return i;
    const size_t len = strlen(code);
    if (len > 0)
    {
        for (int i = 0; i < count; ++i)
        {
            const char *candidate = kGuideLanguages[i].code;
            if (strlen(candidate) > len && candidate[len] == '-' && _strnicmp(candidate, code, len) == 0)
                return i;
        }
    }
    return -1;
}

static bool ApplyLanguageFile(const char *code, WCHAR labels[6][64])
{
    char path[MAX_PATH];
    _snprintf(path, sizeof(path) - 1, OMNI_GAME_MOUNT "\\Languages\\%s.txt", code);
    path[sizeof(path) - 1] = '\0';
    static char file[131072];
    if (!ReadWholeFile(path, file, sizeof(file), NULL))
        return false;
    char *p = file;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF)
        p += 3;
    while (*p != '\0')
    {
        char *line = p;
        char *nl = strchr(p, '\n');
        if (nl != NULL)
        {
            *nl = '\0';
            p = nl + 1;
        }
        else
            p += strlen(p);
        char *t = TrimInPlace(line);
        if (t[0] == '#')
            continue;
        char *eq = strchr(t, '=');
        if (eq == NULL)
            continue;
        *eq = '\0';
        char *key = TrimInPlace(t);
        char *value = TrimInPlace(eq + 1);
        if (value[0] == '\0')
            continue;
        int which = -1;
        if (strcmp(key, "SYSTEM_TEMP_CPU") == 0)
            which = 0;
        else if (strcmp(key, "SYSTEM_TEMP_GPU") == 0)
            which = 1;
        else if (strcmp(key, "SYSTEM_TEMP_MEMORY") == 0)
            which = 2;
        else if (strcmp(key, "SYSTEM_TEMP_CASE") == 0)
            which = 3;
        if (which >= 0)
            CopyWideLabel(value, labels[which], 64);
    }
    return true;
}

static WCHAR g_guideLabels[6][64];

static void LoadGuideLabels()
{
    for (int i = 0; i < 6; ++i)
        CopyWideLabel(kEnglishGuideLabels[i], g_guideLabels[i], 64);
    char code[32];
    SelectedLanguageCode(code, sizeof(code));
    if (ApplyLanguageFile(code, g_guideLabels))
        return;
    const int index = FindGuideLanguage(code);
    if (index >= 0)
    {
        for (int i = 0; i < 6; ++i)
            CopyWideLabel(kGuideLanguages[index].labels[i], g_guideLabels[i], 64);
    }
}

// The Guide's Home tab and the live telemetry worker both read the SMC; one
// CRITICAL_SECTION keeps their 16-byte exchanges from overlapping.
static CRITICAL_SECTION g_smcLock;

static void ReadGuideTemps(int out[4])
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = 0x07;
    EnterCriticalSection(&g_smcLock);
    HalSendSMCMessage(request, reply);
    LeaveCriticalSection(&g_smcLock);
    for (int i = 0; i < 4; ++i)
    {
        const float c = (float)(reply[1 + i * 2] | (reply[2 + i * 2] << 8)) / 256.0f;
        out[i] = (int)(c * 10.0f + 0.5f);
    }
}

static void FormatTempValue(WCHAR *text, size_t chars, int tenths)
{
    if (text == NULL || chars == 0)
        return;
    const bool negative = tenths < 0;
    const int value = negative ? -tenths : tenths;
    _snwprintf(text, chars - 1, L"%s%d.%d\x00B0" L"C", negative ? L"-" : L"", value / 10, value % 10);
    text[chars - 1] = '\0';
}

static PVOID g_tempPanel = NULL;
static PVOID g_tempClass = NULL;
static PVOID g_tempValues[4];
static int g_tempShown[4];

static PVOID g_infoValue = NULL;
static unsigned __int64 g_infoShown = ~(unsigned __int64)0;

// The running game's title in the high half, its update number in the low,
// written by the worker in one 64-bit store so the Guide never reads one
// game's ID with another game's TU. TU_NUMBER_PENDING while the worker has
// not answered yet for a game that has just started.
#define TU_NUMBER_PENDING 0xFFFFFFFFUL
static volatile unsigned __int64 g_titleUpdate = 0;

static DWORD PlayingTitle(void);

// Only reads the worker's cached value; never touches the disk on the UI thread.
static DWORD HomeTitleUpdateValue(DWORD titleId)
{
    if (titleId == 0)
        return 0;
    const unsigned __int64 known = g_titleUpdate;
    if ((DWORD)(known >> 32) != titleId)
        return TU_NUMBER_PENDING;
    return (DWORD)known;
}

static void FormatHomeInfoText(WCHAR *out, size_t chars, DWORD titleId, DWORD tuValue)
{
    WCHAR titleText[16], tuText[16];
    if (titleId != 0)
        _snwprintf(titleText, 15, L"%08lX", (unsigned long)titleId);
    else
        _snwprintf(titleText, 15, L"-");
    titleText[15] = '\0';
    if (titleId == 0 || tuValue == TU_NUMBER_PENDING)
        _snwprintf(tuText, 15, L"-");
    else
        _snwprintf(tuText, 15, L"%lu", (unsigned long)tuValue);
    tuText[15] = '\0';
    _snwprintf(out, chars - 1, L"%s: %s   |   %s: %s", g_guideLabels[4], titleText, g_guideLabels[5], tuText);
    out[chars - 1] = '\0';
}

static void RefreshHomeTemperatures(void)
{
    int temps[4];
    ReadGuideTemps(temps);
    for (int i = 0; i < 4; ++i)
    {
        if (g_tempValues[i] == NULL || temps[i] == g_tempShown[i])
            continue;
        WCHAR value[32];
        FormatTempValue(value, sizeof(value) / sizeof(value[0]), temps[i]);
        g_textSetText(g_tempValues[i], value);
        g_tempShown[i] = temps[i];
    }

    // The ID and TU label used to be written once when the panel was built and
    // then left showing that first game forever. Refresh it with the same 1 s
    // timer from the worker's cached values (no disk reads here).
    if (g_infoValue != NULL)
    {
        const DWORD title = PlayingTitle();
        const DWORD tu = HomeTitleUpdateValue(title);
        const unsigned __int64 key = ((unsigned __int64)title << 32) | tu;
        if (key != g_infoShown)
        {
            WCHAR info[224];
            FormatHomeInfoText(info, sizeof(info) / sizeof(info[0]), title, tu);
            g_textSetText(g_infoValue, info);
            g_infoShown = key;
        }
    }
}

static HRESULT APIENTRY HomeTempPanelProc(PVOID obj, XuiMessageBlock *message, PVOID instance)
{
    (void)instance;
    if (message == NULL)
        return S_OK;
    if (message->dwMessage == XM_TIMER && message->pvData != NULL && message->cbData >= sizeof(DWORD))
    {
        if (*(const DWORD *)message->pvData == XM_OMNI360_TEMPS)
        {
            RefreshHomeTemperatures();
            message->bHandled = TRUE;
        }
    }
    else if (message->dwMessage == XM_DESTROY && obj == g_tempPanel)
    {
        if (g_killTimer != NULL)
            g_killTimer(obj, XM_OMNI360_TEMPS);
        g_tempPanel = NULL;
        g_infoValue = NULL;
        g_infoShown = ~(unsigned __int64)0;
        for (int i = 0; i < 4; ++i)
            g_tempValues[i] = NULL;
    }
    return S_OK;
}

static HRESULT APIENTRY HomeTempPanelCreate(PVOID obj, PVOID *instance)
{
    if (instance != NULL)
        *instance = obj;
    return S_OK;
}

static HRESULT APIENTRY HomeTempPanelDestroy(PVOID instance)
{
    (void)instance;
    return S_OK;
}

static bool EnsureHomeTempClass(void)
{
    if (g_tempClass != NULL)
        return true;
    if (g_registerClass == NULL)
        return false;
    XuiClass cls;
    memset(&cls, 0, sizeof(cls));
    cls.cbSize = sizeof(cls);
    cls.szClassName = L"Omni360TempPanel";
    cls.szBaseClassName = L"XuiScene";
    cls.Methods.ObjectProc = HomeTempPanelProc;
    cls.Methods.CreateInstance = HomeTempPanelCreate;
    cls.Methods.DestroyInstance = HomeTempPanelDestroy;
    PVOID handle = NULL;
    const HRESULT hr = g_registerClass(&cls, &handle);
    if (FAILED(hr) || handle == NULL)
    {
        GuideLog("temperatures: XuiRegisterClass -> %08lX", (unsigned long)hr);
        return false;
    }
    g_tempClass = handle;
    return true;
}

static void AddTempBar(PVOID scene, LPCWSTR id, float x, float y, float width, float height, unsigned int color)
{
    if (g_createObject == NULL || g_addChild == NULL || g_figureSetFill == NULL || g_figureClose == NULL ||
        g_figureSetShape == NULL)
        return;
    PVOID bar = NULL;
    const HRESULT created = g_createObject(L"XuiFigure", &bar);
    if (FAILED(created) || bar == NULL)
        return;
    SetStringProp(bar, L"Id", id);
    SetFloatProp(bar, L"Width", width);
    SetFloatProp(bar, L"Height", height);
    XuiVec3 pos;
    pos.x = x;
    pos.y = y;
    pos.z = 0.0f;
    g_setPosition(bar, &pos);
    g_setBounds(bar, width, height);
    static XuiGradientStop stops[1];
    stops[0].color = color;
    stops[0].pos = 0.0f;
    static XuiPoint2 scale = { 1.0f, 1.0f };
    static XuiPoint2 trans = { 0.0f, 0.0f };
    g_figureSetFill(bar, 1 /* solid */, color, stops, 1, 0.0f, &scale, &trans);
    g_figureClose(bar, TRUE);
    static XUIFigurePoint points[4];
    memset(points, 0, sizeof(points));
    points[0].point.x = 0.0f; points[0].point.y = 0.0f;
    points[1].point.x = width; points[1].point.y = 0.0f;
    points[2].point.x = width; points[2].point.y = height;
    points[3].point.x = 0.0f; points[3].point.y = height;
    for (int i = 0; i < 4; ++i)
    {
        points[i].ptCtl1 = points[i].point;
        points[i].ptCtl2 = points[(i + 1) % 4].point;
    }
    g_figureSetShape(bar, points, 4);
    const HRESULT addHr = g_addChild(scene, bar);
    if (FAILED(addHr) && g_destroyObject != NULL)
        g_destroyObject(bar);
}

static HRESULT AddTempCell(PVOID scene, LPCWSTR id, const WCHAR *text, float x, float y, float width, float height,
                           float pointSize, unsigned int color)
{
    PVOID obj = NULL;
    const HRESULT created = g_createObject(L"XuiText", &obj);
    if (FAILED(created) || obj == NULL)
        return FAILED(created) ? created : E_FAIL;
    SetStringProp(obj, L"Id", id);
    SetFloatProp(obj, L"Width", width);
    SetFloatProp(obj, L"Height", height);
    SetFloatProp(obj, L"PointSize", pointSize);
    SetUintProp(obj, L"TextStyle", 1040); // centered, no wordwrap
    SetColorProp(obj, L"TextColor", color);
    SetColorProp(obj, L"DropShadowColor", 0x00000000);
    XuiVec3 pos;
    pos.x = x;
    pos.y = y;
    pos.z = 0.0f;
    g_textSetText(obj, text);
    g_setPosition(obj, &pos);
    g_setBounds(obj, width, height);
    const HRESULT addHr = g_addChild(scene, obj);
    if (FAILED(addHr) && g_destroyObject != NULL)
        g_destroyObject(obj);
    return addHr;
}

// The title update a running game will have applied: its update number from
// numbers.txt (written by TitleUpdates.cpp, or from a number read locally and
// remembered there by the dashboard) or its display name, falling back to the
// header's version at 0x358 when no number is known. From a file where the
// console looks rather than one Omni360 has set aside, on ListTitleUpdates'
// rule. Zero if none.
static DWORD ReadBigEndian32(const unsigned char *p)
{
    return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | (DWORD)p[3];
}

// The same reading as TitleUpdates.cpp's NumberFromName. Keep them in step.
static DWORD NumberFromName(const char *name)
{
    for (const char *p = name; *p != '\0'; ++p)
    {
        if (_strnicmp(p, "Title Update", 12) != 0)
            continue;
        const char *q = p + 12;
        while (*q == ' ')
            ++q;
        if (*q == '#')
        {
            ++q;
            while (*q == ' ')
                ++q;
        }
        if (*q < '0' || *q > '9')
            continue;
        DWORD n = 0;
        while (*q >= '0' && *q <= '9')
        {
            n = n * 10 + (DWORD)(*q - '0');
            ++q;
            if (n > 100000UL)
                return 0; // runaway digits, not an update number
        }
        if (n > 0)
            return n;
    }
    return 0;
}

// numbers.txt lives on Hdd1 through kUpdateDrives[0]'s link to the HDD.
#define GUIDE_TU_NUMBERS_FILE "Omni360Hdd1:\\Omni360\\Title updates\\numbers.txt"

static char *ReadNumbersText(const char *path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return NULL;
    DWORD high = 0;
    const unsigned long size = GetFileSize(h, &high);
    if (size == INVALID_FILE_SIZE || high != 0 || size == 0)
    {
        CloseHandle(h);
        return NULL;
    }
    const unsigned long toRead = size > 8 * 1024 * 1024UL ? 8 * 1024 * 1024UL : size;
    char *text = (char *)malloc(toRead + 1);
    if (text == NULL)
    {
        CloseHandle(h);
        return NULL;
    }
    unsigned long total = 0;
    while (total < toRead)
    {
        DWORD got = 0;
        if (!ReadFile(h, text + total, toRead - total, &got, NULL) || got == 0)
            break;
        total += got;
    }
    CloseHandle(h);
    text[total] = '\0';
    return text;
}

static unsigned long NumberForText(const char *text, const char *contentId)
{
    if (text == NULL || contentId == NULL || contentId[0] == '\0')
        return 0;
    unsigned long found = 0;
    for (const char *line = text; *line != '\0';)
    {
        const char *next = strchr(line, '\n');
        const size_t len = next != NULL ? (size_t)(next - line) : strlen(line);
        if (len > 41 && line[40] == ' ' && _strnicmp(line, contentId, 40) == 0)
            found = strtoul(line + 41, NULL, 10);
        if (next == NULL)
            break;
        line = next + 1;
    }
    return found;
}

static void ReadDisplayName(const unsigned char *header, char *name, size_t nameSize)
{
    size_t o = 0;
    for (int i = 0; i < 0x80 / 2 && o + 4 < nameSize; ++i)
    {
        const unsigned int c = (header[0x411 + i * 2] << 8) | header[0x411 + i * 2 + 1];
        if (c == 0)
            break;
        if (c < 0x80)
            name[o++] = (char)c;
        else if (c < 0x800)
        {
            name[o++] = (char)(0xC0 | (c >> 6));
            name[o++] = (char)(0x80 | (c & 0x3F));
        }
        else
        {
            name[o++] = (char)(0xE0 | (c >> 12));
            name[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            name[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    name[o] = '\0';
    // Some have doubled spaces ("Just Cause 2  Title Update #1").
    for (char *p = name; *p != '\0'; ++p)
    {
        while (p[0] == ' ' && p[1] == ' ')
            memmove(p, p + 1, strlen(p));
    }
}

struct FoundUpdate
{
    DWORD number;     // update number from numbers.txt or the name; 0 if unknown
    DWORD version;    // the header's version at 0x358
    bool found;
    char path[300];
};

// Reads the same header fields as TitleUpdates.cpp's ReadUpdateHeader, on the
// same share rules and folder checks (checkTitle false in Content, true in Cache).
static bool ReadUpdateInfo(const char *path, DWORD titleId, bool checkTitle, const char *numbersText, FoundUpdate *out)
{
    HANDLE file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    unsigned char header[0x500];
    DWORD got = 0;
    const BOOL ok = ReadFile(file, header, sizeof(header), &got, NULL);
    CloseHandle(file);
    if (!ok || got != sizeof(header))
        return false;
    if (memcmp(header, "LIVE", 4) != 0 && memcmp(header, "CON ", 4) != 0 && memcmp(header, "PIRS", 4) != 0)
        return false;
    if (ReadBigEndian32(header + 0x344) != 0x000B0000)
        return false;
    if (checkTitle && ReadBigEndian32(header + 0x360) != titleId)
        return false;

    out->version = ReadBigEndian32(header + 0x358);
    char contentId[41];
    for (int i = 0; i < 20; ++i)
        _snprintf(contentId + i * 2, 3, "%02X", header[0x32C + i]);
    contentId[40] = '\0';
    out->number = (DWORD)NumberForText(numbersText, contentId);
    if (out->number == 0)
    {
        char name[128];
        ReadDisplayName(header, name, sizeof(name));
        out->number = (DWORD)NumberFromName(name);
    }
    _snprintf(out->path, sizeof(out->path), "%s", path);
    out->path[sizeof(out->path) - 1] = '\0';
    out->found = true;
    return true;
}

// Which of two candidates is newer, on CompareUpdates' rule for two updates
// that are both on (ListTitleUpdates' on locations). Keep them in step.
static bool UpdateNewer(const FoundUpdate &x, const FoundUpdate &y)
{
    if (!x.found)
        return false;
    if (!y.found)
        return true;
    if (x.number != 0 && y.number != 0 && x.number != y.number)
        return x.number > y.number;
    if (x.version != y.version)
        return x.version > y.version;
    if (x.number != y.number)
        return x.number > y.number;
    return _stricmp(x.path, y.path) < 0;
}

static void ScanUpdateFolder(const char *folder, const char *pattern, DWORD titleId, bool checkTitle,
                             const char *numbersText, FoundUpdate *best)
{
    char search[300];
    _snprintf(search, sizeof(search) - 1, "%s\\%s", folder, pattern);
    search[sizeof(search) - 1] = '\0';
    WIN32_FIND_DATAA found;
    HANDLE h = FindFirstFileA(search, &found);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do
    {
        if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        char path[320];
        _snprintf(path, sizeof(path) - 1, "%s\\%s", folder, found.cFileName);
        path[sizeof(path) - 1] = '\0';
        FoundUpdate u;
        memset(&u, 0, sizeof(u));
        if (!ReadUpdateInfo(path, titleId, checkTitle, numbersText, &u))
            continue;
        if (UpdateNewer(u, *best))
            *best = u;
    } while (FindNextFileA(h, &found));
    FindClose(h);
}

// The drives, by names of the plugin's own: "Hdd1:" and the like are
// Omni360's, and gone once a game is running. Linked in DllMain.
static const char *const kUpdateDrives[][2] = {
    { "Omni360Hdd1:", "\\Device\\Harddisk0\\Partition1" },
    { "Omni360Usb0:", "\\Device\\Mass0" },
    { "Omni360Usb1:", "\\Device\\Mass1" },
    { "Omni360Usb2:", "\\Device\\Mass2" },
};

static void LinkUpdateDrives()
{
    for (int d = 0; d < (int)(sizeof(kUpdateDrives) / sizeof(kUpdateDrives[0])); ++d)
        LinkDrive(kUpdateDrives[d][0], kUpdateDrives[d][1]);
}

// Opens every update in the drives' Content and Cache folders on the on
// locations: about 0.4 s with 23 of them (December 2026), so the worker does it
// once as a game starts (TitleUpdateTick), never on the UI thread.
static DWORD ActiveTitleUpdateVersion(DWORD titleId)
{
    if (titleId == 0)
        return 0;
    char *numbers = ReadNumbersText(GUIDE_TU_NUMBERS_FILE);
    FoundUpdate best;
    memset(&best, 0, sizeof(best));
    for (int d = 0; d < (int)(sizeof(kUpdateDrives) / sizeof(kUpdateDrives[0])); ++d)
    {
        char content[300];
        _snprintf(content, sizeof(content) - 1, "%s\\Content\\0000000000000000\\%08lX\\000B0000", kUpdateDrives[d][0],
                  (unsigned long)titleId);
        content[sizeof(content) - 1] = '\0';
        ScanUpdateFolder(content, "*", titleId, false, numbers, &best);
        char cache[300];
        _snprintf(cache, sizeof(cache) - 1, "%s\\Cache", kUpdateDrives[d][0]);
        cache[sizeof(cache) - 1] = '\0';
        ScanUpdateFolder(cache, "TU_*", titleId, true, numbers, &best);
    }
    if (numbers != NULL)
        free(numbers);
    return best.number != 0 ? best.number : best.version;
}

// Runs on the worker thread every half second. Looks the update number up once
// when a game starts, as the plugin always has: a running game can't switch
// updates, and Omni360 isn't running to write numbers.txt while it plays.
static void TitleUpdateTick()
{
    static DWORD looked = 0;
    const DWORD title = PlayingTitle();
    if (title == 0)
    {
        looked = 0;
        g_titleUpdate = 0;
        return;
    }
    if (title == looked)
        return;
    looked = title;
    const DWORD value = ActiveTitleUpdateVersion(title);
    GuideLog("tu: %08lX update number %lu", (unsigned long)title, (unsigned long)value);
    g_titleUpdate = ((unsigned __int64)title << 32) | value;
}

// Where the Home tab's last row ends. The tab is 200 high and its rows 28:
// three of them with a profile on the console only, five with nobody signed
// in, and seven on Xbox Live - Friends, Party, Messages and the rest - which
// leave no room for anything below (issue #144; out of hud.xex's HomeTab
// scenes on 17559). 0 if the rows can't be found.
static float HomeRowsEnd(PVOID scene)
{
    static const LPCWSTR kRows[] = { L"btnDashboard", L"btnConnectToLive", L"btnFriends", L"btnParty", L"btnMessages",
                                     L"btnBeacons", L"btnChatIM", L"btnSignIn", L"btnCreateNewGamertag",
                                     L"btnRecoverGamertag", L"btnDiscInTray" };
    float end = 0.0f;
    for (int i = 0; i < (int)(sizeof(kRows) / sizeof(kRows[0])) && g_getPosition != NULL; ++i)
    {
        PVOID row = NULL;
        XuiVec3 at = { 0.0f, 0.0f, 0.0f };
        float height = 28.0f;
        if (FAILED(g_childById(scene, kRows[i], &row)) || row == NULL || FAILED(g_getPosition(row, &at)))
            continue;
        GetFloatProp(row, L"Height", &height);
        if (at.y + height > end)
            end = at.y + height;
    }
    return end;
}

static void AddHomeTemperatures(PVOID scene, const char *sceneName)
{
    if (!g_xuiTextReady || strncmp(sceneName, "HomeTab", 7) != 0 || !GuideTempsOn())
        return;
    PVOID existing = NULL;
    if (SUCCEEDED(g_childById(scene, L"omni360TempPanel", &existing)) && existing != NULL)
        return;
    if (!EnsureHomeTempClass())
        return;

    LoadGuideLabels();
    int temps[4];
    ReadGuideTemps(temps);
    const DWORD titleId = PlayingTitle();
    const DWORD tuValue = HomeTitleUpdateValue(titleId);

    float rootWidth = 323.0f, rootHeight = 200.0f;
    GetFloatProp(scene, L"Width", &rootWidth);
    GetFloatProp(scene, L"Height", &rootHeight);

    // Only what fits under the rows: the temperatures, then the line above
    // them with the game's ID.
    const float headerHeight = 15.0f;
    const float valueHeight = 18.0f;
    const float infoHeight = 15.0f;
    const float baseY = rootHeight > headerHeight + valueHeight ? rootHeight - (headerHeight + valueHeight) : 0.0f;
    const float y = baseY + 4.0f;
    const float infoY = baseY - infoHeight - 2.0f;
    const float rowsEnd = HomeRowsEnd(scene);
    if (rowsEnd > y)
    {
        GuideLog("temperatures: no room on %s, its rows end at %d of %d", sceneName, (int)rowsEnd, (int)rootHeight);
        return;
    }

    PVOID panel = NULL;
    const HRESULT created = g_createObject(L"Omni360TempPanel", &panel);
    if (FAILED(created) || panel == NULL)
    {
        GuideLog("temperatures: creating panel -> %08lX", (unsigned long)created);
        return;
    }
    SetStringProp(panel, L"Id", L"omni360TempPanel");
    SetFloatProp(panel, L"Width", rootWidth);
    SetFloatProp(panel, L"Height", rootHeight);
    XuiVec3 panelPos = { 0.0f, 0.0f, 0.0f };
    g_setPosition(panel, &panelPos);
    g_setBounds(panel, rootWidth, rootHeight);

    const float margin = 4.0f;
    const float gap = 4.0f;
    const float cellWidth = (rootWidth - margin * 2.0f - gap * 3.0f) / 4.0f;
    AddTempBar(panel, L"omni360TempBar", 0.0f, y, rootWidth, headerHeight, 0xff4a5f6b);

    static const LPCWSTR kHeaderIds[4] = { L"omni360TempH0", L"omni360TempH1", L"omni360TempH2", L"omni360TempH3" };
    static const LPCWSTR kColumnIds[4] = { L"omni360TempV0", L"omni360TempV1", L"omni360TempV2", L"omni360TempV3" };
    WCHAR infoText[224];
    FormatHomeInfoText(infoText, sizeof(infoText) / sizeof(infoText[0]), titleId, tuValue);
    if (infoY >= rowsEnd)
        AddTempCell(panel, L"omni360GuideInfo", infoText, margin, infoY, rootWidth - margin * 2.0f, infoHeight, 9.5f,
                    0xff2a2a2a);
    for (int i = 0; i < 4; ++i)
    {
        g_tempValues[i] = NULL;
        WCHAR value[32];
        FormatTempValue(value, sizeof(value) / sizeof(value[0]), temps[i]);
        const float x = margin + (float)i * (cellWidth + gap);
        AddTempCell(panel, kHeaderIds[i], g_guideLabels[i], x, y - 2.0f, cellWidth, headerHeight, 9.0f, 0xffffffff);
        AddTempCell(panel, kColumnIds[i], value, x, y + headerHeight, cellWidth, valueHeight, 11.0f, 0xff2a2a2a);
    }

    const HRESULT addHr = g_addChild(scene, panel);
    if (FAILED(addHr))
    {
        GuideLog("temperatures: adding panel -> %08lX", (unsigned long)addHr);
        g_destroyObject(panel);
        return;
    }

    XuiMessageBlock init;
    memset(&init, 0, sizeof(init));
    init.cbSize = sizeof(init);
    init.dwMessage = XM_INIT;
    g_sendMessage(panel, &init);

    g_tempPanel = panel;
    for (int i = 0; i < 4; ++i)
    {
        g_tempShown[i] = temps[i];
        PVOID valueObj = NULL;
        if (SUCCEEDED(g_childById(panel, kColumnIds[i], &valueObj)) && valueObj != NULL)
            g_tempValues[i] = valueObj;
    }
    g_infoValue = NULL;
    PVOID infoObj = NULL;
    if (SUCCEEDED(g_childById(panel, L"omni360GuideInfo", &infoObj)) && infoObj != NULL)
        g_infoValue = infoObj;
    g_infoShown = ((unsigned __int64)titleId << 32) | tuValue;
    const HRESULT timerHr = g_setTimer(panel, XM_OMNI360_TEMPS, 1000);
    if (FAILED(timerHr))
        GuideLog("temperatures: XuiSetTimer -> %08lX", (unsigned long)timerHr);
}

// ---------------------------------------------------------------------------
// Step 3b: the button's new name, and what pressing it calls
// ---------------------------------------------------------------------------

#define XM_SET_SOURCE_TEXT 2016

static void SetControlText(PVOID obj, LPCWSTR text)
{
    XuiMessageBlock message;
    XuiSourceText data;
    memset(&message, 0, sizeof(message));
    memset(&data, 0, sizeof(data));
    message.cbSize = sizeof(message);
    message.dwMessage = XM_SET_SOURCE_TEXT;
    message.cbData = sizeof(data);
    message.pvData = &data;
    data.szText = text;
    const HRESULT result = g_sendMessage(g_getOuter(obj), &message);
    GuideLog("  relabelled: %08lX", (unsigned long)result);
}

// Pressing "Omni360 Home" (and Yes) has the Guide call XAM's
// XamLoaderRebootToDash (2105) - the stock Xbox Home, which DashLaunch turns
// into its Default=. Instead, Omni360 is launched by its own path, from
// wherever it was when it loaded this plugin. Without that path, or if the
// button wasn't relabelled, the call goes on to XAM as it was.
//
// Pass-through calls forward all eight argument registers (r3-r10):
// forwarding four broke the Guide's disc messages, which take more
// ("Unrecognized Disc", 2026-11-25).
typedef DWORD (*Pass8Fn)(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h);
// With its folder as the mount, as Omni360 starts a disc: XamLoaderLaunchTitle
// with the path alone ended at the stock dashboard (2026-11-25).
typedef LONG (*XamLoaderLaunchTitleExFn)(LPCSTR path, LPCSTR mountPath, LPCSTR commandLine, DWORD flags);

#define XAM_LOADER_REBOOT_TO_DASH  2105
#define XAM_LOADER_LAUNCH_TITLE_EX 421
#define XAM_GET_CURRENT_TITLE_ID   463
#define OMNI360_TITLE_ID           0xFFFF0360
#define XAM_LOADER_LAUNCH_TITLE    420

// Beside the plugin (LOG_MOUNT), written by Omni360 - Launch.cpp's names.
#define AVATAR_RETURN_FILE LOG_MOUNT "\\AvatarReturn"
#define NO_GUIDE_FILE      LOG_MOUNT "\\Omni360Guide.noguide"
#define AVATAR_EDITOR_NAME "AvatarEditor.xex"

static Pass8Fn g_realRebootToDash = NULL;
static XamLoaderLaunchTitleExFn g_launchTitle = NULL;
static char g_omni360Path[MAX_PATH] = "";
static char g_omni360Folder[MAX_PATH] = "";
static volatile LONG g_relabelled = 0;

// The call's argument is the dashboard's launch data (XDASHLAUNCHDATA). Only
// a plain trip Home - no data, or XDASHLAUNCHDATA_COMMAND_DEFAULT - is Omni360
// Home's. The Guide asks the dashboard for its own pages the same way: System
// Settings (issue #85), Memory, Family Settings, the network troubleshooter.
// Those go on to XAM, so they open where they always did.
static DWORD DashCommand(DWORD launchData)
{
    if (launchData == 0 || !MmIsAddressValid((PVOID)launchData) ||
        !MmIsAddressValid((PVOID)(launchData + sizeof(XDASHLAUNCHDATA) - 1)))
        return XDASHLAUNCHDATA_COMMAND_DEFAULT;
    return ((const XDASHLAUNCHDATA *)launchData)->dwCommand;
}

static DWORD RebootToDashHook(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h)
{
    const DWORD command = DashCommand(a);
    if (command != XDASHLAUNCHDATA_COMMAND_DEFAULT)
    {
        GuideLog("XamLoaderRebootToDash(%08lX) passed on: the dashboard's page %lu, not Home", a,
                 (unsigned long)command);
        return g_realRebootToDash(a, b, c, d, e, f, g, h);
    }
    if (g_omni360Path[0] != '\0' && g_launchTitle != NULL && g_relabelled != 0)
    {
        GuideLog("Omni360 Home: launching %s from %s (rather than XamLoaderRebootToDash(%08lX))", g_omni360Path,
                 g_omni360Folder, a);
        const LONG status = g_launchTitle(g_omni360Path, g_omni360Folder, NULL, 0);
        GuideLog("  XamLoaderLaunchTitleEx: %08lX", (unsigned long)status);
        return 0;
    }
    GuideLog("XamLoaderRebootToDash(%08lX) passed on: %s", a,
             g_omni360Path[0] == '\0' ? "Omni360's path isn't known" : "the button wasn't relabelled");
    return g_realRebootToDash(a, b, c, d, e, f, g, h);
}

// Omni360's own path, from the title running as this plugin loads - which
// is Omni360, as only it loads this. Checked by title ID all the same.
static void NoteOmni360Path(HANDLE xam)
{
    GetTitleIdFn titleId = (GetTitleIdFn)XamExport(xam, XAM_GET_CURRENT_TITLE_ID);
    const DWORD id = titleId != NULL ? titleId() : 0;
    const PLDR_DATA_TABLE_ENTRY title = (XexExecutableModuleHandle != NULL) ? *XexExecutableModuleHandle : NULL;
    // It goes by another ID once it's running, for plugins that sign consoles
    // in to Xbox Live: XeXMenu's, which one may turn into the dashboard's.
    // GoByKnownTitleId in Launch.cpp.
    const bool omni360 = id == OMNI360_TITLE_ID || id == 0xFFFF0055 || id == 0xFFFE07D1;
    if (!omni360 || title == NULL || title->FullDllName.Buffer == NULL)
    {
        GuideLog("the running title is %08lX, not Omni360: Omni360 Home stays Xbox Home", id);
        return;
    }
    int length = title->FullDllName.Length / sizeof(WCHAR);
    if (length >= MAX_PATH)
        length = MAX_PATH - 1;
    for (int i = 0; i < length; ++i)
        g_omni360Path[i] = (char)title->FullDllName.Buffer[i];
    g_omni360Path[length] = '\0';
    strcpy(g_omni360Folder, g_omni360Path);
    char *slash = strrchr(g_omni360Folder, 92);
    if (slash != NULL)
        *slash = 0;
    if (g_omni360Folder[0] != '\0')
        LinkDrive(OMNI_GAME_MOUNT, g_omni360Folder);
    GuideLog("Omni360 is %s, in %s", g_omni360Path, g_omni360Folder);
}

static HRESULT SceneCreateHook(LPCWSTR basePath, LPCWSTR scenePath, void *initData, PVOID *outScene)
{
    const HRESULT result = g_realSceneCreate(basePath, scenePath, initData, outScene);
    char base[200], scene[200];
    Narrow(basePath, base, sizeof(base));
    Narrow(scenePath, scene, sizeof(scene));
    const LONG n = InterlockedIncrement(&g_sceneCount);
    GuideLog("scene %ld: \"%s\" from \"%s\" -> %08lX, %p", n, scene, base, (unsigned long)result,
             outScene != NULL ? *outScene : NULL);

    // The Home tab - signed in or out - gets Omni360 Home in place of Xbox
    // Home, once Omni360's path is known (otherwise it'd be a name for a
    // button that does the old thing).
    if (SUCCEEDED(result) && outScene != NULL && *outScene != NULL && g_xuiReady && g_omni360Path[0] != '\0' &&
        strncmp(scene, "HomeTab", 7) == 0)
    {
        PVOID button = NULL;
        if (g_childById != NULL && SUCCEEDED(g_childById(*outScene, L"btnDashboard", &button)) && button != NULL)
        {
            SetControlText(button, L"Omni360 Home");
            InterlockedExchange(&g_relabelled, 1);
        }
        else
            GuideLog("  no btnDashboard on %s", scene);
    }
    if (SUCCEEDED(result) && outScene != NULL && *outScene != NULL)
        AddHomeTemperatures(*outScene, scene);
    return result;
}

// The four instructions of an import stub jumping to target. hud.xex's are
// lis + addi (seen on 17559: 3D60817C 396B4A58 7D6903A6 4E800420), where a
// low half past 0x7FFF is taken as negative and the high half is one more;
// lis + ori is accepted too.
static bool IsStubTo(const DWORD *code, DWORD target)
{
    if (code[2] != 0x7D6903A6 || code[3] != 0x4E800420) // mtctr r11; bctr
        return false;
    const DWORD lo = target & 0xFFFF;
    const DWORD haHigh = ((target + 0x8000) >> 16) & 0xFFFF;
    if (code[0] == (0x3D600000 | haHigh) && code[1] == (0x396B0000 | lo)) // lis r11, ha; addi r11, r11, lo
        return true;
    return code[0] == (0x3D600000 | (target >> 16)) && code[1] == (0x616B0000 | lo); // lis r11, hi; ori
}

// The import slot holding target in hud.xex's header area - the table the
// loader filled in - if exactly one does.
static DWORD *FindImportSlot(DWORD *start, DWORD words, DWORD target)
{
    DWORD *found = NULL;
    for (DWORD i = 0; i < words && i < 0x1000; ++i) // the first 16 KB
    {
        if (start[i] != target)
            continue;
        if (found != NULL)
            return NULL;
        found = start + i;
    }
    return found;
}

// Points hud.xex's import of target at hook: its stub, and its slot in the
// import table if there's exactly one. Only when exactly one stub jumps to
// target - otherwise hud.xex is left as it is, and the log says why.
static bool PatchHudImport(DWORD *start, DWORD words, DWORD target, DWORD hook, const char *name)
{
    DWORD *found = NULL;
    int matches = 0;
    for (DWORD i = 0; i + 4 <= words; ++i)
    {
        if (IsStubTo(start + i, target))
        {
            if (found == NULL)
                found = start + i;
            matches++;
        }
    }
    if (matches != 1)
    {
        GuideLog("%s: %d stubs in hud.xex jump to it, not 1 - left alone", name, matches);
        return false;
    }

    DWORD *slot = FindImportSlot(start, words, target);
    // Nothing is in the stub while this runs (the Guide isn't open). As
    // lis + ori, which takes the high half as it is; the low half first,
    // then the high, then out of the data cache.
    found[1] = 0x616B0000 | (hook & 0xFFFF);
    found[0] = 0x3D600000 | (hook >> 16);
    __dcbst(0, found);
    __sync();
    __isync();
    if (slot != NULL)
    {
        *slot = hook;
        __dcbst(0, slot);
        __sync();
    }
    GuideLog("%s: stub at %p now jumps to %08lX (import slot %p%s)", name, found, hook, slot,
             slot != NULL ? "" : " not found, left");
    return true;
}

static void HookGuide()
{
    HANDLE nova = NULL;
    if (XexGetModuleHandle("Nova.xex", &nova) >= 0 && nova != NULL)
    {
        GuideLog("Aurora's Nova.xex is loaded: leaving the Guide to it");
        return;
    }

    HANDLE xam = NULL, hud = NULL;
    PVOID real = NULL;
    if (XexGetModuleHandle("xam.xex", &xam) < 0 || xam == NULL ||
        XexGetProcedureAddress(xam, XAM_XUI_SCENE_CREATE, &real) < 0 || real == NULL)
    {
        GuideLog("couldn't find XAM's XuiSceneCreate (%d)", XAM_XUI_SCENE_CREATE);
        return;
    }
    if (!LoadXuiFunctions(xam))
        GuideLog("some of XAM's XUI exports are missing: scenes logged by name only");
    if (XexGetModuleHandle("hud.xex", &hud) < 0 || hud == NULL)
    {
        GuideLog("hud.xex isn't loaded");
        return;
    }

    const PLDR_DATA_TABLE_ENTRY entry = (PLDR_DATA_TABLE_ENTRY)hud;
    DWORD *start = (DWORD *)entry->ImageBase;
    const DWORD words = entry->SizeOfFullImage / 4;
    GuideLog("XuiSceneCreate is at %08lX; hud.xex at %p, %lu bytes", (DWORD)real, start,
             (unsigned long)entry->SizeOfFullImage);

    g_launchTitle = (XamLoaderLaunchTitleExFn)XamExport(xam, XAM_LOADER_LAUNCH_TITLE_EX);
    PVOID reboot = XamExport(xam, XAM_LOADER_REBOOT_TO_DASH);
    if (g_omni360Path[0] == '\0' || g_launchTitle == NULL || reboot == NULL)
    {
        GuideLog("nothing to do: Omni360's path %s, XamLoaderLaunchTitle %p, XamLoaderRebootToDash %p",
                 g_omni360Path[0] != '\0' ? "known" : "unknown", g_launchTitle, reboot);
        return;
    }

    // The redirect first, then the relabel: a button saying Omni360 Home
    // only once pressing it goes there.
    g_realRebootToDash = (Pass8Fn)reboot;
    if (!PatchHudImport(start, words, (DWORD)reboot, (DWORD)RebootToDashHook, "XamLoaderRebootToDash"))
        return;
    g_realSceneCreate = (XuiSceneCreateFn)real;
    PatchHudImport(start, words, (DWORD)real, (DWORD)SceneCreateHook, "XuiSceneCreate");
    GuideLog("ready: open the Guide");
}

// ---------------------------------------------------------------------------
// The Avatar Editor, back to Omni360
// ---------------------------------------------------------------------------

static Pass8Fn g_realLaunchTitle = NULL;   // XamLoaderLaunchTitle(path, flags)
static Pass8Fn g_realLaunchTitleEx = NULL; // XamLoaderLaunchTitleEx(path, mount, commandLine, flags)
static Pass8Fn g_realRebootToDashEditor = NULL;

static bool FileThere(const char *path)
{
    return GetFileAttributesA(path) != (DWORD)-1;
}

// Whether a launch the editor asked for is the stock dashboard's.
static bool IsDashPath(DWORD pathArg)
{
    const char *path = (const char *)pathArg;
    if (path == NULL)
        return false;
    const size_t n = strlen(path);
    return n >= 8 && _stricmp(path + n - 8, "dash.xex") == 0;
}

// Omni360 in place of the dashboard, if Omni360 opened the editor; the
// marker goes either way, so it's one trip back. True if it launched.
static bool ReturnToOmni360(const char *what)
{
    if (!FileThere(AVATAR_RETURN_FILE))
    {
        GuideLog("Avatar Editor: %s - not opened from Omni360, passed on", what);
        return false;
    }
    DeleteFileA(AVATAR_RETURN_FILE);
    if (g_omni360Path[0] == '\0' || g_launchTitle == NULL)
    {
        GuideLog("Avatar Editor: %s - Omni360's path isn't known, passed on", what);
        return false;
    }
    GuideLog("Avatar Editor: %s - launching %s instead", what, g_omni360Path);
    const LONG status = g_launchTitle(g_omni360Path, g_omni360Folder, NULL, 0);
    GuideLog("  XamLoaderLaunchTitleEx: %08lX", (unsigned long)status);
    return true;
}

static DWORD EditorLaunchTitleHook(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h)
{
    if (IsDashPath(a) && ReturnToOmni360("XamLoaderLaunchTitle(dash)"))
        return 0;
    return g_realLaunchTitle(a, b, c, d, e, f, g, h);
}

static DWORD EditorLaunchTitleExHook(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h)
{
    if (IsDashPath(a) && ReturnToOmni360("XamLoaderLaunchTitleEx(dash)"))
        return 0;
    return g_realLaunchTitleEx(a, b, c, d, e, f, g, h);
}

static DWORD EditorRebootToDashHook(DWORD a, DWORD b, DWORD c, DWORD d, DWORD e, DWORD f, DWORD g, DWORD h)
{
    if (ReturnToOmni360("XamLoaderRebootToDash"))
        return 0;
    return g_realRebootToDashEditor(a, b, c, d, e, f, g, h);
}

// The editor's stubs for target pointed at hook, as the Guide's are -
// exactly one, or left alone. True once done or found not there to do.
static bool PatchEditorImport(DWORD *start, DWORD words, DWORD target, DWORD hook, const char *name)
{
    DWORD *found = NULL;
    int matches = 0;
    for (DWORD i = 0; i + 4 <= words; ++i)
        if (IsStubTo(start + i, target))
        {
            if (found == NULL)
                found = start + i;
            matches++;
        }
    if (matches != 1)
    {
        GuideLog("Avatar Editor: %d stubs jump to %s - left alone", matches, name);
        return matches == 0;
    }
    found[1] = 0x616B0000 | (hook & 0xFFFF);
    found[0] = 0x3D600000 | (hook >> 16);
    __dcbst(0, found);
    __sync();
    __isync();
    GuideLog("Avatar Editor: %s's stub at %p now jumps here", name, found);
    return true;
}

// Each time the editor is loaded (a new image each time it's opened): its
// dashboard launches pointed here, once it's had a moment to be set up.
static void WatchAvatarEditor(HANDLE xam)
{
    static PVOID patchedBase = NULL;
    HANDLE editor = NULL;
    if (XexGetModuleHandle(AVATAR_EDITOR_NAME, &editor) < 0 || editor == NULL)
    {
        patchedBase = NULL;
        return;
    }
    const PLDR_DATA_TABLE_ENTRY entry = (PLDR_DATA_TABLE_ENTRY)editor;
    if (entry->ImageBase == patchedBase)
        return;
    Sleep(2000); // its imports filled in before they're looked for
    patchedBase = entry->ImageBase;
    DWORD *start = (DWORD *)entry->ImageBase;
    const DWORD words = entry->SizeOfFullImage / 4;
    GuideLog("Avatar Editor loaded at %p, %lu bytes%s", start, (unsigned long)entry->SizeOfFullImage,
             FileThere(AVATAR_RETURN_FILE) ? ", opened from Omni360" : "");
    g_realLaunchTitle = (Pass8Fn)XamExport(xam, XAM_LOADER_LAUNCH_TITLE);
    g_realLaunchTitleEx = (Pass8Fn)XamExport(xam, XAM_LOADER_LAUNCH_TITLE_EX);
    g_realRebootToDashEditor = (Pass8Fn)XamExport(xam, XAM_LOADER_REBOOT_TO_DASH);
    if (g_realLaunchTitle != NULL)
        PatchEditorImport(start, words, (DWORD)g_realLaunchTitle, (DWORD)EditorLaunchTitleHook,
                          "XamLoaderLaunchTitle");
    if (g_realLaunchTitleEx != NULL)
        PatchEditorImport(start, words, (DWORD)g_realLaunchTitleEx, (DWORD)EditorLaunchTitleExHook,
                          "XamLoaderLaunchTitleEx");
    if (g_realRebootToDashEditor != NULL)
        PatchEditorImport(start, words, (DWORD)g_realRebootToDashEditor, (DWORD)EditorRebootToDashHook,
                          "XamLoaderRebootToDash");
}

// ---------------------------------------------------------------------------
// Time played in each game (issue #119)
// ---------------------------------------------------------------------------
//
// Every half second, which title is running; while it's a game, its time is
// added up by the tick count - so a clock set mid-game doesn't count - and
// saved once a minute and as it ends. Turning the console off loses at most
// that last minute. PlayTime.txt beside the plugin, one line a title:
// title ID, seconds, times started, and when it was last played (a FILETIME,
// UTC) - Omni360 only reads it. An Original Xbox game is counted as itself,
// not as the emulator.

#define PLAYTIME_FILE  LOG_MOUNT "\\PlayTime.txt"
#define PLAYTIME_NEW   LOG_MOUNT "\\PlayTime.new"
#define PLAYTIME_MAX   1024
#define PLAYTIME_SAVE_MS 60000
#define XAM_LOADER_GET_DVD_TRAY_STATE 426
#define XBOX1_EMULATOR_TITLE 0xFFFE07D2
#define XNA_LAUNCHER_TITLE   0x584E07D2 // every indie game runs as this
#define PLAYTIME_INDIE       LOG_MOUNT "\\PlayTimeIndie.txt" // Launch.cpp's: the indie game Omni360 started

struct PlayRecord
{
    DWORD titleId;
    DWORD seconds;
    DWORD starts;
    DWORD lastHigh, lastLow; // FILETIME
};

static PlayRecord g_play[PLAYTIME_MAX];
static int g_playCount = 0;
static DWORD g_playTitle = 0;  // the game being counted, or 0
static DWORD g_playRunning = 0; // the title running as it was last looked at
static DWORD g_playIndie = 0;  // the indie game the XNA launcher is running, by Omni360's key
static DWORD g_playMark = 0;   // tick count its time is counted to
static DWORD g_playSaved = 0;  // tick count it was last saved
static DWORD g_playChecked = 0; // tick count the setting was last read
static DWORD g_playSessionSeconds = 0; // seconds counted since the current game started
static bool g_playOn = true;
static bool g_playLoaded = false;
// Shared by PlayTick, the power-command playtime flush and the telemetry
// snapshot, so a half-updated title or total is never read.
static CRITICAL_SECTION g_playLock;

typedef DWORD (*Xbox1TitleIdFn)(DWORD, DWORD);
static GetTitleIdFn g_currentTitleId = NULL;
static Xbox1TitleIdFn g_xbox1TitleId = NULL;

// The Original Xbox game the emulator is running. XAM doesn't export the
// function that says, but it sits 24 bytes before XamLoaderGetDvdTrayState,
// which it does - and it's only called if its first instructions are the
// ones expected (lis r11; mr r5, r4; mr r4, r3). Found by Byrom, used in
// Derf's GameplayTimeTracker (CC0).
static void FindXbox1TitleId(HANDLE xam)
{
    const DWORD tray = (DWORD)XamExport(xam, XAM_LOADER_GET_DVD_TRAY_STATE);
    if (tray == 0)
        return;
    const DWORD *code = (const DWORD *)(tray - 24);
    if ((code[0] >> 16) == 0x3D60 && code[1] == 0x7C852378 && code[2] == 0x7C641B78)
        g_xbox1TitleId = (Xbox1TitleIdFn)(tray - 24);
    else
        GuideLog("time played: the Original Xbox title ID isn't where it was expected - its games count as the emulator");
}

// The title to count time for: 0 for the dashboards, Omni360 and the
// console's own apps.
static DWORD PlayingTitle()
{
    DWORD id = g_currentTitleId != NULL ? g_currentTitleId() : 0;
    if (id == XBOX1_EMULATOR_TITLE && g_xbox1TitleId != NULL)
    {
        const DWORD game = g_xbox1TitleId(0, 0);
        if (game != 0)
            return game;
    }
    if (id == XBOX1_EMULATOR_TITLE)
        return id;
    if (id == 0 || id == OMNI360_TITLE_ID || (id & 0xFFFF0000) == 0xFFFE0000 || // the console's own
        id == 0xF5D10000 || // Aurora and FSD
        id == 0xFFFF0055 || // XeXMenu, and Omni360 once it runs (NoteOmni360Path)
        id == 0xFFFF011D)   // DashLaunch
        return 0;
    return id;
}

static PlayRecord *PlayRecordFor(DWORD titleId)
{
    for (int i = 0; i < g_playCount; ++i)
        if (g_play[i].titleId == titleId)
            return &g_play[i];
    if (g_playCount >= PLAYTIME_MAX)
        return NULL;
    PlayRecord &r = g_play[g_playCount++];
    memset(&r, 0, sizeof(r));
    r.titleId = titleId;
    return &r;
}

static void LoadPlayTime()
{
    g_playLoaded = true;
    FILE *f = fopen(PLAYTIME_FILE, "rb");
    if (f == NULL)
        f = fopen(PLAYTIME_NEW, "rb"); // saved, but not yet in place
    if (f == NULL)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f) != NULL && g_playCount < PLAYTIME_MAX)
    {
        PlayRecord r;
        memset(&r, 0, sizeof(r));
        if (line[0] == '#' ||
            sscanf(line, "%lx %lu %lu %8lx%8lx", &r.titleId, &r.seconds, &r.starts, &r.lastHigh, &r.lastLow) < 3 ||
            r.titleId == 0)
            continue;
        g_play[g_playCount++] = r;
    }
    fclose(f);
    GuideLog("time played: %d games so far", g_playCount);
}

// Written whole to PlayTime.new, then put in place: a reader never sees half.
static void SavePlayTime()
{
    FILE *f = fopen(PLAYTIME_NEW, "wb");
    if (f == NULL)
    {
        GuideLog("time played: couldn't write %s", PLAYTIME_NEW);
        return;
    }
    fputs("# Omni360 - time played in each game, kept by Omni360Guide.xex\n"
          "# title ID, seconds, times started, last played (FILETIME, UTC)\n", f);
    for (int i = 0; i < g_playCount; ++i)
        fprintf(f, "%08lX %lu %lu %08lX%08lX\n", g_play[i].titleId, g_play[i].seconds, g_play[i].starts,
                g_play[i].lastHigh, g_play[i].lastLow);
    const bool ok = fflush(f) == 0;
    fclose(f);
    if (!ok)
        return;
    DeleteFileA(PLAYTIME_FILE);
    if (!MoveFileA(PLAYTIME_NEW, PLAYTIME_FILE))
        GuideLog("time played: couldn't rename %s", PLAYTIME_NEW);
}

// The time since the mark to the game being counted, in whole seconds - the
// rest stays for next time.
static void CreditPlayTime(DWORD now)
{
    if (g_playTitle == 0)
        return;
    const DWORD seconds = (now - g_playMark) / 1000;
    g_playMark += seconds * 1000;
    PlayRecord *r = PlayRecordFor(g_playTitle);
    if (r == NULL)
        return;
    r->seconds += seconds;
    g_playSessionSeconds += seconds;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    r->lastHigh = ft.dwHighDateTime;
    r->lastLow = ft.dwLowDateTime;
}

static bool PlayTimeWanted()
{
    char value[16];
    if (!ReadSettingsValue("play-time: ", value, sizeof(value)))
        return true;
    return _stricmp(value, "off") != 0;
}

static void PlayTick()
{
    EnterCriticalSection(&g_playLock);
    const DWORD now = GetTickCount();
    if (!g_playLoaded)
    {
        LoadPlayTime();
        g_playOn = PlayTimeWanted();
        g_playChecked = now;
    }
    // The setting, now and then - and only outside a game, as that's where
    // it's changed.
    if (g_playTitle == 0 && now - g_playChecked >= 10000)
    {
        g_playOn = PlayTimeWanted();
        g_playChecked = now;
    }
    DWORD title = g_playOn ? PlayingTitle() : 0;
    // An indie game, as the XNA launcher: the one Omni360 said it started,
    // read once as it starts - else the launcher itself.
    if (title == XNA_LAUNCHER_TITLE)
    {
        if (g_playRunning != XNA_LAUNCHER_TITLE)
        {
            g_playIndie = 0;
            FILE *f = fopen(PLAYTIME_INDIE, "rb");
            if (f != NULL)
            {
                unsigned long key = 0;
                if (fscanf(f, "%lx", &key) == 1)
                    g_playIndie = key;
                fclose(f);
                DeleteFileA(PLAYTIME_INDIE);
            }
        }
        g_playRunning = title;
        if (g_playIndie != 0)
            title = g_playIndie;
    }
    else
        g_playRunning = title;
    if (title != g_playTitle)
    {
        CreditPlayTime(now);
        if (g_playTitle != 0)
            GuideLog("time played: %08lX ended", g_playTitle);
        g_playTitle = title;
        g_playSessionSeconds = 0;
        g_playMark = now;
        if (title != 0)
        {
            PlayRecord *r = PlayRecordFor(title);
            if (r != NULL)
                r->starts++;
            CreditPlayTime(now); // its last played: now
            GuideLog("time played: %08lX started", title);
        }
        SavePlayTime();
        g_playSaved = now;
    }
    else if (title != 0 && now - g_playSaved >= PLAYTIME_SAVE_MS)
    {
        CreditPlayTime(now);
        SavePlayTime();
        g_playSaved = now;
    }
    LeaveCriticalSection(&g_playLock);
}

// ---------------------------------------------------------------------------
// Live telemetry, queued power commands and the helper (OmniDash)
// ---------------------------------------------------------------------------
//
// Opt-in through "guide-live: yes". A thread of its own polls the paired PC
// helper over HTTP every couple of seconds; the helper is never listened to
// from here. The reply can carry one already-confirmed restart or poweroff
// command. Both work in a game and on the dashboard; a running game's time is
// saved first. It uses the same kernel-first shutdown as NightMode.cpp, with
// the SMC power command as the fallback.

#define GUIDE_LIVE_POLL_MS       2000
#define GUIDE_LIVE_RETRY_MS      10000 // between polls once a few have failed: the PC is off, or not ours
#define GUIDE_LIVE_FEW_FAILURES  5
#define GUIDE_LIVE_WAIT_MS       2000
#define GUIDE_LIVE_RESPONSE_MAX  1024
#define GUIDE_POWER_SMC          0x82
#define GUIDE_POWER_OFF          0x01
#define GUIDE_POWER_REBOOT       0x04
#define GUIDE_POWER_REBOOT_ARG   0x30
#define XBOX_SO_BYPASS_SECURITY  0x5801

struct GuideLivePlay
{
    DWORD titleId;
    DWORD sessionSeconds;
    DWORD totalSeconds;
    DWORD starts;
    bool playtime;
};

struct GuideLiveSnapshot
{
    GuideLivePlay play;
    int temps[4];
};

static PlayRecord *FindPlayRecord(DWORD titleId)
{
    for (int i = 0; i < g_playCount; ++i)
        if (g_play[i].titleId == titleId)
            return &g_play[i];
    return NULL;
}

// The title comes from PlayingTitle(), not only from the playtime counter, so
// power controls also know a game is running when play-time is off. Playtime
// fields are filled only when counting is on, a game is running, and PlayTick
// has caught up with that game.
static GuideLivePlay SnapshotLivePlay(DWORD runningTitle)
{
    GuideLivePlay out;
    memset(&out, 0, sizeof(out));
    out.titleId = runningTitle;

    EnterCriticalSection(&g_playLock);
    if (runningTitle == XNA_LAUNCHER_TITLE && g_playOn && g_playTitle != 0)
        out.titleId = g_playTitle;
    const bool inGame = runningTitle != 0;
    const bool counting = g_playLoaded && g_playOn && inGame && g_playTitle != 0 && g_playTitle == out.titleId;
    if (counting)
    {
        const DWORD now = GetTickCount();
        const DWORD extra = (now - g_playMark) / 1000;
        const PlayRecord *r = FindPlayRecord(out.titleId);
        out.playtime = true;
        out.sessionSeconds = g_playSessionSeconds + extra;
        out.totalSeconds = (r != NULL ? r->seconds : 0) + extra;
        out.starts = r != NULL ? r->starts : 0;
    }
    LeaveCriticalSection(&g_playLock);
    return out;
}

static GuideLiveSnapshot TakeLiveSnapshot()
{
    GuideLiveSnapshot snap;
    memset(&snap, 0, sizeof(snap));
    const DWORD title = PlayingTitle();
    snap.play = SnapshotLivePlay(title);
    ReadGuideTemps(snap.temps);
    return snap;
}

static bool GuideHelperBase(const char *base, char *host, size_t hostSize, unsigned short *port)
{
    if (base == NULL || _strnicmp(base, "http://", 7) != 0)
        return false;
    const char *p = base + 7;
    const char *colon = strchr(p, ':');
    if (colon == NULL || colon == p)
        return false;
    const size_t hostLen = (size_t)(colon - p);
    if (hostLen >= hostSize || hostLen > 15)
        return false;
    for (size_t i = 0; i < hostLen; ++i)
        if ((p[i] < '0' || p[i] > '9') && p[i] != '.')
            return false;
    memcpy(host, p, hostLen);
    host[hostLen] = '\0';
    if (NetDll_inet_addr(host) == INADDR_NONE)
        return false;
    const char *digits = colon + 1;
    if (*digits == '\0')
        return false;
    unsigned long value = 0;
    for (const char *d = digits; *d != '\0'; ++d)
    {
        if (*d < '0' || *d > '9')
            return false;
        value = value * 10 + (unsigned long)(*d - '0');
        if (value > 65535)
            return false;
    }
    if (value == 0)
        return false;
    *port = (unsigned short)value;
    return true;
}

static bool GuideTokenValid(const char *token)
{
    const size_t len = token != NULL ? strlen(token) : 0;
    if (len == 0 || len > 63)
        return false;
    for (size_t i = 0; i < len; ++i)
    {
        const char c = token[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    }
    return true;
}

static int GuideBuildLiveRequest(char *req, size_t reqSize, const char *host, unsigned short port,
                                 const char *token, const GuideLiveSnapshot &snap)
{
    char query[384];
    int q;
    if (snap.play.playtime)
        q = _snprintf(query, sizeof(query) - 1,
                      "/api/guide/live?t=%s&title_id=%08lX&session=%lu&total=%lu&starts=%lu"
                      "&temp_cpu=%d&temp_gpu=%d&temp_mem=%d&temp_case=%d&pwv=2",
                      token, (unsigned long)snap.play.titleId, (unsigned long)snap.play.sessionSeconds,
                      (unsigned long)snap.play.totalSeconds, (unsigned long)snap.play.starts,
                      snap.temps[0], snap.temps[1], snap.temps[2], snap.temps[3]);
    else
        q = _snprintf(query, sizeof(query) - 1,
                      "/api/guide/live?t=%s&title_id=%08lX&temp_cpu=%d&temp_gpu=%d&temp_mem=%d&temp_case=%d&pwv=2",
                      token, (unsigned long)snap.play.titleId,
                      snap.temps[0], snap.temps[1], snap.temps[2], snap.temps[3]);
    if (q < 0 || q >= (int)sizeof(query))
        return -1;
    query[sizeof(query) - 1] = '\0';
    const int n = _snprintf(req, reqSize - 1,
                            "GET %s HTTP/1.0\r\nHost: %s:%u\r\nConnection: close\r\n\r\n",
                            query, host, (unsigned)port);
    if (n < 0 || n >= (int)reqSize)
        return -1;
    req[reqSize - 1] = '\0';
    return n;
}

// Sends one request and reads the small reply. The helper closes the
// connection after replying, so wait for that EOF (bounded by time and size).
static bool GuideHttpExchange(const char *host, unsigned short port, const char *request, int requestLen,
                              char *reply, size_t replySize)
{
    if (replySize < 2)
        return false;
    reply[0] = '\0';
    SOCKET sock = NetDll_socket((XNCALLER_TYPE)XNCALLER_SYSAPP, AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET)
        return false;

    BOOL bypass = TRUE;
    NetDll_setsockopt((XNCALLER_TYPE)XNCALLER_SYSAPP, sock, SOL_SOCKET, XBOX_SO_BYPASS_SECURITY,
                      (PCSTR)&bypass, sizeof(bypass));

    SOCKADDR_IN target;
    memset(&target, 0, sizeof(target));
    target.sin_family = AF_INET;
    target.sin_port = htons(port);
    target.sin_addr.s_addr = NetDll_inet_addr(host);
    if (NetDll_connect((XNCALLER_TYPE)XNCALLER_SYSAPP, sock, (SOCKADDR *)&target, sizeof(target)) == SOCKET_ERROR)
    {
        NetDll_closesocket((XNCALLER_TYPE)XNCALLER_SYSAPP, sock);
        return false;
    }

    int sent = 0;
    while (sent < requestLen)
    {
        const int n = NetDll_send((XNCALLER_TYPE)XNCALLER_SYSAPP, sock, request + sent, requestLen - sent, 0);
        if (n <= 0)
        {
            NetDll_closesocket((XNCALLER_TYPE)XNCALLER_SYSAPP, sock);
            return false;
        }
        sent += n;
    }

    size_t used = 0;
    const DWORD start = GetTickCount();
    bool ok = false;
    for (;;)
    {
        if (GetTickCount() - start >= GUIDE_LIVE_WAIT_MS)
            break;
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(sock, &readable);
        timeval wait = { 0, 200000 }; // 200 ms, so the deadline is checked
        const int ready = NetDll_select((XNCALLER_TYPE)XNCALLER_SYSAPP, 0, &readable, NULL, NULL, &wait);
        if (ready == SOCKET_ERROR)
            break;
        if (ready == 0)
            continue;
        if (used + 1 >= replySize)
            break;
        const int n = NetDll_recv((XNCALLER_TYPE)XNCALLER_SYSAPP, sock, reply + used, (int)(replySize - 1 - used), 0);
        if (n <= 0)
        {
            ok = used > 0;
            break;
        }
        used += (size_t)n;
        reply[used] = '\0';
    }
    NetDll_closesocket((XNCALLER_TYPE)XNCALLER_SYSAPP, sock);
    reply[used] = '\0';
    return ok;
}

// A quoted string after "key": in the helper's small JSON reply. The helper
// only emits plain hex ids and restart/poweroff actions, so escapes are refused.
static bool GuideJsonString(const char *json, const char *key, char *out, size_t outSize)
{
    if (outSize == 0)
        return false;
    out[0] = '\0';
    char needle[32];
    const int n = _snprintf(needle, sizeof(needle) - 1, "\"%s\"", key);
    if (n < 0 || n >= (int)sizeof(needle))
        return false;
    needle[sizeof(needle) - 1] = '\0';
    const char *p = strstr(json, needle);
    if (p == NULL)
        return false;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    if (*p != ':')
        return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    if (*p != '"')
        return false;
    ++p;
    size_t len = 0;
    while (*p != '\0' && *p != '"')
    {
        if (*p == '\\' || (unsigned char)*p < 0x20 || len + 1 >= outSize)
            return false;
        out[len++] = *p++;
    }
    if (*p != '"')
        return false;
    out[len] = '\0';
    return true;
}

static void GuideSmcPower(unsigned char command, unsigned char arg, const char *what)
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = GUIDE_POWER_SMC;
    request[1] = command;
    request[2] = arg;
    GuideLog("power: asking the SMC to %s instead", what);
    EnterCriticalSection(&g_smcLock);
    HalSendSMCMessage(request, reply);
    LeaveCriticalSection(&g_smcLock);
    Sleep(3000);
    GuideLog("power: still running - the SMC didn't take it either");
}

static void FlushPlayTimeForPower()
{
    EnterCriticalSection(&g_playLock);
    if (g_playLoaded && g_playOn && g_playTitle != 0)
    {
        CreditPlayTime(GetTickCount());
        SavePlayTime();
    }
    LeaveCriticalSection(&g_playLock);
}

static void GuideRunPowerCommand(const char *action, const char *id)
{
    const bool restart = _stricmp(action, "restart") == 0;
    if (!restart && _stricmp(action, "poweroff") != 0)
    {
        GuideLog("live: unknown power command ignored");
        return;
    }
    // Allowed both in a game and on the dashboard (title 0). Polls send pwv=2
    // so the helper knows this build accepts dashboard power commands.
    const DWORD title = PlayingTitle();
    if (title == 0)
        GuideLog("live: %s requested (%s) on the dashboard", action, id);
    else
        GuideLog("live: %s requested (%s) while %08lX is running", action, id, (unsigned long)title);
    FlushPlayTimeForPower();
    if (restart)
    {
        GuideLog("power: asking the kernel to restart the console");
        HalReturnToFirmware(HalRebootRoutine);
        Sleep(3000);
        GuideLog("power: still running - the kernel didn't take the restart");
        GuideSmcPower(GUIDE_POWER_REBOOT, GUIDE_POWER_REBOOT_ARG, "restart it");
    }
    else
    {
        GuideLog("power: asking the kernel to turn the console off");
        HalReturnToFirmware(HalPowerDownRoutine);
        Sleep(3000);
        GuideLog("power: still running - the kernel didn't take the power-off");
        GuideSmcPower(GUIDE_POWER_OFF, 0, "turn it off");
    }
}

// How the last poll went. The log gets a line when that changes and not for
// every poll: it's a file on the drive, and a game may be running.
enum GuideLiveState
{
    LIVE_NOT_YET,
    LIVE_OK,
    LIVE_NO_HELPER, // no address or token in settings.txt, or not one it can use
    LIVE_TOO_LONG,
    LIVE_NO_ANSWER,
    LIVE_REFUSED // it answered, but not with a 200: an older helper, or no longer paired
};

static GuideLiveState GuidePollOnce(const char *base, const char *token, GuideLiveState was)
{
    char host[16];
    unsigned short port = 0;
    if (!GuideHelperBase(base, host, sizeof(host), &port) || !GuideTokenValid(token))
    {
        if (was != LIVE_NO_HELPER)
            GuideLog("live: helper-url or helper-token is missing or invalid - not polling");
        return LIVE_NO_HELPER;
    }
    const GuideLiveSnapshot snap = TakeLiveSnapshot();
    char request[640];
    const int requestLen = GuideBuildLiveRequest(request, sizeof(request), host, port, token, snap);
    if (requestLen <= 0)
    {
        if (was != LIVE_TOO_LONG)
            GuideLog("live: request too long - not polling");
        return LIVE_TOO_LONG;
    }
    char reply[GUIDE_LIVE_RESPONSE_MAX];
    if (!GuideHttpExchange(host, port, request, requestLen, reply, sizeof(reply)))
    {
        if (was != LIVE_NO_ANSWER)
            GuideLog("live: helper at %s:%u didn't answer", host, (unsigned)port);
        return LIVE_NO_ANSWER;
    }

    int status = 0;
    if (sscanf(reply, "HTTP/%*d.%*d %d", &status) != 1 || status != 200)
    {
        if (was != LIVE_REFUSED)
            GuideLog("live: helper at %s:%u refused the poll (HTTP %d)", host, (unsigned)port, status);
        return LIVE_REFUSED;
    }
    if (was != LIVE_OK)
        GuideLog("live: helper at %s:%u answered", host, (unsigned)port);
    const char *body = strstr(reply, "\r\n\r\n");
    if (body == NULL)
        return LIVE_OK;
    body += 4;
    char action[16];
    char id[32];
    if (!GuideJsonString(body, "action", action, sizeof(action)))
        return LIVE_OK;
    if (!GuideJsonString(body, "id", id, sizeof(id)) || !GuideTokenValid(id))
    {
        GuideLog("live: power command without a valid id ignored");
        return LIVE_OK;
    }
    GuideRunPowerCommand(action, id);
    return LIVE_OK;
}

static void ReadLiveHelper(char *base, size_t baseSize, char *token, size_t tokenSize)
{
    if (!ReadSettingsValue("helper-url: ", base, baseSize))
        base[0] = '\0';
    if (!ReadSettingsValue("helper-token: ", token, tokenSize))
        token[0] = '\0';
}

static DWORD WINAPI GuideLiveWorker(LPVOID);
static volatile LONG g_liveStarted = 0;

static void StartGuideLive(void)
{
    if (InterlockedCompareExchange(&g_liveStarted, 1, 0) != 0)
        return;
    HANDLE live = NULL;
    const DWORD created = ExCreateThread(&live, 0x10000, NULL, NULL, GuideLiveWorker, NULL, 2);
    if (live == NULL)
    {
        InterlockedExchange(&g_liveStarted, 0);
        GuideLog("couldn't start live telemetry thread: %08lX", created);
    }
    else
        CloseHandle(live);
}

static DWORD WINAPI GuideLiveWorker(LPVOID)
{
    XNetStartupParams xnsp;
    memset(&xnsp, 0, sizeof(xnsp));
    xnsp.cfgSizeOfStruct = sizeof(xnsp);
    xnsp.cfgFlags = XNET_STARTUP_BYPASS_SECURITY;
    const int xnet = NetDll_XNetStartup((XNCALLER_TYPE)XNCALLER_SYSAPP, &xnsp);
    if (xnet != 0)
    {
        GuideLog("live: XNetStartup failed: %d", xnet);
        InterlockedExchange(&g_liveStarted, 0);
        return 0;
    }
    WSADATA wsa;
    const int wsaResult = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (wsaResult != 0)
    {
        GuideLog("live: WSAStartup failed: %d", wsaResult);
        NetDll_XNetCleanup((XNCALLER_TYPE)XNCALLER_SYSAPP);
        InterlockedExchange(&g_liveStarted, 0);
        return 0;
    }
    GuideLog("live: polling the helper while guide-live is on");
    char base[64], token[64];
    ReadLiveHelper(base, sizeof(base), token, sizeof(token));
    GuideLiveState state = LIVE_NOT_YET;
    int failures = 0;
    for (;;)
    {
        // Like PlayTick, settings.txt is only read outside a game. The address
        // and token are kept while they work; when they don't, the PC may have
        // been paired since this started, or have moved to another address.
        if (PlayingTitle() == 0)
        {
            if (!GuideLiveOn())
            {
                GuideLog("live: guide-live turned off - stopping");
                break;
            }
            if (failures > 0)
                ReadLiveHelper(base, sizeof(base), token, sizeof(token));
        }
        state = GuidePollOnce(base, token, state);
        if (state == LIVE_OK)
            failures = 0;
        else if (failures < GUIDE_LIVE_FEW_FAILURES)
            ++failures;
        Sleep(failures < GUIDE_LIVE_FEW_FAILURES ? GUIDE_LIVE_POLL_MS : GUIDE_LIVE_RETRY_MS);
    }
    NetDll_WSACleanup((XNCALLER_TYPE)XNCALLER_SYSAPP);
    NetDll_XNetCleanup((XNCALLER_TYPE)XNCALLER_SYSAPP);
    InterlockedExchange(&g_liveStarted, 0);
    return 0;
}

static DWORD WINAPI GuideWorker(LPVOID)
{
    // Out of DllMain, which runs while the loader holds its lock.
    Sleep(500);
    HANDLE xam = NULL;
    if (XexGetModuleHandle("xam.xex", &xam) < 0 || xam == NULL)
    {
        GuideLog("xam.xex isn't loaded");
        return 0;
    }
    NoteOmni360Path(xam);
    g_launchTitle = (XamLoaderLaunchTitleExFn)XamExport(xam, XAM_LOADER_LAUNCH_TITLE_EX);
    g_currentTitleId = (GetTitleIdFn)XamExport(xam, XAM_GET_CURRENT_TITLE_ID);
    FindXbox1TitleId(xam);

    // The Guide, unless Omni360 loaded this without it (for the Avatar Editor
    // or time played) - then once it's asked for (the marker gone). Then the
    // editor, as it comes and goes, and the time played, for as long as the
    // console's on.
    bool guideDone = false;
    DWORD liveChecked = 0;
    for (;;)
    {
        if (!guideDone && !FileThere(NO_GUIDE_FILE))
        {
            HookGuide();
            guideDone = true;
        }
        if (g_liveStarted == 0)
        {
            const DWORD now = GetTickCount();
            // Only read guide-live outside a game, as PlayTick does for its
            // setting. During a game with live off this must not touch the disk.
            if (PlayingTitle() == 0 && (liveChecked == 0 || now - liveChecked >= GUIDE_LIVE_POLL_MS))
            {
                liveChecked = now;
                if (GuideLiveOn())
                    StartGuideLive();
            }
        }
        WatchAvatarEditor(xam);
        PlayTick();
        TitleUpdateTick();
        Sleep(500);
    }
}

BOOL APIENTRY DllMain(HANDLE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;

    InitializeCriticalSection(&g_smcLock);
    InitializeCriticalSection(&g_playLock);

    // The folder this was loaded from, for the log beside it.
    const PLDR_DATA_TABLE_ENTRY entry = (PLDR_DATA_TABLE_ENTRY)module;
    char folder[MAX_PATH] = "";
    if (entry != NULL && entry->FullDllName.Buffer != NULL)
    {
        int length = entry->FullDllName.Length / sizeof(WCHAR);
        if (length >= MAX_PATH)
            length = MAX_PATH - 1;
        for (int i = 0; i < length; ++i)
            folder[i] = (char)entry->FullDllName.Buffer[i];
        folder[length] = '\0';
        char *slash = strrchr(folder, '\\');
        if (slash != NULL)
            *slash = '\0';
    }
    if (folder[0] != '\0')
    {
        LinkDrive(LOG_MOUNT, folder);
        LinkUpdateDrives();
        _snprintf(g_logPath, sizeof(g_logPath) - 1, "%s\\Omni360Guide.log", LOG_MOUNT);
        g_logPath[sizeof(g_logPath) - 1] = '\0';
    }
    GuideLog("loaded from %s", folder);

    HANDLE worker = NULL;
    const DWORD created = ExCreateThread(&worker, 0x10000, NULL, NULL, GuideWorker, NULL, 2);
    if (worker == NULL)
        GuideLog("couldn't start the worker: %08lX", created);
    else
        CloseHandle(worker);

    TrainerMenuStart();
    return TRUE;
}
