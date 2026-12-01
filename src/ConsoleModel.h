#ifndef CONSOLE_MODEL_H
#define CONSOLE_MODEL_H

// ---------------------------------------------------------------------------
// Which Xbox 360 this is, from its system controller
// ---------------------------------------------------------------------------
//
// The SMC's version (command 0x12) names the motherboard, and the board names
// the model. What matters to downloads: the 360 S and E have Wi-Fi built in,
// and it's 2.4 GHz only - one Trinity did 2 MB/s on it against 11 MB/s on a
// cable, though the signal decides. The original 360 has no Wi-Fi of its own; its adapters plug in, and
// some of them are dual-band.

enum ConsoleBoard
{
    BOARD_UNKNOWN,
    BOARD_XENON,
    BOARD_ZEPHYR,
    BOARD_FALCON,
    BOARD_JASPER,
    BOARD_TRINITY,
    BOARD_CORONA,
    BOARD_WINCHESTER
};

// Asked once, then remembered. The raw reply goes to the log the first time.
ConsoleBoard GetConsoleBoard();

// "Corona", for the log and the speed test; "" when unknown.
const char *ConsoleBoardName(ConsoleBoard board);

// The 360 S or E: Wi-Fi built in, 2.4 GHz only.
bool ConsoleIsSlimOrE(ConsoleBoard board);

// On Wi-Fi right now, from the network link.
bool OnWifiNow();

// On a 360 S or E's built-in Wi-Fi right now: downloads are usually much slower than on a cable.
bool OnBuiltInWifiNow();

#endif
