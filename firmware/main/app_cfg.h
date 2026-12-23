/*
 * Small settings of the apps on the SD card, next to what they belong to:
 * CardputerIDE/config/<app>.txt, one "key = value" line each (app_cfg.c).
 * Settings of the Cardputer itself (Wi-Fi, display, time zone...) stay in NVS
 * (and settings_backup.c copies them to the card).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>

/** The value of key, false if there is none (no card, no file, no such key). */
bool appcfg_get(const char *app, const char *key, char *out, size_t n);
int appcfg_get_int(const char *app, const char *key, int def);
/** Write key (one line, no newlines); false if the card can't be written. */
bool appcfg_set(const char *app, const char *key, const char *val);
bool appcfg_set_int(const char *app, const char *key, int v);
/** Once: move the app settings that older versions kept in NVS to the card. */
void appcfg_migrate(void);
