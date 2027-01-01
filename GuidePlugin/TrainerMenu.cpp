/*
FILE : TrainerMenu.cpp
PROJECT : Omni360Guide
DESCRIPTION : The in-game trainer menu (issue #101). See TrainerMenu.h.
*/

#include "TrainerMenu.h"

#include <xtl.h>
#include <xkelib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define OMNI360_TITLE_ID       0xFFFF0360
#define XBOX1_EMULATOR_TITLE   0xFFFE07D2
#define OMNI_GAME_MOUNT        "Omni360Game:" // Omni360's folder, for settings.txt and Languages
#define GUIDE_MOUNT            "Omni360Guide:" // the plugin's own folder, Hdd1:\Omni360
#define TRAINER_MODULE_1       "Omni360Trainer.xex"
#define TRAINER_MODULE_2       "dll.aurora.trainer"
#define TRAINER_OFFSET_COUNT   0xE4
#define TRAINER_OFFSET_ENTRIES 0xE8
#define TRAINER_ENTRY_SIZE     16
#define TRAINER_MAX_CHEATS     32

// From main.cpp.
void GuideLog(const char *format, ...);
bool ReadSettingsValue(const char *key, char *out, size_t outSize);
void SelectedLanguageCode(char *out, size_t outSize);

typedef DWORD (WINAPI *XamInputGetStateFn)(DWORD user, DWORD flags, XINPUT_STATE *state);
typedef DWORD (*XamGetCurrentTitleIdFn)(void);
typedef DWORD (WINAPI *XamShowMessageBoxUIFn)(DWORD user, LPCWSTR title, LPCWSTR text, DWORD buttons,
                                              LPCWSTR *labels, DWORD focus, DWORD flags, DWORD *result,
                                              void *overlapped);
typedef PVOID (*TrainerTableFn)(void);
typedef DWORD (*TrainerToggleFn)(void);

#define XAM_INPUT_GET_STATE     0x191
#define XAM_GET_CURRENT_TITLEID 0x1CF
#define XAM_SHOW_MESSAGE_BOX_UI 0x2CA

static XamInputGetStateFn g_getInput = NULL;
static XamGetCurrentTitleIdFn g_getTitleId = NULL;
static XamShowMessageBoxUIFn g_showMessageBox = NULL;

// What the menu shows and changes. Only the menu worker touches it.
struct MenuCheat
{
    WCHAR name[80];
    DWORD on;
    void *toggle;
    const volatile DWORD *state; // its on flag in the trainer's live table
    int manifest; // the same cheat in info.json, for cheats.txt; -1 when it doesn't match
};
static MenuCheat g_cheats[TRAINER_MAX_CHEATS];
static int g_cheatCount = 0;
static WCHAR g_trainerName[96];
static char g_manifest[TRAINER_MAX_CHEATS][64];

struct MenuLabels
{
    const char *code;
    const char *trainer;
    const char *on;
    const char *off;
    const char *toggle;
    const char *next;
    const char *close;
};

static const MenuLabels kMenuLabels[] =
{
    { "en",    "Trainer", "On",    "Off",     "Toggle",   "Next",  "Close" },
    { "en-ca", "Trainer", "On",    "Off",     "Toggle",   "Next",  "Close" },
    { "de",    "Trainer", "An",    "Aus",     "Umschalten", "Weiter", "Schlie\xC3\x9F" "en" },
    { "es",    "Trainer", "S\xC3\xAD", "No",  "Alternar", "Siguiente", "Cerrar" },
    { "fr",    "Trainer", "Oui",   "Non",     "Basculer", "Suivant", "Fermer" },
    { "hu",    "Tr\xC3\xA9ner", "Be", "Ki",   "Kapcsol\xC3\xA1s", "K\xC3\xB6vetkez\xC5\x91", "Bez\xC3\xA1r\xC3\xA1s" },
    { "it",    "Trainer", "S\xC3\xAC", "No",  "Cambia",   "Avanti", "Chiudi" },
    { "pl",    "Trainer", "W\xC5\x82.", "Wy\xC5\x82.", "Prze\xC5\x82\xC4\x85" "cz", "Dalej", "Zamknij" },
    { "pt-br", "Trainer", "Ligado", "Desligado", "Alternar", "Pr\xC3\xB3ximo", "Fechar" },
    { "ru",    "\xD0\xA2\xD1\x80\xD0\xB5\xD0\xB9\xD0\xBD\xD0\xB5\xD1\x80", "\xD0\x92\xD0\xBA\xD0\xBB.", "\xD0\x92\xD1\x8B\xD0\xBA\xD0\xBB.",
               "\xD0\x9F\xD0\xB5\xD1\x80\xD0\xB5\xD0\xBA\xD0\xBB\xD1\x8E\xD1\x87\xD0\xB8\xD1\x82\xD1\x8C",
               "\xD0\x94\xD0\xB0\xD0\xBB\xD0\xB5\xD0\xB5", "\xD0\x97\xD0\xB0\xD0\xBA\xD1\x80\xD1\x8B\xD1\x82\xD1\x8C" },
    { "tr",    "Trainer", "A\xC3\xA7\xC4\xB1k", "Kapal\xC4\xB1", "De\xC4\x9Fi\xC5\x9Ftir", "Sonraki", "Kapat" },
    { "zh-cn", "\xE4\xBF\xAE\xE6\x94\xB9\xE5\x99\xA8", "\xE5\xBC\x80", "\xE5\x85\xB3", "\xE5\x88\x87\xE6\x8D\xA2", "\xE4\xB8\x8B\xE4\xB8\x80\xE4\xB8\xAA", "\xE5\x85\xB3\xE9\x97\xAD" },
};

