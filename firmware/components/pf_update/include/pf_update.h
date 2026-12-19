#pragma once
/*
 * Updates from the internet (GitHub Pages mirror of the latest release):
 *   <base>/manifest.json   {"version", "firmware": {...}, "www": [{"file","size","sha256"}...]}
 *   <base>/cardputer_ide.bin, <base>/www/<file>
 * - SD skeleton (CardputerIDE/src, CardputerIDE/apps, CardputerIDE/ide, CardputerIDE/www) is created at start.
 * - When Wi-Fi gets an address and the web IDE on the SD card is missing or older
 *   than this firmware, it is downloaded by itself.
 * - Firmware: over the air into the other slot (rollback if it does not start).
 */
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PF_UPDATE_BASE_URL "https://jeongwoo0427.github.io/cardputer_ide/latest"
#define PF_WWW_DIR         "/sdcard/CardputerIDE/www"

typedef enum {
    PF_UPD_IDLE = 0,
    PF_UPD_CHECKING,
    PF_UPD_DOWNLOADING,
    PF_UPD_DONE,          /* last job finished fine (see msg) */
    PF_UPD_ERROR,         /* last job failed (see msg) */
} pf_upd_state_t;

typedef struct {
    pf_upd_state_t state;
    bool checked;             /* latest[] is valid */
    char latest[24];          /* newest release version */
    char current[24];         /* running firmware */
    char www[24];             /* web IDE version on the SD card ("" = none) */
    bool fw_newer;            /* latest > current */
    bool www_stale;           /* IDE missing or != latest */
    char what[24];            /* file being downloaded */
    uint32_t done, total;     /* bytes of the current job */
    bool reboot_pending;      /* firmware written; restarting soon */
    char msg[64];
} pf_update_status_t;

enum { PF_UPD_CHECK = 1, PF_UPD_WWW = 2, PF_UPD_FW = 4 };

/** Make the SD skeleton and start the update worker (call after pf_net_start). */
esp_err_t pf_update_start(void);
/** Queue a job: PF_UPD_CHECK, PF_UPD_WWW, PF_UPD_FW (bits; WWW/FW imply a check). */
esp_err_t pf_update_request(int what);
void pf_update_get_status(pf_update_status_t *out);
/** -1, 0, 1 comparing "1.2.3" style versions (suffixes after '-' ignored). */
int pf_update_vercmp(const char *a, const char *b);

#ifdef __cplusplus
}
#endif
