/*
 * Tools > Bluetooth (BLE, NimBLE): scanner, keyboard (HID over GATT), serial
 * (Nordic UART service). The stack is started when a tool opens and stopped when it
 * closes, so Bluetooth uses no memory the rest of the time.
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "pf_board.h"
#include "ui_priv.h"
#include "ui_tools.h"

/* NimBLE structs have a "status" member: use the function name, not the short macro */
#undef status
#define ui_say ui_status

static const char *TAG = "tools_ble";

/* ---------- stack on / off ---------- */

static volatile bool s_synced;
static uint8_t s_own_addr_type;

static void on_sync(void)
{
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    s_synced = true;
}

static void on_reset(int reason)
{
    ESP_LOGW(TAG, "host reset %d", reason);
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* gatt: services to add before the host starts (NULL for none) */
static bool ble_up(const struct ble_gatt_svc_def *gatt, const char *name, uint16_t appearance)
{
    s_synced = false;
    if (nimble_port_init() != ESP_OK) {
        return false;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 0;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (gatt && (ble_gatts_count_cfg(gatt) != 0 || ble_gatts_add_svcs(gatt) != 0)) {
        nimble_port_deinit();
        return false;
    }
    ble_svc_gap_device_name_set(name);
    ble_svc_gap_device_appearance_set(appearance);
    nimble_port_freertos_init(host_task);
    for (int i = 0; i < 50 && !s_synced; i++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return s_synced;
}

static void ble_down(void)
{
    if (nimble_port_stop() == 0) {
        nimble_port_deinit();
    }
    s_synced = false;
}

static bool ble_start_or_say(const struct ble_gatt_svc_def *gatt, const char *name, uint16_t app, const char *ttl)
{
    title(ttl);
    clear_body();
    ui_say(C_WARN, "Starting Bluetooth...");
    if (ble_up(gatt, name, app)) {
        ui_say(C_DIM, "");
        return true;
    }
    ble_down();
    const char *l[] = {"Bluetooth did not start", "", "Not enough memory?"};
    message(ttl, l, 3, C_ERR);
    return false;
}

/* ---------- scanner ---------- */

#define BLE_MAX 32
typedef struct {
    ble_addr_t addr;
    int8_t rssi;
    char name[20];
    uint16_t company;           /* 0xFFFF: none */
    uint8_t kind;               /* 0 plain, 1 iBeacon, 2 Eddystone */
    int64_t seen;
} bdev_t;

static bdev_t *s_dev;
static int s_ndev;
static portMUX_TYPE s_dev_mux = portMUX_INITIALIZER_UNLOCKED;

static int scan_event(struct ble_gap_event *ev, void *arg)
{
    if (ev->type != BLE_GAP_EVENT_DISC) {
        return 0;
    }
    const struct ble_gap_disc_desc *d = &ev->disc;
    struct ble_hs_adv_fields f;
    bool parsed = ble_hs_adv_parse_fields(&f, d->data, d->length_data) == 0;
    taskENTER_CRITICAL(&s_dev_mux);
    int i;
    for (i = 0; i < s_ndev; i++) {
        if (ble_addr_cmp(&s_dev[i].addr, &d->addr) == 0) {
            break;
        }
    }
    if (i == s_ndev && s_ndev < BLE_MAX) {
        memset(&s_dev[i], 0, sizeof(bdev_t));
        s_dev[i].addr = d->addr;
        s_dev[i].company = 0xFFFF;
        s_ndev++;
    }
    if (i < s_ndev) {
        bdev_t *b = &s_dev[i];
        b->rssi = d->rssi;
        b->seen = esp_timer_get_time();
        if (parsed && f.name && f.name_len && !b->name[0]) {
            int n = f.name_len < sizeof(b->name) - 1 ? f.name_len : sizeof(b->name) - 1;
            memcpy(b->name, f.name, n);
            b->name[n] = '\0';
        }
        if (parsed && f.mfg_data && f.mfg_data_len >= 2) {
            b->company = f.mfg_data[0] | (f.mfg_data[1] << 8);
            if (b->company == 0x004C && f.mfg_data_len >= 4 && f.mfg_data[2] == 0x02 && f.mfg_data[3] == 0x15) {
                b->kind = 1;
            }
        }
        if (parsed) {
            for (int k = 0; k < f.num_uuids16; k++) {
                if (ble_uuid_u16(&f.uuids16[k].u) == 0xFEAA) {
                    b->kind = 2;
                }
            }
        }
    }
    taskEXIT_CRITICAL(&s_dev_mux);
    return 0;
}

static const char *company(uint16_t c)
{
    switch (c) {
    case 0x004C: return "Apple";
    case 0x0006: return "Microsoft";
    case 0x0075: return "Samsung";
    case 0x00E0: return "Google";
    case 0x0157: return "Huami";
    case 0x02E5: return "Espressif";
    case 0x0059: return "Nordic";
    case 0x0087: return "Garmin";
    case 0x038F: return "Xiaomi";
    case 0x0171: return "Amazon";
    default: return NULL;
    }
}

static char (*s_rows)[PF_UI_COLS + 1];
static const char **s_items;
static int s_nitems;

static int dev_cmp(const void *a, const void *b)
{
    return ((const bdev_t *)b)->rssi - ((const bdev_t *)a)->rssi;
}

static void scan_rows(void)
{
    bdev_t *copy = malloc(BLE_MAX * sizeof(bdev_t));
    if (!copy) {
        return;
    }
    taskENTER_CRITICAL(&s_dev_mux);
    int n = s_ndev;
    memcpy(copy, s_dev, n * sizeof(bdev_t));
    taskEXIT_CRITICAL(&s_dev_mux);
    qsort(copy, n, sizeof(bdev_t), dev_cmp);
    snprintf(s_rows[0], sizeof(s_rows[0]), "\x01%d device%s%*s dBm", n, n == 1 ? "" : "s", n == 1 ? 16 : 15, "");
    s_items[0] = s_rows[0];
    for (int i = 0; i < n; i++) {
        const bdev_t *b = &copy[i];
        char nm[24];
        const char *co = company(b->company);
        if (b->name[0]) {
            snprintf(nm, sizeof(nm), "%s", b->name);
        } else if (b->kind == 1) {
            snprintf(nm, sizeof(nm), "iBeacon");
        } else if (b->kind == 2) {
            snprintf(nm, sizeof(nm), "Eddystone");
        } else if (co) {
            snprintf(nm, sizeof(nm), "(%s)", co);
        } else {
            snprintf(nm, sizeof(nm), "%02X:%02X:%02X:%02X", b->addr.val[3], b->addr.val[2], b->addr.val[1],
                     b->addr.val[0]);
        }
        bool old = esp_timer_get_time() - b->seen > 10000000;
        snprintf(s_rows[i + 1], sizeof(s_rows[i + 1]), "%s%-23.23s %4d", old ? "\x03" : "", nm, b->rssi);
        s_items[i + 1] = s_rows[i + 1];
    }
    s_nitems = n + 1;
    free(copy);
}

static void scan_refresh(void)
{
    int before = s_nitems;
    scan_rows();
    (void)before;
    ui_list_dirty();
}

void tool_ble_scan(void)
{
    s_dev = calloc(BLE_MAX, sizeof(bdev_t));
    s_rows = calloc(BLE_MAX + 1, sizeof(*s_rows));
    s_items = calloc(BLE_MAX + 1, sizeof(char *));
    s_ndev = 0;
    if (!s_dev || !s_rows || !s_items) {
        goto out;
    }
    if (!ble_start_or_say(NULL, "CardputerIDE", 0, "BLE scanner")) {
        goto out;
    }
    struct ble_gap_disc_params dp = {.passive = 0, .filter_duplicates = 0, .itvl = 0x50, .window = 0x30};
    if (ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &dp, scan_event, NULL) != 0) {
        const char *l[] = {"Could not start the scan"};
        message("BLE scanner", l, 1, C_ERR);
        ble_down();
        goto out;
    }
    int sel = 1;
    scan_rows();
    while (1) {
        /* the list grows while it is open: list_menu reads the count each redraw */
        ui_list_count_ptr(&s_nitems);
        int pick = list_menu("BLE scanner", s_items, s_nitems, &sel, " Grey: not heard for 10 s  Esc", scan_refresh);
        if (pick < 0) {
            break;
        }
    }
    ble_gap_disc_cancel();
    ble_down();
out:
    free(s_dev);
    free(s_rows);
    free(s_items);
    s_dev = NULL;
    s_rows = NULL;
    s_items = NULL;
}

/* ---------- keyboard: HID over GATT ---------- */

static const uint8_t HID_MAP[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,          /* keyboard, report id 1 */
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,   /* modifiers */
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                      /* reserved */
    0x95, 0x05, 0x75, 0x01, 0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x91, 0x02,   /* LEDs */
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01,
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07, 0x19, 0x00, 0x29, 0x65, 0x81, 0x00,   /* 6 keys */
    0xC0,
};
static const uint8_t HID_INFO[] = {0x11, 0x01, 0x00, 0x02};     /* HID 1.11, normally connectable */
static const uint8_t PNP_ID[] = {0x02, 0x3A, 0x30, 0x00, 0x40, 0x00, 0x01};   /* USB VID 0x303A (Espressif) */
static const uint8_t RPT_REF_IN[] = {0x01, 0x01};
static const uint8_t RPT_REF_OUT[] = {0x01, 0x02};

static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_in_handle;
static uint8_t s_proto = 1;
static volatile bool s_subscribed, s_encrypted;
static volatile int s_kb_state;   /* 0 advertising, 1 connected */

static int chr_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    const uint8_t *val = NULL;
    size_t len = 0;
    uint8_t zero8[8] = {0}, batt;
    switch ((intptr_t)arg) {
    case 1: val = HID_MAP; len = sizeof(HID_MAP); break;
    case 2: val = HID_INFO; len = sizeof(HID_INFO); break;
    case 3: val = &s_proto; len = 1; break;
    case 4: val = zero8; len = 8; break;              /* input report */
    case 5: val = zero8; len = 1; break;              /* output (LEDs) */
    case 6: val = PNP_ID; len = sizeof(PNP_ID); break;
    case 7: val = (const uint8_t *)"M5Stack"; len = 7; break;
    case 8: {
        pf_battery_t b;
        pf_board_battery(&b);
        batt = b.present ? (uint8_t)b.pct : 100;
        val = &batt;
        len = 1;
        break;
    }
    default: break;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR || ctxt->op == BLE_GATT_ACCESS_OP_READ_DSC) {
        return os_mbuf_append(ctxt->om, val, len) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && (intptr_t)arg == 3 && OS_MBUF_PKTLEN(ctxt->om) == 1) {
        os_mbuf_copydata(ctxt->om, 0, 1, &s_proto);
    }
    return 0;
}

static int dsc_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    const uint8_t *v = (intptr_t)arg == 1 ? RPT_REF_IN : RPT_REF_OUT;
    return os_mbuf_append(ctxt->om, v, 2) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static const struct ble_gatt_svc_def HID_SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180A),                    /* device information */
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A50), .access_cb = chr_access, .arg = (void *)6, .flags = BLE_GATT_CHR_F_READ},
            {.uuid = BLE_UUID16_DECLARE(0x2A29), .access_cb = chr_access, .arg = (void *)7, .flags = BLE_GATT_CHR_F_READ},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180F),                    /* battery */
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A19), .access_cb = chr_access, .arg = (void *)8,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY},
            {0},
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x1812),                    /* HID */
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = BLE_UUID16_DECLARE(0x2A4B), .access_cb = chr_access, .arg = (void *)1,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC},
            {.uuid = BLE_UUID16_DECLARE(0x2A4A), .access_cb = chr_access, .arg = (void *)2, .flags = BLE_GATT_CHR_F_READ},
            {.uuid = BLE_UUID16_DECLARE(0x2A4C), .access_cb = chr_access, .arg = (void *)0,
             .flags = BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = BLE_UUID16_DECLARE(0x2A4E), .access_cb = chr_access, .arg = (void *)3,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = chr_access, .arg = (void *)4,
             .val_handle = &s_in_handle,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC,
             .descriptors = (struct ble_gatt_dsc_def[]){
                 {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = BLE_ATT_F_READ, .access_cb = dsc_access, .arg = (void *)1},
                 {0},
             }},
            {.uuid = BLE_UUID16_DECLARE(0x2A4D), .access_cb = chr_access, .arg = (void *)5,
             .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC,
             .descriptors = (struct ble_gatt_dsc_def[]){
                 {.uuid = BLE_UUID16_DECLARE(0x2908), .att_flags = BLE_ATT_F_READ, .access_cb = dsc_access, .arg = (void *)2},
                 {0},
             }},
            {0},
        },
    },
    {0},
};

