#ifndef FTP_SERVER_H
#define FTP_SERVER_H

#include <stddef.h>

// ---------------------------------------------------------------------------
// An FTP server for the console's drives
// ---------------------------------------------------------------------------
//
// While Omni360 is open and the setting is on, a PC on the same network can
// connect to ftp://<the console's address> with FileZilla, Windows Explorer
// or any FTP client and copy files both ways - what Aurora's FTP does.
//
// The top level lists the drives - Hdd1, HddX, Usb0 to Usb2, the memory unit
// slots Mu0 and Mu1, built-in memory as OnBoardMU and the disc as Dvd, each
// only while it's there to read, and Game, the folder Omni360 runs from - and
// everything under them is the drive as it is. Passive mode only (PASV and
// EPSV), which is what every current client uses by default; REST resumes a
// transfer either way.
//
// Signing in takes a username and password, xboxftp and xboxftp unless
// settings.txt says otherwise - the same as Aurora's, so a client already set
// up for it works as it is. That keeps a passer-by off the drive on a shared
// network; it is no protection beyond that - FTP sends both in the clear.
//
// SITE REBOOT restarts the console and SITE EXEC <file> starts a program from
// Hdd1, a USB drive or a memory unit, for someone working on the console from
// a PC. Both end Omni360, so they only leave a request here: the main loop
// takes it and leaves as its Exit menu does, with the downloads and installs
// stopped first.
// It isn't taken while a message or menu is open over the page, and a second
// request before then replaces the first.

#define FTP_PORT 21
#define FTP_REQUEST_PATH_SIZE 512

enum FtpRequest
{
    FTP_REQUEST_NONE,
    FTP_REQUEST_REBOOT,
    FTP_REQUEST_EXEC
};

// Starts listening, on a thread of its own. Safe to call again after
// StopFtpServer. False if the thread couldn't start.
bool StartFtpServer(const char *user, const char *password);

// Stops listening and ends every connection - a transfer in progress is cut
// off, as closing the app would. Waits up to timeoutMs for the threads.
void StopFtpServer(unsigned long timeoutMs);

bool FtpServerRunning();

// What a client asked for since the last call, once. path is only filled in,
// with the console's path of the file, for FTP_REQUEST_EXEC.
FtpRequest TakeFtpRequest(char *path, size_t pathSize);

// Connections open now, for Settings' row.
int FtpClientCount();

#endif
