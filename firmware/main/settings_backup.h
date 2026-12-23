/* The device's settings copied to the SD card and restored after a reinstall (settings_backup.c). */
#pragma once

/** At boot, before anything reads the settings: start NVS. If it can't be read (another
 *  firmware's format, or full), it is erased; *reset says so. Returns false if NVS is unusable. */
bool settings_nvs_start(bool *reset);
/** After settings_nvs_start and the SD card: if the device has no settings at all, put them
 *  back from the SD card. Returns how many. */
int settings_backup_restore(void);
/** Back up now, then whenever a setting changes (checked every 30 s). */
void settings_backup_start(void);