static int gap_event(struct ble_gap_event *ev, void *arg);

static void advertise(const ble_uuid16_t *uuid, uint16_t appearance, const char *name, void *arg)
{
    struct ble_hs_adv_fields f = {0};
    f.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    f.appearance = appearance;
    f.appearance_is_present = appearance != 0;
    if (uuid) {
        f.uuids16 = uuid;
        f.num_uuids16 = 1;
        f.uuids16_is_complete = 1;
    }
    f.name = (const uint8_t *)name;
    f.name_len = strlen(name);
    f.name_is_complete = 1;
    ble_gap_adv_set_fields(&f);
    struct ble_gap_adv_params ap = {.conn_mode = BLE_GAP_CONN_MODE_UND, .disc_mode = BLE_GAP_DISC_MODE_GEN};
    ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &ap, gap_event, arg);
}

/* arg: 1 = keyboard, 2 = serial */
static int gap_event(struct ble_gap_event *ev, void *arg)
{
    switch (ev->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (ev->connect.status == 0) {
            s_conn = ev->connect.conn_handle;
            s_kb_state = 1;
            if ((intptr_t)arg == 1) {
                ble_gap_security_initiate(s_conn);         /* HID wants an encrypted link */
            }
        } else {
            s_kb_state = 0;
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_subscribed = false;
        s_encrypted = false;
        s_kb_state = 0;
        break;
    case BLE_GAP_EVENT_ADV_COMPLETE:
        s_kb_state = 0;
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (ev->subscribe.cur_notify) {
            s_subscribed = true;
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        s_encrypted = ev->enc_change.status == 0;
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        /* the host forgot us: drop the old bond and pair again */
        struct ble_gap_conn_desc d;
        if (ble_gap_conn_find(ev->repeat_pairing.conn_handle, &d) == 0) {
            ble_store_util_delete_peer(&d.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    return 0;
}

/* ASCII / key -> HID usage + shift */
static bool hid_code(const pf_key_t *k, uint8_t *code, uint8_t *mod)
{
    static const char SHIFTED[] = "!@#$%^&*()";
    int c = k->key;
    *mod = 0;
    if (k->mods & PF_MOD_CTRL) {
        *mod |= 0x01;
    }
    if (k->mods & PF_MOD_ALT) {
        *mod |= 0x04;
    }
    if (k->mods & PF_MOD_OPT) {
        *mod |= 0x08;                                  /* GUI: cmd / win */
    }
    if (c >= 'a' && c <= 'z') {
        *code = 0x04 + (c - 'a');
    } else if (c >= 'A' && c <= 'Z') {
        *code = 0x04 + (c - 'A');
        *mod |= 0x02;
    } else if (c >= '1' && c <= '9') {
        *code = 0x1E + (c - '1');
    } else if (c == '0') {
        *code = 0x27;
    } else if (strchr(SHIFTED, c) && c) {
        *code = 0x1E + (int)(strchr(SHIFTED, c) - SHIFTED);
        *code = c == ')' ? 0x27 : *code;
        *mod |= 0x02;
    } else {
        static const char *const PLAIN = " -=[]\\;'`,./";
        static const char *const SHIFT = " _+{}|:\"~<>?";
        static const uint8_t CODES[] = {0x2C, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38};
        const char *p = c ? strchr(PLAIN, c) : NULL;
        const char *q = c ? strchr(SHIFT, c) : NULL;
        if (p && c != ' ') {
            *code = CODES[p - PLAIN];
        } else if (c == ' ') {
            *code = 0x2C;
        } else if (q) {
            *code = CODES[q - SHIFT];
            *mod |= 0x02;
        } else {
            switch (c) {
            case PF_KEY_ENTER: *code = 0x28; break;
            case PF_KEY_ESC: *code = 0x29; break;
            case PF_KEY_BACKSPACE: *code = 0x2A; break;
            case PF_KEY_TAB: *code = 0x2B; break;
            case PF_KEY_DELETE: *code = 0x4C; break;
            case PF_KEY_RIGHT: *code = 0x4F; break;
            case PF_KEY_LEFT: *code = 0x50; break;
            case PF_KEY_DOWN: *code = 0x51; break;
            case PF_KEY_UP: *code = 0x52; break;
            default:
                if (c >= PF_KEY_F1 && c <= PF_KEY_F1 + 11) {
                    *code = 0x3A + (c - PF_KEY_F1);
                } else {
                    return false;
                }
            }
        }
    }
    return true;
}

static bool hid_send(uint8_t mod, uint8_t code)
{
    if (s_conn == BLE_HS_CONN_HANDLE_NONE || !s_subscribed) {
        return false;
    }
    uint8_t rep[8] = {mod, 0, code, 0, 0, 0, 0, 0};
    struct os_mbuf *om = ble_hs_mbuf_from_flat(rep, sizeof(rep));
    return om && ble_gatts_notify_custom(s_conn, s_in_handle, om) == 0;
}

void tool_ble_keyboard(void)
{
    static const char NAME[] = "CardputerIDE Keyboard";
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_subscribed = s_encrypted = false;
    s_kb_state = 0;
    if (!ble_start_or_say(HID_SVCS, NAME, 0x03C1, "BLE keyboard")) {
        return;
    }
    static const ble_uuid16_t hid_uuid = BLE_UUID16_INIT(0x1812);
    advertise(&hid_uuid, 0x03C1, "CardputerIDE KB", (void *)1);
    pf_power_hold(true);
    title("BLE keyboard");
    clear_body();
    hint(" Keys go to the host.  G0: quit");
    pf_kbd_flush();
    int shown = -1, typed = 0;
    while (1) {
        int state = s_conn == BLE_HS_CONN_HANDLE_NONE ? 0 : s_subscribed ? 2 : 1;
        if (state != shown) {
            shown = state;
            clear_body();
            if (state == 0) {
                pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Waiting for a computer...");
                pf_ui_line(ROW_FIRST + 2, C_FG, C_BG, " On the computer or phone:");
                pf_ui_line(ROW_FIRST + 3, C_FG, C_BG, " Bluetooth > add device >");
                pf_ui_line(ROW_FIRST + 4, C_INFO, C_BG, "   CardputerIDE KB");
            } else if (state == 1) {
                pf_ui_line(ROW_FIRST, C_WARN, C_BG, " Pairing...");
            } else {
                pf_ui_line(ROW_FIRST, C_OK, C_BG, " Connected: type away");
                pf_ui_line(ROW_FIRST + 2, C_DIM, C_BG, " fn+keys: arrows, Esc, F1..");
                pf_ui_line(ROW_FIRST + 3, C_DIM, C_BG, " opt = cmd / win key");
            }
            /* advertise again after a disconnect */
            if (state == 0 && !ble_gap_adv_active()) {
                advertise(&hid_uuid, 0x03C1, "CardputerIDE KB", (void *)1);
            }
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(200))) {
            draw_sys_icons(false);
            continue;
        }
        if (k.key == PF_KEY_G0) {
            break;
        }
        uint8_t code, mod;
        if (state == 2 && hid_code(&k, &code, &mod)) {
            hid_send(mod, code);
            vTaskDelay(pdMS_TO_TICKS(8));
            hid_send(0, 0);                          /* release */
            typed++;
            char l[PF_UI_COLS + 1];
            snprintf(l, sizeof(l), " Keys sent: %d", typed);
            ui_say(C_DIM, l);
        }
    }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ble_gap_adv_stop();
    ble_down();
    pf_power_hold(false);
}

/* ---------- serial: Nordic UART service ---------- */

static const ble_uuid128_t NUS_SVC = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3,
                                                      0xB5, 0x01, 0x00, 0x40, 0x6E);
static const ble_uuid128_t NUS_RX = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3,
                                                     0xB5, 0x02, 0x00, 0x40, 0x6E);
static const ble_uuid128_t NUS_TX = BLE_UUID128_INIT(0x9E, 0xCA, 0xDC, 0x24, 0x0E, 0xE5, 0xA9, 0xE0, 0x93, 0xF3, 0xA3,
                                                     0xB5, 0x03, 0x00, 0x40, 0x6E);
static uint16_t s_tx_handle;
static QueueHandle_t s_rxq;

static int nus_access(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR && s_rxq) {
        uint8_t b[64];
        uint16_t n = OS_MBUF_PKTLEN(ctxt->om);
        n = n > sizeof(b) ? sizeof(b) : n;
        os_mbuf_copydata(ctxt->om, 0, n, b);
        for (int i = 0; i < n; i++) {
            xQueueSend(s_rxq, &b[i], 0);
        }
    }
    return 0;
}

static const struct ble_gatt_svc_def NUS_SVCS[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &NUS_SVC.u,
        .characteristics = (struct ble_gatt_chr_def[]){
            {.uuid = &NUS_RX.u, .access_cb = nus_access, .flags = BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
            {.uuid = &NUS_TX.u, .access_cb = nus_access, .val_handle = &s_tx_handle, .flags = BLE_GATT_CHR_F_NOTIFY},
            {0},
        },
    },
    {0},
};

#define NUS_ROWS 7
void tool_ble_serial(void)
{
    s_conn = BLE_HS_CONN_HANDLE_NONE;
    s_subscribed = false;
    s_rxq = xQueueCreate(256, 1);
    char (*lines)[PF_UI_COLS + 1] = calloc(NUS_ROWS, sizeof(*lines));
    if (!s_rxq || !lines) {
        goto out;
    }
    if (!ble_start_or_say(NUS_SVCS, "CardputerIDE", 0, "BLE serial")) {
        goto out;
    }
    /* the 128-bit service UUID goes in the scan response; the name in the advert */
    struct ble_hs_adv_fields rsp = {0};
    rsp.uuids128 = &NUS_SVC;
    rsp.num_uuids128 = 1;
    rsp.uuids128_is_complete = 1;
    ble_gap_adv_rsp_set_fields(&rsp);
    advertise(NULL, 0, "CardputerIDE", (void *)2);
    title("BLE serial");
    clear_body();
    hint(" Enter: send   Esc: back");
    pf_kbd_flush();
    int cur = 0, col = 0, shown = -1;
    char in[64] = "";
    size_t il = 0;
    bool dirty = true;
    while (1) {
        int state = s_conn == BLE_HS_CONN_HANDLE_NONE ? 0 : 1;
        if (state != shown) {
            shown = state;
            if (state == 0 && !ble_gap_adv_active()) {
                advertise(NULL, 0, "CardputerIDE", (void *)2);
            }
            dirty = true;
        }
        uint8_t c;
        while (xQueueReceive(s_rxq, &c, 0) == pdTRUE) {
            if (c == '\n' || col >= PF_UI_COLS) {
                cur = (cur + 1) % NUS_ROWS;
                memset(lines[cur], 0, sizeof(lines[cur]));
                col = 0;
            }
            if (c >= 0x20 && c < 0x7f) {
                lines[cur][col++] = (char)c;
            }
            dirty = true;
        }
        if (dirty) {
            pf_ui_line(ROW_FIRST, state ? C_OK : C_WARN, C_BG,
                       state ? " Connected (nRF Connect, etc.)" : " Waiting: CardputerIDE (NUS)");
            for (int i = 0; i < NUS_ROWS; i++) {
                pf_ui_line(ROW_FIRST + 1 + i, C_FG, C_BG, lines[(cur + 1 + i) % NUS_ROWS]);
            }
            char l[PF_UI_COLS + 1];
            snprintf(l, sizeof(l), ">%.27s_", il > 26 ? in + il - 26 : in);
            pf_ui_line(ROW_STATUS, PF_WHITE, C_FIELD, l);
            dirty = false;
        }
        pf_key_t k;
        if (!pf_kbd_get(&k, pdMS_TO_TICKS(50))) {
            continue;
        }
        dirty = true;
        if (k.key == PF_KEY_ESC || k.key == PF_KEY_G0) {
            break;
        } else if (k.key == PF_KEY_ENTER) {
            if (s_conn != BLE_HS_CONN_HANDLE_NONE && s_subscribed) {
                in[il++] = '\n';
                struct os_mbuf *om = ble_hs_mbuf_from_flat(in, il);
                if (om) {
                    ble_gatts_notify_custom(s_conn, s_tx_handle, om);
                }
            }
            il = 0;
            in[0] = '\0';
        } else if (k.key == PF_KEY_BACKSPACE) {
            if (il) {
                in[--il] = '\0';
            }
        } else if (k.key >= 0x20 && k.key < 0x7f && il + 2 < sizeof(in)) {
            in[il++] = (char)k.key;
            in[il] = '\0';
        }
    }
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ble_gap_adv_stop();
    ble_down();
out:
    if (s_rxq) {
        vQueueDelete(s_rxq);
        s_rxq = NULL;
    }
    free(lines);
}
