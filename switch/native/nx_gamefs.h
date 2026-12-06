/* mkxp-z NX native: the game's archive as the "game:" device (nx_gamefs.c). */
#pragma once
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Mounts archive (a .mkxpz/.zip, or a folder) and the overlay folder above
 * it in PhysFS, and registers "game:". Returns 0 on success. */
int nx_gamefs_mount(const char *archive, const char *overlay, const char *argv0);
/* 1 once mounted: mkxp-z's FileSystem then keeps this PhysFS search path. */
int nx_gamefs_mounted(void);
/* Picks the first game (by name) in sdmc:/mkxp/games: a folder is used as it
 * is, a .mkxpz/.zip is mounted as game:/ with its overlay in
 * sdmc:/mkxp/native/saves/<name>/ (folders without Game.ini are skipped). Writes the folder to run in data_dir. */
int nx_game_select(const char *argv0, char *data_dir, size_t n);
/* The playable entries of sdmc:/mkxp/games (folders with Game.ini, .mkxpz,
 * .zip), sorted, each malloc'd; returns their count (at most max). */
size_t nx_game_list(char **out, size_t max);
/* Opens the entry name of sdmc:/mkxp/games as nx_game_select does. */
int nx_game_open(const char *argv0, const char *name, char *data_dir, size_t n);

#ifdef __cplusplus
}
#endif
