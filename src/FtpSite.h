#ifndef FTP_SITE_H
#define FTP_SITE_H

#include <string.h>

// What follows SITE on the FTP server's control connection. Nothing here needs
// the console, so tools/test_ftp_site checks it on a PC.

enum FtpSiteCommand
{
    FTP_SITE_UNKNOWN,
    FTP_SITE_HELP,
    FTP_SITE_REBOOT, // restart the console
    FTP_SITE_EXEC    // end Omni360 and start the file named after it
};

struct FtpSiteLine
{
    FtpSiteCommand command;
    const char *rest; // what came after the command's name, inside the line parsed
};

// Whether the length characters at typed are name, in either case. name is
// upper-case letters.
inline bool FtpSiteNameIs(const char *typed, size_t length, const char *name)
{
    if (length != strlen(name))
        return false;
    for (size_t i = 0; i < length; ++i)
    {
        const char c = typed[i];
        if ((c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c) != name[i])
            return false;
    }
    return true;
}

inline FtpSiteLine ParseFtpSite(const char *line)
{
    const size_t length = strcspn(line, " ");
    FtpSiteLine parsed = { FTP_SITE_UNKNOWN, line + length };
    parsed.rest += strspn(parsed.rest, " ");

    const bool alone = parsed.rest[0] == '\0';
    if (alone && FtpSiteNameIs(line, length, "HELP"))
        parsed.command = FTP_SITE_HELP;
    else if (alone && FtpSiteNameIs(line, length, "REBOOT"))
        parsed.command = FTP_SITE_REBOOT;
    else if (FtpSiteNameIs(line, length, "EXEC"))
        parsed.command = FTP_SITE_EXEC;
    return parsed;
}

#endif
