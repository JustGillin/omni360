#ifndef OMNI360_TRAINER_MENU_H
#define OMNI360_TRAINER_MENU_H

// Issue #101: the in-game trainer menu. A worker thread watches the configured
// button pair while a game with a loaded trainer is running and opens the
// console's own message box on it, so the game's input is held by the dialog
// and every cheat can be turned on or off through the trainer's live table.
// Settings -> General -> Xbox Guide -> Trainer menu shortcut picks the pair
// ("trainer-menu: " in settings.txt), Back + Start unless changed. Turned off,
// nothing is watched.

void TrainerMenuStart(void);

#endif
