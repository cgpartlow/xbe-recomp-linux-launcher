/* Steam's list of non-Steam games: finding the player's, and adding one with its artwork. */
#pragma once
#include <stdbool.h>
#include "util.h"

/* The config folder of the account that used Steam last; false if there is none */
bool steam_config_dir(char *out);
/* The number Steam knows a game of ours by: always the same for the same id */
unsigned steam_appid(const char *id);
/* Adds the game to shortcuts.vdf, or brings its entry up to date (launch options stay). The file as it was is kept as
 * shortcuts.vdf.bak. False, and nothing changed, if it can't be read as what it should be. */
bool steam_add(const char *config, unsigned appid, const char *name, const char *exe, const char *dir, const char *icon);
/* Takes it out again; true if it wasn't there */
bool steam_remove(const char *config, unsigned appid);
/* exe (may be NULL): the program its entry starts, "" if it isn't there */
bool steam_has(const char *config, unsigned appid, char *exe);
/* Where one of a game's pictures goes, without its extension. kind: "p" (portrait), "" (wide), "_hero", "_logo",
 * "_icon". True if there is one already: put there by the player or before. */
bool steam_art(const char *config, unsigned appid, const char *kind, char *out);
