#ifndef OMNI_PROFILE_LOOK_H
#define OMNI_PROFILE_LOOK_H

#include <string>
#include <string.h>

// The console-wide settings remain ordinary settings.txt lines. A full
// appearance snapshot is stored as profile-look-<16 hex XUID>: <look line>.
// An empty marker distinguishes an intentionally empty look from a new user.
namespace ProfileLook
{
typedef bool (*LookKey)(const char *);

// Same appearance keys that a normal Omni360 theme can save and apply.
// Home's content selection is not part of a theme.
inline bool IsThemeLine(const char *line)
{
    // What Home's row shows, and what B does there, are yours, not the
    // theme's or the profile's: "home-" is the look's prefix otherwise.
    if (strncmp(line, "home-view: ", 11) == 0 || strncmp(line, "home-b-opens: ", 14) == 0)
        return false;
    static const char *const prefixes[] = {
        "theme: ", "accent: ", "carousel-", "home-", "colors", "tile-style: ",
        "case-banner: ", "font: ", "font-headings: ", "theme-name: ", "theme-folder: "
    };
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); ++i)
        if (strncmp(line, prefixes[i], strlen(prefixes[i])) == 0)
            return true;
    return false;
}

inline bool Next(const std::string &text, size_t &at, std::string &line)
{
    if (at >= text.size())
        return false;
    const size_t end = text.find('\n', at);
    const size_t next = end == std::string::npos ? text.size() : end + 1;
    line.assign(text, at, next - at);
    at = next;
    return true;
}

inline bool Scoped(const std::string &line)
{
    if (line.size() < 31 || line.compare(0, 13, "profile-look-") != 0 ||
        line.compare(29, 2, ": ") != 0)
        return false;
    for (size_t i = 13; i < 29; ++i)
        if (!((line[i] >= '0' && line[i] <= '9') ||
              (line[i] >= 'A' && line[i] <= 'F')))
            return false;
    return true;
}

inline bool Belongs(const std::string &line, const std::string &prefix)
{
    return !prefix.empty() && line.compare(0, prefix.size(), prefix) == 0;
}

inline bool Has(const std::string &raw, const std::string &prefix)
{
    size_t at = 0;
    std::string line;
    while (Next(raw, at, line))
        if (Belongs(line, prefix))
            return true;
    return false;
}

inline void Append(std::string &text, const std::string &line)
{
    if (!text.empty() && text[text.size() - 1] != '\n')
        text += '\n';
    text += line;
}

// Unseen profiles inherit the old console look once, rather than inheriting
// the last signed-in user's look. Existing snapshots replace, not overlay,
// the defaults: a theme omitting an old accent really resets that accent.
inline std::string View(const std::string &raw, const std::string &prefix, LookKey isLook)
{
    const bool saved = Has(raw, prefix);
    std::string result, look, line;
    size_t at = 0;
    while (Next(raw, at, line))
    {
        if (Scoped(line))
        {
            if (saved && Belongs(line, prefix))
            {
                const std::string value = line.substr(prefix.size());
                if (isLook(value.c_str()))
                    Append(look, value);
            }
        }
        else if (!saved || !isLook(line.c_str()))
            Append(result, line);
    }
    if (!look.empty())
        Append(result, look);
    return result;
}

// Reconstitute raw settings after a normal settings writer changes the
// effective view. Shared keys still go to the console, and other people's
// snapshots (including unknown future fields) are preserved.
inline std::string Merge(const std::string &raw, const std::string &view,
                         const std::string &prefix, LookKey isLook)
{
    std::string result, line;
    size_t at = 0;
    while (Next(view, at, line))
        if (!Scoped(line) && (prefix.empty() || !isLook(line.c_str())))
            Append(result, line);
    at = 0;
    while (Next(raw, at, line))
        if ((Scoped(line) && !Belongs(line, prefix)) ||
            (!prefix.empty() && !Scoped(line) && isLook(line.c_str())))
            Append(result, line);

    if (!prefix.empty())
    {
        Append(result, prefix + "\n");
        at = 0;
        while (Next(view, at, line))
            if (isLook(line.c_str()))
                Append(result, prefix + line);
    }
    return result;
}
} // namespace ProfileLook
#endif
