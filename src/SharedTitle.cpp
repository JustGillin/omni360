// Which game a name is, of those that share a title ID. See SharedTitle.h.

#include "SharedTitle.h"

#include <ctype.h>
#include <string.h>

#define NAME_WORDS  24
#define WORD_LENGTH 24
#define MAX_NAMES   8

struct NameWords
{
    char word[NAME_WORDS][WORD_LENGTH];
    int count;
};

static bool HasWord(const NameWords &words, const char *word)
{
    for (int i = 0; i < words.count; ++i)
        if (strcmp(words.word[i], word) == 0)
            return true;
    return false;
}

static void AddWord(NameWords *words, const char *word)
{
    static const struct { const char *roman, *digits; } kNumbers[] = {
        { "ii", "2" }, { "iii", "3" }, { "iv", "4" }, { "v", "5" }, { "vi", "6" }, { "vii", "7" },
        { "viii", "8" }, { "ix", "9" }, { "x", "10" }, { "xi", "11" }, { "xii", "12" }, { "xiii", "13" },
    };

    if (strcmp(word, "edition") == 0)
        return; // "GOTY" has no letter for it
    if (strcmp(word, "gta") == 0)
    {
        AddWord(words, "grand");
        AddWord(words, "theft");
        AddWord(words, "auto");
        return;
    }
    for (size_t i = 0; i < sizeof(kNumbers) / sizeof(kNumbers[0]); ++i)
        if (strcmp(word, kNumbers[i].roman) == 0)
            word = kNumbers[i].digits;
    if (word[0] == '\0' || words->count == NAME_WORDS || HasWord(*words, word))
        return;
    strncpy(words->word[words->count], word, WORD_LENGTH - 1);
    words->word[words->count++][WORD_LENGTH - 1] = '\0';
}

// Runs of letters and runs of digits, in lower case: "GTA4" is two. Anything
// past ASCII counts as a letter, and an apostrophe is left out.
static void SplitWords(const char *name, NameWords *words)
{
    char word[WORD_LENGTH];
    size_t length = 0;
    int kind = 0; // of the run being read: 1 letters, 2 digits
    words->count = 0;
    for (;; ++name)
    {
        const unsigned char c = (unsigned char)*name;
        if (c == '\'')
            continue;
        const int now = c == '\0' ? 0 : c >= 0x80 || isalpha(c) ? 1 : isdigit(c) ? 2 : 0;
        if (now != kind && length > 0)
        {
            word[length] = '\0';
            AddWord(words, word);
            length = 0;
        }
        kind = now;
        if (now != 0 && length + 1 < sizeof(word))
            word[length++] = (char)(c < 0x80 ? tolower(c) : c);
        if (c == '\0')
            return;
    }
}

int ClosestName(const char *name, const char *const *names, int count)
{
    if (name == NULL || name[0] == '\0' || count <= 0 || count > MAX_NAMES)
        return -1;

    NameWords own, words[MAX_NAMES];
    SplitWords(name, &own);
    for (int i = 0; i < count; ++i)
        SplitWords(names[i] != NULL ? names[i] : "", &words[i]);

    int best = -1, bestHits = 0, bestMissing = 0;
    bool tied = false;
    for (int i = 0; i < count; ++i)
    {
        // The words of it that not all of them have.
        int hits = 0, missing = 0, shared = 0;
        char initials[NAME_WORDS + 1];
        int telling = 0;
        for (int w = 0; w < words[i].count; ++w)
        {
            const char *word = words[i].word[w];
            bool all = true;
            for (int o = 0; o < count && all; ++o)
                all = HasWord(words[o], word);
            const bool there = HasWord(own, word);
            if (all)
            {
                shared += there ? 0 : 1;
                continue;
            }
            initials[telling++] = word[0];
            ++(there ? hits : missing);
        }
        initials[telling] = '\0';
        if (telling >= 3 && HasWord(own, initials))
        {
            hits = telling;
            missing = 0;
        }

        // It has one of those words - or there are none, this being the plain
        // name ("Halo 3", beside "Halo 3: ODST"), and it has all of that.
        if (hits == 0 && (missing > 0 || shared > 0))
            continue;
        if (best < 0 || hits > bestHits || (hits == bestHits && missing < bestMissing))
        {
            best = i;
            bestHits = hits;
            bestMissing = missing;
            tied = false;
        }
        else if (hits == bestHits && missing == bestMissing)
            tied = true;
    }
    return tied ? -1 : best;
}
