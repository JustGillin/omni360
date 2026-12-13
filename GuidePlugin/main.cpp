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
*/

#include <xtl.h>
#include <stdio.h>
#include <stdarg.h>
#include <xkelib.h>

#define XAM_XUI_SCENE_CREATE 855 // 0x357, as xkelib's export tables have it

#define LOG_MOUNT "Omni360Guide:"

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
static void GuideLog(const char *format, ...)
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

struct XuiClassInfo
{
    DWORD cbSize;
    LPCWSTR szClassName;
    LPCWSTR szBaseClassName;
    LPCWSTR szClassDetails;
    BYTE methods[64]; // XUIObjectMethods, not read - room to spare
    const void *pPropDefs;
    DWORD dwPropDefCount;
    BOOL bExtensionClass;
};

#define XM_GET_SOURCE_TEXT 2015

typedef HRESULT (*XuiElementGetFirstChildFn)(PVOID obj, PVOID *child);
typedef HRESULT (*XuiElementGetNextFn)(PVOID obj, PVOID *next);
typedef HRESULT (*XuiElementGetIdFn)(PVOID obj, LPCWSTR *id);
typedef PVOID (*XuiGetObjectClassFn)(PVOID obj);
typedef HRESULT (*XuiGetClassFn)(PVOID xuiClass, XuiClassInfo *info);
typedef LPCWSTR (*XuiTextElementGetTextFn)(PVOID obj);
typedef LPCWSTR (*XuiNavButtonGetPressPathFn)(PVOID obj);
typedef PVOID (*XuiGetOuterFn)(PVOID obj);
typedef HRESULT (*XuiSendMessageFn)(PVOID obj, XuiMessageBlock *message);

static XuiElementGetFirstChildFn g_firstChild;
static XuiElementGetNextFn g_next;
static XuiElementGetIdFn g_getId;
static XuiGetObjectClassFn g_objectClass;
static XuiGetClassFn g_getClass;
static XuiTextElementGetTextFn g_textGetText;
static XuiNavButtonGetPressPathFn g_pressPath;
static XuiGetOuterFn g_getOuter;
static XuiSendMessageFn g_sendMessage;
static bool g_xuiReady = false;

static PVOID XamExport(HANDLE xam, DWORD ordinal)
{
    PVOID address = NULL;
    XexGetProcedureAddress(xam, ordinal, &address);
    return address;
}

static bool LoadXuiFunctions(HANDLE xam)
{
    g_firstChild = (XuiElementGetFirstChildFn)XamExport(xam, 811);
    g_next = (XuiElementGetNextFn)XamExport(xam, 816);
    g_getId = (XuiElementGetIdFn)XamExport(xam, 814);
    g_objectClass = (XuiGetObjectClassFn)XamExport(xam, 830);
    g_getClass = (XuiGetClassFn)XamExport(xam, 829);
    g_textGetText = (XuiTextElementGetTextFn)XamExport(xam, 870);
    g_pressPath = (XuiNavButtonGetPressPathFn)XamExport(xam, 837);
    g_getOuter = (XuiGetOuterFn)XamExport(xam, 831);
    g_sendMessage = (XuiSendMessageFn)XamExport(xam, 863);
    g_xuiReady = g_firstChild && g_next && g_getId && g_objectClass && g_getClass && g_textGetText && g_pressPath &&
                 g_getOuter && g_sendMessage;
    return g_xuiReady;
}

static void ClassName(PVOID obj, char *out, size_t outSize)
{
    out[0] = '\0';
    PVOID xuiClass = g_objectClass(obj);
    if (xuiClass == NULL)
        return;
    XuiClassInfo info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    if (SUCCEEDED(g_getClass(xuiClass, &info)))
        Narrow(info.szClassName, out, outSize);
}

// What a control shows, as the XDK's XuiControlGetText asks for it.
static LPCWSTR ControlText(PVOID obj)
{
    XuiMessageBlock message;
    XuiSourceText text;
    memset(&message, 0, sizeof(message));
    memset(&text, 0, sizeof(text));
    message.cbSize = sizeof(message);
    message.dwMessage = XM_GET_SOURCE_TEXT;
    message.cbData = sizeof(text);
    message.pvData = &text;
    text.fPointSizeOverride = -1.0f;
    g_sendMessage(g_getOuter(obj), &message);
    return text.szText;
}

static int g_dumped = 0;

