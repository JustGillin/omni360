// Checks how FtpServer.cpp reads a SITE command. Run with run_test.sh.
#include "../../src/FtpSite.h"
#include <stdio.h>

static int failures = 0;

static void Check(const char *typed, FtpSiteCommand command, const char *rest)
{
    const FtpSiteLine line = ParseFtpSite(typed);
    if (line.command != command || strcmp(line.rest, rest) != 0)
    {
        printf("\"%s\": got %d \"%s\", expected %d \"%s\"\n", typed, line.command, line.rest, command, rest);
        ++failures;
    }
}

int main()
{
    Check("REBOOT", FTP_SITE_REBOOT, "");
    Check("reboot", FTP_SITE_REBOOT, "");
    Check("REBOOT  ", FTP_SITE_REBOOT, "");
    Check("REBOOT now", FTP_SITE_UNKNOWN, "now"); // nothing restarts on a line that isn't understood
    Check("REBOOTED", FTP_SITE_UNKNOWN, "");
    Check("EXEC /Hdd1/Homebrew/Some App/default.xex", FTP_SITE_EXEC, "/Hdd1/Homebrew/Some App/default.xex");
    Check("Exec   default.xex", FTP_SITE_EXEC, "default.xex");
    Check("EXEC", FTP_SITE_EXEC, "");
    Check("EXECUTE x.xex", FTP_SITE_UNKNOWN, "x.xex");
    Check("HELP", FTP_SITE_HELP, "");
    Check("CHMOD 755 x", FTP_SITE_UNKNOWN, "755 x");
    Check("", FTP_SITE_UNKNOWN, "");
    printf("%d failures\n", failures);
    return failures != 0;
}
