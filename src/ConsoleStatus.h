#ifndef CONSOLE_STATUS_H
#define CONSOLE_STATUS_H

// Console Status: live queue, speeds and activity on the helper page.
// This feature idea came from IDIR54.
//
// A worker posts Omni360's current phase, queue and download speed to the
// paired helper every few seconds, off the UI thread.

void StartConsoleStatus();
void SetConsoleStatusRescanning(bool rescanning);

#endif
