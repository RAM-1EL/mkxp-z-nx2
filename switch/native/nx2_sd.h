/* mkxp-z NX2: the SD card layout, config.ini and the button-to-key mapping
 * (nx2_sd.c).
 *
 *   sdmc:/mkxp/games/          games: folders with Game.ini, .mkxpz, .zip
 *   sdmc:/mkxp/fonts/          fonts shared by every game
 *   sdmc:/mkxp/saves/<game>/   each game's writes (saves, settings)
 *   sdmc:/mkxp/config.ini      options and button mappings
 *   sdmc:/mkxp/logs/           mkxp.log, mkxp-err.log and the previous run's
 *   sdmc:/mkxp/system/nx2/     NX2's own files (preload scripts, last game)
 */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define NX2_ROOT "sdmc:/mkxp"
#define NX2_GAMES NX2_ROOT "/games"
#define NX2_FONTS NX2_ROOT "/fonts"
#define NX2_SAVES NX2_ROOT "/saves"
#define NX2_LOGS NX2_ROOT "/logs"
#define NX2_SYSTEM NX2_ROOT "/system/nx2"
#define NX2_CONFIG NX2_ROOT "/config.ini"

typedef struct {
	char scaling[16]; /* sharp | linear | nearest | bicubic | lanczos | integer */
	int yjit;         /* 1: on */
	int trace;        /* 1: nx_trace.rb and the compiled-scripts log */
	char menu[16];    /* button opening the key menu ("MINUS"), "" for none */
} Nx2Options;

/* Creates the folders (before the logs are opened). */
void nx2_prepare(void);
/* Moves what the "native" builds left in sdmc:/mkxp/native/ to the layout
 * above (saves, last game, options), then removes that folder's own files.
 * Nothing of the games' data is deleted. Logs to stderr. */
void nx2_migrate(void);
/* config.ini's options (written with defaults when missing). */
const Nx2Options *nx2_options(void);

/* Button mapping for one game: [keys] then [keys.<game>] of config.ini
 * (game = the entry's name without .mkxpz/.zip). Buttons: A B X Y L R ZL ZR
 * PLUS MINUS LSTICK RSTICK UP DOWN LEFT RIGHT. Keys: SDL key names
 * (F1..F12, Escape, Return, Space, Tab, Backspace, Left Shift, Left Ctrl,
 * Left Alt, A..Z, 0..9...). */
void nx2_keymap_load(const char *game);
size_t nx2_keymap_count(void);
const char *nx2_keymap_button(size_t i);
const char *nx2_keymap_key(size_t i);
/* The game nx2_keymap_load was given. */
const char *nx2_game(void);
/* Sets (key) or removes (key NULL or "") one button of the current game's
 * mapping and saves it in config.ini's [keys.<game>]; a button mapped in
 * [keys] is removed with "BUTTON = none". 0 on success. */
int nx2_keymap_save(const char *button, const char *key);

/* F12: Essentials games restart the whole program on F12 (208_Additional.rb
 * "F12 soft-resetting fix": Thread.new { system("Game") }; exit), so NX2
 * relaunches itself straight into the same game. nx2_set_launch records the
 * NRO path and the games/ entry; nx2_restart asks hbloader to start the NRO
 * again with --nx2-game=<entry> (0) or fails when it cannot (-1). */
void nx2_set_launch(const char *nro, const char *entry);
int nx2_restart(void);
/* The key menu's "back to the game list": hbloader starts the NRO again
 * without --nx2-game, so the selection screen shows (0), or -1. */
int nx2_restart_menu(void);
/* The --nx2-game=<entry> argument, or NULL. */
const char *nx2_launch_arg(int argc, char **argv);

#ifdef __cplusplus
}
#endif
