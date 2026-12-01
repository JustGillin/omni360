/*
FILE : ConsoleModel.cpp
PROJECT : Omni360
DESCRIPTION : Which Xbox 360 this is - see ConsoleModel.h.
*/

#include <xtl.h>
#include <winsockx.h>
#include <string.h>

#include "ConsoleModel.h"
#include "OutputConsole.h"

extern "C" VOID HalSendSMCMessage(LPVOID input, LPVOID output);

#define SMC_QUERY_VERSION 0x12

static volatile LONG g_asked = 0; // 0 not yet, 1 asking, 2 known
static ConsoleBoard g_board = BOARD_UNKNOWN;

// The reply's second byte names the board in its top four bits: 1 Xenon,
// 2 Zephyr, 3 Falcon, 4 Jasper, 5 Trinity, 6 Corona, 7 Winchester. The two
// after it are the SMC's own version. A Trinity answered 12 51 03 01
// (2026-12-01).
static ConsoleBoard AskSmc()
{
    unsigned char request[16];
    unsigned char reply[16];
    memset(request, 0, sizeof(request));
    memset(reply, 0, sizeof(reply));
    request[0] = SMC_QUERY_VERSION;
    HalSendSMCMessage(request, reply);
    dprintf("[console] SMC version reply: %02X %02X %02X %02X %02X %02X\n", reply[0], reply[1], reply[2], reply[3],
            reply[4], reply[5]);
    if (reply[0] != SMC_QUERY_VERSION)
        return BOARD_UNKNOWN;
    switch (reply[1] >> 4)
    {
    case 1: return BOARD_XENON;
    case 2: return BOARD_ZEPHYR;
    case 3: return BOARD_FALCON;
    case 4: return BOARD_JASPER;
    case 5: return BOARD_TRINITY;
    case 6: return BOARD_CORONA;
    case 7: return BOARD_WINCHESTER;
    default: return BOARD_UNKNOWN;
    }
}

ConsoleBoard GetConsoleBoard()
{
    if (g_asked == 2)
        return g_board;
    if (InterlockedCompareExchange(&g_asked, 1, 0) == 0)
    {
        g_board = AskSmc();
        dprintf("[console] board: %s\n", g_board == BOARD_UNKNOWN ? "unknown" : ConsoleBoardName(g_board));
        g_asked = 2;
        return g_board;
    }
    while (g_asked != 2)
        Sleep(1);
    return g_board;
}

const char *ConsoleBoardName(ConsoleBoard board)
{
    switch (board)
    {
    case BOARD_XENON: return "Xenon";
    case BOARD_ZEPHYR: return "Zephyr";
    case BOARD_FALCON: return "Falcon";
    case BOARD_JASPER: return "Jasper";
    case BOARD_TRINITY: return "Trinity";
    case BOARD_CORONA: return "Corona";
    case BOARD_WINCHESTER: return "Winchester";
    default: return "";
    }
}

bool ConsoleIsSlimOrE(ConsoleBoard board)
{
    return board == BOARD_TRINITY || board == BOARD_CORONA || board == BOARD_WINCHESTER;
}

bool OnWifiNow()
{
    const DWORD link = XNetGetEthernetLinkStatus();
    return (link & XNET_ETHERNET_LINK_ACTIVE) && (link & XNET_ETHERNET_LINK_WIRELESS);
}

bool OnBuiltInWifiNow()
{
    return OnWifiNow() && ConsoleIsSlimOrE(GetConsoleBoard());
}