struct MenuText
{
    WCHAR trainer[64];
    WCHAR on[64];
    WCHAR off[64];
    WCHAR toggle[64];
    WCHAR next[64];
    WCHAR close[64];
};
static MenuText g_text;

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

// UTF-8 to UTF-16, enough for the language files' labels.
static void CopyWideLabel(const char *utf8, WCHAR *out, size_t chars)
{
    if (out == NULL || chars == 0)
        return;
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    while (p != NULL && *p != 0 && n + 1 < chars)
    {
        unsigned long cp = *p++;
        if (cp < 0x80)
            ;
        else if ((cp & 0xE0) == 0xC0 && (p[0] & 0xC0) == 0x80)
        {
            cp = ((cp & 0x1F) << 6) | (p[0] & 0x3F);
            p += 1;
        }
        else if ((cp & 0xF0) == 0xE0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80)
        {
            cp = ((cp & 0x0F) << 12) | ((p[0] & 0x3F) << 6) | (p[1] & 0x3F);
            p += 2;
        }
        else if ((cp & 0xF8) == 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80 &&
                 (p[2] & 0xC0) == 0x80)
        {
            cp = ((cp & 0x07) << 18) | ((p[0] & 0x3F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
            p += 3;
        }
        else
            cp = '?';
        if (cp >= 0x10000)
        {
            cp -= 0x10000;
            out[n++] = (WCHAR)(0xD800 | (cp >> 10));
            if (n + 1 < chars)
                out[n++] = (WCHAR)(0xDC00 | (cp & 0x3FF));
        }
        else
            out[n++] = (WCHAR)cp;
    }
    out[n] = '\0';
}

static char *Trim(char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'))
        *--end = '\0';
    return s;
}

static int MenuLabelIndex(const char *code)
{
    for (int i = 0; i < (int)(sizeof(kMenuLabels) / sizeof(kMenuLabels[0])); ++i)
        if (CodeEquals(kMenuLabels[i].code, code))
            return i;
    return 0; // English
}

// The menu's fixed words, from the console's language: a file in
// game:\Languages to test, else the built-in table.
static void LoadMenuText(void)
{
    char code[32] = "en";
    SelectedLanguageCode(code, sizeof(code));
    const int index = MenuLabelIndex(code);
    int which = -1;
    if (index >= 0 && CodeEquals(kMenuLabels[index].code, code))
        which = index;
    const MenuLabels &fallback = which >= 0 ? kMenuLabels[which] : kMenuLabels[0];
    CopyWideLabel(fallback.trainer, g_text.trainer, 64);
    CopyWideLabel(fallback.on, g_text.on, 64);
    CopyWideLabel(fallback.off, g_text.off, 64);
    CopyWideLabel(fallback.toggle, g_text.toggle, 64);
    CopyWideLabel(fallback.next, g_text.next, 64);
    CopyWideLabel(fallback.close, g_text.close, 64);

    char path[128];
    _snprintf(path, sizeof(path) - 1, OMNI_GAME_MOUNT "\\Languages\\%s.txt", code);
    path[sizeof(path) - 1] = '\0';
    FILE *file = NULL;
    if (fopen_s(&file, path, "rb") != 0 || file == NULL)
        return;
    char line[512];
    while (fgets(line, sizeof(line), file) != NULL)
    {
        char *t = Trim(line);
        if (t[0] == '#' || t[0] == '=' || t[0] == '\0')
            continue;
        char *eq = strchr(t, '=');
        if (eq == NULL)
            continue;
        *eq = '\0';
        char *key = Trim(t);
        char *value = Trim(eq + 1);
        WCHAR *to = NULL;
        if (strcmp(key, "TRAINER") == 0)
            to = g_text.trainer;
        else if (strcmp(key, "TRAINER_CHEAT_ON") == 0)
            to = g_text.on;
        else if (strcmp(key, "TRAINER_CHEAT_OFF") == 0)
            to = g_text.off;
        else if (strcmp(key, "TRAINER_TOGGLE") == 0)
            to = g_text.toggle;
        else if (strcmp(key, "TRAINER_NEXT") == 0)
            to = g_text.next;
        else if (strcmp(key, "TRAINER_CLOSE") == 0)
            to = g_text.close;
        if (to != NULL && value[0] != '\0')
            CopyWideLabel(value, to, 64);
    }
    fclose(file);
}

// Lower-case letters and digits only, with a plural "s" dropped, so the live
// table's names line up with the manifest's ("Easy Kills" = "Easy Kill").
static void NormalizeNameToAscii(const char *utf8, char *out, size_t outSize)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)utf8;
    while (p != NULL && *p != 0 && n + 1 < outSize)
    {
        unsigned long cp = *p++;
        if (cp >= 0x80)
        {
            if ((cp & 0xE0) == 0xC0)
                p += 1;
            else if ((cp & 0xF0) == 0xE0)
                p += 2;
            else if ((cp & 0xF8) == 0xF0)
                p += 3;
            continue;
        }
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || (cp >= '0' && cp <= '9'))
            out[n++] = (char)(cp >= 'A' && cp <= 'Z' ? cp - 'A' + 'a' : cp);
    }
    out[n] = '\0';
    if (n > 3 && out[n - 1] == 's')
        out[n - 1] = '\0';
}