static void DumpElement(PVOID obj, int depth)
{
    if (obj == NULL || depth > 8 || g_dumped > 300)
        return;
    g_dumped++;

    LPCWSTR id = NULL;
    g_getId(obj, &id);
    char idText[96], className[96], text[160] = "", extra[200] = "";
    Narrow(id, idText, sizeof(idText));
    ClassName(obj, className, sizeof(className));

    if (strcmp(className, "XuiText") == 0 || strcmp(className, "XuiLabel") == 0)
        Narrow(g_textGetText(obj), text, sizeof(text));
    else if (strstr(className, "Button") != NULL || strstr(className, "Control") != NULL)
        Narrow(ControlText(obj), text, sizeof(text));
    if (strstr(className, "NavButton") != NULL)
    {
        char path[160];
        Narrow(g_pressPath(obj), path, sizeof(path));
        _snprintf(extra, sizeof(extra) - 1, " press path \"%s\"", path);
        extra[sizeof(extra) - 1] = '\0';
    }

    char indent[20];
    int n = depth * 2 < (int)sizeof(indent) - 1 ? depth * 2 : (int)sizeof(indent) - 1;
    memset(indent, ' ', n);
    indent[n] = '\0';
    GuideLog("  %s%s [%s] \"%s\"%s", indent, idText, className, text, extra);

    PVOID child = NULL;
    if (SUCCEEDED(g_firstChild(obj, &child)))
    {
        while (child != NULL)
        {
            DumpElement(child, depth + 1);
            PVOID next = NULL;
            if (FAILED(g_next(child, &next)))
                break;
            child = next;
        }
    }
}

// ---------------------------------------------------------------------------
// Step 3b: the button's new name, and what pressing it calls
// ---------------------------------------------------------------------------

#define XM_SET_SOURCE_TEXT 2016

typedef HRESULT (*XuiElementGetChildByIdFn)(PVOID obj, LPCWSTR id, PVOID *child);
static XuiElementGetChildByIdFn g_childById;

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
    typedef DWORD (*GetTitleIdFn)(VOID);
    GetTitleIdFn titleId = (GetTitleIdFn)XamExport(xam, XAM_GET_CURRENT_TITLE_ID);
    const DWORD id = titleId != NULL ? titleId() : 0;
    const PLDR_DATA_TABLE_ENTRY title = (XexExecutableModuleHandle != NULL) ? *XexExecutableModuleHandle : NULL;
    if (id != OMNI360_TITLE_ID || title == NULL || title->FullDllName.Buffer == NULL)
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

// Every stub in hud.xex, by the XAM export it jumps to - for knowing what
// the Guide can call.
static void ListHudImports(HANDLE xam, DWORD *start, DWORD words, const char *module = "hud.xex")
{
    static DWORD exports[4200];
    for (DWORD o = 1; o < 4200; ++o)
    {
        PVOID address = NULL;
        exports[o] = (XexGetProcedureAddress(xam, o, &address) >= 0) ? (DWORD)address : 0;
    }
    char line[400] = "";
    int count = 0, inLine = 0;
    for (DWORD i = 0; i + 4 <= words; ++i)
    {
        const DWORD *c = start + i;
        if (c[2] != 0x7D6903A6 || c[3] != 0x4E800420 || (c[0] >> 16) != 0x3D60)
            continue;
        DWORD target;
        if ((c[1] >> 16) == 0x396B)
            target = ((c[0] & 0xFFFF) << 16) + (DWORD)(int)(short)(c[1] & 0xFFFF);
        else if ((c[1] >> 16) == 0x616B)
            target = ((c[0] & 0xFFFF) << 16) | (c[1] & 0xFFFF);
        else
            continue;
        DWORD ordinal = 0;
        for (DWORD o = 1; o < 4200 && ordinal == 0; ++o)
            if (exports[o] == target)
                ordinal = o;
        char item[16];
        _snprintf(item, sizeof(item) - 1, ordinal ? " %lu" : " ?%08lX", ordinal ? ordinal : target);
        item[sizeof(item) - 1] = '\0';
        strcat(line, item);
        count++;
        if (++inLine == 20)
        {
            GuideLog("imports:%s", line);
            line[0] = '\0';
            inLine = 0;
        }
    }
    if (line[0] != '\0')
        GuideLog("imports:%s", line);
    GuideLog("(%d stubs in %s)", count, module);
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

    g_childById = (XuiElementGetChildByIdFn)XamExport(xam, 810);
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
    ListHudImports(xam, start, words, AVATAR_EDITOR_NAME);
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

    // The Guide, unless Omni360 loaded this only for the Avatar Editor - then
    // once it's asked for (the marker gone). Then the editor, as it comes
    // and goes, for as long as the console's on.
    bool guideDone = false;
    for (;;)
    {
        if (!guideDone && !FileThere(NO_GUIDE_FILE))
        {
            HookGuide();
            guideDone = true;
        }
        WatchAvatarEditor(xam);
        Sleep(500);
    }
}

BOOL APIENTRY DllMain(HANDLE module, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason != DLL_PROCESS_ATTACH)
        return TRUE;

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
    return TRUE;
}
