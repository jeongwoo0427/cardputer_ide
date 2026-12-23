/* The device's settings copied to the SD card and restored after a reinstall (settings_backup.c). */
#pragma once

/** At boot, after the SD card and before anything reads the settings. */
void settings_backup_restore(void);
/** Back up now, then whenever a setting changes (checked every 30 s). */
void settings_backup_start(void);
