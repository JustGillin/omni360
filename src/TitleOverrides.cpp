/*
FILE : TitleOverrides.cpp
PROJECT : Omni360
DESCRIPTION : Optional title ID to name list from game:\TitleNames.csv - see TitleOverrides.h.
*/

#include "TitleOverrides.h"
#include <xtl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TITLE_NAMES_FILE "game:\\TitleNames.csv"
#define TITLE_OVERRIDES_MAX 4096
#define TITLE_OVERRIDE_NAME_SIZE 160

struct TitleOverride
{
    unsigned long titleId;
    char name[TITLE_OVERRIDE_NAME_SIZE];
};

// Room is made the first time there's a list to read, so a console without
// one keeps the 670 KB.
static TitleOverride *g_overrides = NULL;
static int g_overrideCount = 0;

static bool ParseTitleId(const char *text, unsigned long *out)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
        text += 2;
    size_t length = 0;
    while (text[length] != '\0')
    {
        const char c = text[length];
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!hex)
            break;
        ++length;
    }
    if (length == 0 || length > 8)
        return false;
    const char *end = text + length;
    while (*end == ' ' || *end == '\t')
        ++end;
    if (*end != '\0')
        return false;
    const unsigned long id = strtoul(text, NULL, 16);
    if (id == 0)
        return false;
    *out = id;
    return true;
}

// Copies the name field, trimmed, with one pair of CSV quotes removed and
// doubled quotes folded back to one.
static void ParseName(const char *text, char *out, size_t outSize)
{
    while (*text == ' ' || *text == '\t')
        ++text;
    size_t length = strlen(text);
    while (length > 0 && (text[length - 1] == ' ' || text[length - 1] == '\t'))
        --length;
    if (length > 0 && text[0] == '"')
    {
        ++text;
        --length;
        size_t writable = 0;
        for (size_t i = 0; i < length; ++i)
        {
            if (text[i] == '"')
            {
                if (i + 1 < length && text[i + 1] == '"')
                {
                    if (writable + 1 < outSize)
                        out[writable++] = '"';
                    ++i;
                }
                else
                    break;
            }
            else if (writable + 1 < outSize)
                out[writable++] = text[i];
        }
        out[writable] = '\0';
    }
    else
    {
        if (length >= outSize)
            length = outSize - 1;
        memcpy(out, text, length);
        out[length] = '\0';
    }
}

static void SetOverride(unsigned long titleId, const char *name)
{
    for (int i = 0; i < g_overrideCount; ++i)
    {
        if (g_overrides[i].titleId == titleId)
        {
            _snprintf(g_overrides[i].name, sizeof(g_overrides[i].name), "%s", name);
            g_overrides[i].name[sizeof(g_overrides[i].name) - 1] = '\0';
            return;
        }
    }
    if (g_overrideCount >= TITLE_OVERRIDES_MAX)
        return;
    TitleOverride &entry = g_overrides[g_overrideCount++];
    entry.titleId = titleId;
    _snprintf(entry.name, sizeof(entry.name), "%s", name);
    entry.name[sizeof(entry.name) - 1] = '\0';
}

static int CompareOverrides(const void *a, const void *b)
{
    const TitleOverride *x = (const TitleOverride *)a;
    const TitleOverride *y = (const TitleOverride *)b;
    if (x->titleId < y->titleId)
        return -1;
    return x->titleId > y->titleId ? 1 : 0;
}

void ReloadTitleOverrides()
{
    g_overrideCount = 0;
    FILE *f = fopen(TITLE_NAMES_FILE, "rb");
    if (f == NULL)
        return;
    if (g_overrides == NULL)
        g_overrides = (TitleOverride *)malloc(sizeof(TitleOverride) * TITLE_OVERRIDES_MAX);
    if (g_overrides == NULL)
    {
        fclose(f);
        return;
    }

    char line[768];
    bool first = true;
    while (fgets(line, sizeof(line), f) != NULL)
    {
        char *start = line;
        if (first)
        {
            first = false;
            if ((unsigned char)start[0] == 0xEF && (unsigned char)start[1] == 0xBB &&
                (unsigned char)start[2] == 0xBF)
                start += 3;
        }
        start[strcspn(start, "\r\n")] = '\0';
        while (*start == ' ' || *start == '\t')
            ++start;
        if (*start == '\0' || *start == '#' || *start == ';')
            continue;

        char *separator = strchr(start, ',');
        if (separator == NULL)
            separator = strchr(start, '\t');
        if (separator == NULL)
            continue;
        *separator = '\0';

        unsigned long titleId = 0;
        if (!ParseTitleId(start, &titleId))
            continue;
        char name[TITLE_OVERRIDE_NAME_SIZE];
        name[0] = '\0';
        ParseName(separator + 1, name, sizeof(name));
        if (name[0] == '\0')
            continue;
        SetOverride(titleId, name);
    }
    fclose(f);
    qsort(g_overrides, g_overrideCount, sizeof(TitleOverride), CompareOverrides);
}

const char *TitleOverrideName(unsigned long titleId)
{
    int lo = 0, hi = g_overrideCount - 1;
    while (lo <= hi)
    {
        const int mid = (lo + hi) / 2;
        if (g_overrides[mid].titleId == titleId)
            return g_overrides[mid].name;
        if (g_overrides[mid].titleId < titleId)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return NULL;
}