static void NormalizeNameFromWide(const WCHAR *wide, char *out, size_t outSize)
{
    size_t n = 0;
    for (int i = 0; wide != NULL && wide[i] != 0 && n + 1 < outSize; ++i)
    {
        const WCHAR c = wide[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            out[n++] = (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    }
    out[n] = '\0';
    if (n > 3 && out[n - 1] == 's')
        out[n - 1] = '\0';
}

static bool ReadFileBytes(const char *path, char *out, size_t outSize)
{
    if (outSize < 2)
        return false;
    FILE *file = NULL;
    if (fopen_s(&file, path, "rb") != 0 || file == NULL)
        return false;
    const size_t got = fread(out, 1, outSize - 1, file);
    fclose(file);
    out[got] = '\0';
    return got > 0;
}

// Reads a JSON string at p (just after the opening quote) into out, decoding
// the common escapes. ASCII enough for cheat names and trainer titles.
static bool ReadJsonString(const char **p, char *out, size_t outSize)
{
    const char *s = *p;
    size_t n = 0;
    if (s == NULL || *s != '"')
        return false;
    ++s;
    while (*s != '\0' && *s != '"')
    {
        unsigned char c = (unsigned char)*s++;
        if (c == '\\')
        {
            const char e = *s++;
            if (e == '\0')
                break;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'u')
            {
                char hex[5] = { 0, 0, 0, 0, 0 };
                for (int i = 0; i < 4 && *s != '\0'; ++i)
                    hex[i] = *s++;
                const unsigned long cp = strtoul(hex, NULL, 16);
                if (n + 1 < outSize)
                    out[n++] = (cp >= 0x20 && cp < 0x7F) ? (char)cp : '?';
                continue;
            }
            else if (e == '/' || e == '"' || e == '\\')
                c = (unsigned char)e;
            else
                c = (unsigned char)e;
        }
        if (n + 1 < outSize)
            out[n++] = (char)c;
    }
    if (outSize > 0)
        out[n < outSize ? n : outSize - 1] = '\0';
    if (*s == '"')
        ++s;
    *p = s;
    return true;
}

static bool FindJsonValue(const char *json, const char *key, char *out, size_t outSize)
{
    char pattern[64];
    _snprintf(pattern, sizeof(pattern) - 1, "\"%s\"", key);
    pattern[sizeof(pattern) - 1] = '\0';
    const char *at = strstr(json, pattern);
    if (at == NULL)
        return false;
    at += strlen(pattern);
    while (*at == ' ' || *at == '\t' || *at == '\r' || *at == '\n' || *at == ':')
        ++at;
    return ReadJsonString(&at, out, outSize);
}

// The manifest's cheat names and the trainer's display name, both kept in
// info.json beside the trainer by Omni360's own picker.
static void ReadKeptTrainerInfo(DWORD titleId)
{
    g_manifest[0][0] = '\0';
    g_trainerName[0] = '\0';
    for (int i = 0; i < TRAINER_MAX_CHEATS; ++i)
        g_manifest[i][0] = '\0';

    char path[160];
    _snprintf(path, sizeof(path) - 1, GUIDE_MOUNT "\\Trainers\\%08lX\\info.json", (unsigned long)titleId);
    path[sizeof(path) - 1] = '\0';
    static char json[32 * 1024];
    if (!ReadFileBytes(path, json, sizeof(json)))
        return;

    char display[128];
    if (FindJsonValue(json, "displayname", display, sizeof(display)))
        CopyWideLabel(display, g_trainerName, 96);

    const char *cheats = strstr(json, "\"cheats\"");
    if (cheats == NULL)
        return;
    const char *at = cheats;
    for (int i = 0; i < TRAINER_MAX_CHEATS; ++i)
    {
        const char *text = strstr(at, "\"text\"");
        if (text == NULL)
            break;
        const char *colon = text + 6;
        while (*colon == ' ' || *colon == '\t' || *colon == ':' || *colon == '\r' || *colon == '\n')
            ++colon;
        char name[128];
        if (!ReadJsonString(&colon, name, sizeof(name)))
            break;
        NormalizeNameToAscii(name, g_manifest[i], 64);
        at = colon;
    }
}

static DWORD ComboMaskFor(const char *value)
{
    if (value != NULL && _stricmp(value, "off") == 0)
        return 0;
    if (value != NULL && _stricmp(value, "lb+rb") == 0)
        return XINPUT_GAMEPAD_LEFT_SHOULDER | XINPUT_GAMEPAD_RIGHT_SHOULDER;
    if (value != NULL && _stricmp(value, "back+lb") == 0)
        return XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_LEFT_SHOULDER;
    if (value != NULL && _stricmp(value, "back+start") == 0)
        return XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START;
    // Back + RB unless chosen otherwise: XYZEngine trainers open their own
    // menu on Back + Start, and LB + RB is dual-wielding in Halo.
    return XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_RIGHT_SHOULDER;
}

static bool LoadLiveCheats(HANDLE trainer)
{
    PVOID tableFn = NULL;
    if (XexGetProcedureAddress(trainer, 6, &tableFn) < 0 || tableFn == NULL)
    {
        GuideLog("trainer menu: its live table (export 6) isn't there");
        return false;
    }
    PVOID table = ((TrainerTableFn)tableFn)();
    if (table == NULL)
    {
        GuideLog("trainer menu: its live table is empty");
        return false;
    }
    const DWORD rawCount = *(volatile DWORD *)((const char *)table + TRAINER_OFFSET_COUNT);
    int count = rawCount > TRAINER_MAX_CHEATS ? TRAINER_MAX_CHEATS : (int)rawCount;
    if (count <= 0)
    {
        GuideLog("trainer menu: no cheats in its live table");
        return false;
    }
    for (int i = 0; i < count; ++i)
    {
        const char *entry = (const char *)table + TRAINER_OFFSET_ENTRIES + i * TRAINER_ENTRY_SIZE;
        MenuCheat &c = g_cheats[i];
        memset(&c, 0, sizeof(c));
        c.state = (const volatile DWORD *)(entry + 4);
        c.on = *c.state;
        const WCHAR *name = *(const WCHAR *const *)(entry + 8);
        c.toggle = *(void *const *)(entry + 12);
        c.manifest = i < TRAINER_MAX_CHEATS && g_manifest[i][0] != '\0' ? i : -1;
        if (name != NULL)
        {
            int n = 0;
            while (n + 1 < (int)(sizeof(c.name) / sizeof(c.name[0])) && name[n] != 0)
            {
                c.name[n] = name[n];
                ++n;
            }
            c.name[n] = '\0';
        }

        char norm[64];
        NormalizeNameFromWide(c.name, norm, sizeof(norm));
        for (int m = 0; m < TRAINER_MAX_CHEATS; ++m)
        {
            if (g_manifest[m][0] != '\0' && strcmp(g_manifest[m], norm) == 0)
            {
                c.manifest = m;
                break;
            }
        }
    }
    g_cheatCount = count;
    return true;
}

static void SaveCheatBits(DWORD titleId)
{
    unsigned long bits = 0;
    for (int i = 0; i < g_cheatCount; ++i)
        if (g_cheats[i].on && g_cheats[i].manifest >= 0 && g_cheats[i].manifest < 32)
            bits |= 1UL << g_cheats[i].manifest;
    char path[160];
    _snprintf(path, sizeof(path) - 1, GUIDE_MOUNT "\\Trainers\\%08lX\\cheats.txt", (unsigned long)titleId);
    path[sizeof(path) - 1] = '\0';
    FILE *file = NULL;
    if (fopen_s(&file, path, "w") != 0 || file == NULL)
    {
        GuideLog("trainer menu: couldn't save %s", path);
        return;
    }
    fprintf(file, "%lx\n", bits);
    fclose(file);
}

// XamShowMessageBoxUI is asynchronous: it returns ERROR_IO_PENDING and writes
// the result and status into the XOVERLAPPED. Layout as the XDK has it.
struct MenuOverlapped
{
    volatile DWORD internalLow; // status while pending (997), then NTSTATUS
    DWORD internalHigh;
    DWORD internalContext;
    HANDLE event;
    void *completionRoutine;
    DWORD completionContext;
    DWORD extendedError;
};

static bool ShowTrainerBox(LPCWSTR title, LPCWSTR body, LPCWSTR *buttons, DWORD focus, DWORD *pressed)
{
    MenuOverlapped ov;
    DWORD result = 0;
    for (int attempt = 0; attempt < 6; ++attempt)
    {
        memset(&ov, 0, sizeof(ov));
        result = 0;
        DWORD status = g_showMessageBox(0, title, body, 3, buttons, focus, 0, &result, &ov);
        if (status == 5) // another console box is still closing
        {
            Sleep(250);
            continue;
        }
        if (status == 997) // ERROR_IO_PENDING: wait for the box to close
        {
            while (ov.internalLow == 997)
                Sleep(30);
            status = ov.internalLow;
        }
        if (status == 0 && result <= 2)
        {
            *pressed = result;
            return true;
        }
        if (status == 1223) // B / Guide closed it
            return false;
        GuideLog("trainer menu: XamShowMessageBoxUI -> %08lX, result %lu", (unsigned long)status,
                 (unsigned long)result);
        return false;
    }
    GuideLog("trainer menu: XamShowMessageBoxUI stayed busy");
    return false;
}

static void RunTrainerMenu(DWORD titleId, HANDLE trainer)
{
    ReadKeptTrainerInfo(titleId);
    if (!LoadLiveCheats(trainer))
        return;

    GuideLog("trainer menu: opened for %08lX, %d cheats", (unsigned long)titleId, g_cheatCount);

    WCHAR title[192];
    if (g_trainerName[0] != '\0')
        _snwprintf(title, 191, L"%s: %s", g_text.trainer, g_trainerName);
    else
        _snwprintf(title, 191, L"%s %08lX", g_text.trainer, (unsigned long)titleId);
    title[191] = '\0';

    int selected = 0;
    for (;;)
    {
        const MenuCheat &c = g_cheats[selected];
        WCHAR body[512];
        _snwprintf(body, 511, L"%s: %s\n\n%d / %d", c.name, c.on ? g_text.on : g_text.off, selected + 1,
                   g_cheatCount);
        body[511] = '\0';
        LPCWSTR buttons[3] = { g_text.toggle, g_text.next, g_text.close };
        DWORD pressed = 0;
        if (!ShowTrainerBox(title, body, buttons, 0, &pressed))
            break;
        if (pressed == 0)
        {
            if (c.toggle != NULL)
            {
                const DWORD before = *c.state;
                ((TrainerToggleFn)c.toggle)();
                // As the trainer then has it, not what the call returned: what
                // a toggle function returns isn't known for every trainer. An
                // XYZEngine trainer changes its flag a moment later, not in
                // the call (Halo 3 read "on" straight after turning God off),
                // so wait for it; one that never changes is taken as flipped.
                DWORD now = before;
                for (int waited = 0; waited < 1000 && now == before; waited += 50)
                {
                    Sleep(50);
                    now = *c.state;
                }
                g_cheats[selected].on = (now != before ? now != 0 : before == 0) ? 1 : 0;
                SaveCheatBits(titleId);
                char shown[64];
                NormalizeNameFromWide(c.name, shown, sizeof(shown));
                GuideLog("trainer menu: cheat %s -> %s", shown, g_cheats[selected].on ? "on" : "off");
            }
        }
        else if (pressed == 1)
        {
            selected = (selected + 1) % g_cheatCount;
        }
        else
            break;
        Sleep(150); // let the box finish closing before the next one
    }
    GuideLog("trainer menu: closed");
}

static DWORD WINAPI TrainerMenuWorker(LPVOID)
{
    Sleep(1000);
    HANDLE xam = NULL;
    while (XexGetModuleHandle("xam.xex", &xam) < 0 || xam == NULL)
        Sleep(500);
    PVOID address = NULL;
    if (XexGetProcedureAddress(xam, XAM_INPUT_GET_STATE, &address) >= 0)
        g_getInput = (XamInputGetStateFn)address;
    address = NULL;
    if (XexGetProcedureAddress(xam, XAM_GET_CURRENT_TITLEID, &address) >= 0)
        g_getTitleId = (XamGetCurrentTitleIdFn)address;
    address = NULL;
    if (XexGetProcedureAddress(xam, XAM_SHOW_MESSAGE_BOX_UI, &address) >= 0)
        g_showMessageBox = (XamShowMessageBoxUIFn)address;
    if (g_getInput == NULL || g_getTitleId == NULL || g_showMessageBox == NULL)
    {
        GuideLog("trainer menu: XAM exports missing (%p, %p, %p)", g_getInput, g_getTitleId, g_showMessageBox);
        return 0;
    }
    GuideLog("trainer menu: ready (issue #101)");

    DWORD activeTitle = 0;
    DWORD comboMask = 0;
    DWORD seenTitle = 0;
    bool seenTrainer = false;
    bool latch = false;
    for (;;)
    {
        const DWORD rawTitle = g_getTitleId();
        const bool isGame = rawTitle != 0 && rawTitle != OMNI360_TITLE_ID && rawTitle != XBOX1_EMULATOR_TITLE &&
                            rawTitle != 0xFFFF0055 && // XeXMenu's, and Omni360's once it runs (Launch.cpp)
                            (rawTitle & 0xFFFF0000) != 0xFFFE0000;
        HANDLE trainer = NULL;
        if (isGame)
        {
            if (XexGetModuleHandle((PSZ)TRAINER_MODULE_1, &trainer) < 0 || trainer == NULL)
            {
                trainer = NULL;
                if (XexGetModuleHandle((PSZ)TRAINER_MODULE_2, &trainer) < 0)
                    trainer = NULL;
            }
        }
        if (rawTitle != seenTitle || (trainer != NULL) != seenTrainer)
        {
            if (isGame || seenTitle != 0)
                GuideLog("trainer menu: title %08lX, trainer %s", (unsigned long)rawTitle,
                         trainer != NULL ? "loaded" : "not loaded");
            seenTitle = rawTitle;
            seenTrainer = trainer != NULL;
        }
        if (!isGame || trainer == NULL)
        {
            activeTitle = 0;
            comboMask = 0;
            latch = false;
            Sleep(50);
            continue;
        }
        if (activeTitle != rawTitle)
        {
            activeTitle = rawTitle;
            latch = false;
            char value[32];
            if (!ReadSettingsValue("trainer-menu: ", value, sizeof(value)))
                strcpy(value, "back+rb");
            comboMask = ComboMaskFor(value);
            LoadMenuText();
            GuideLog("trainer menu: trainer for %08lX is loaded, shortcut %s (mask %04X)", (unsigned long)rawTitle,
                     value, comboMask);
        }
        if (comboMask == 0)
        {
            Sleep(50);
            continue;
        }
        XINPUT_STATE state;
        memset(&state, 0, sizeof(state));
        if (g_getInput(0, 0, &state) == ERROR_SUCCESS)
        {
            const WORD buttons = state.Gamepad.wButtons;
            const bool held = (buttons & comboMask) == comboMask;
            if (held && !latch)
            {
                latch = true;
                RunTrainerMenu(rawTitle, trainer);
            }
            if (!held)
                latch = false;
        }
        Sleep(50);
    }
}

void TrainerMenuStart(void)
{
    // Out of DllMain, which runs while the loader holds its lock.
    HANDLE thread = NULL;
    const DWORD result = ExCreateThread(&thread, 0x10000, NULL, NULL, TrainerMenuWorker, NULL, 2);
    if (thread != NULL)
        CloseHandle(thread);
    else
        GuideLog("trainer menu: couldn't start its worker: %08lX", (unsigned long)result);
}
