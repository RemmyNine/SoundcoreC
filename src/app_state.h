#ifndef APP_STATE_H
#define APP_STATE_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <windows.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "soundcore_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SC_MAX_BT_DEVICES   32
#define SC_LOG_RING_CAP     128
#define SC_CMD_QUEUE_CAP    32
#define SC_TOAST_QUEUE_CAP  16

typedef enum sc_conn_status {
    SC_CONN_DISCONNECTED = 0,
    SC_CONN_CONNECTING,
    SC_CONN_CONNECTED,
    SC_CONN_ERROR
} sc_conn_status_t;

typedef struct sc_bt_device {
    char name[128];
    char mac_str[20];
    uint64_t bth_addr;
    bool connected;
    bool authenticated;
    bool remembered;
    bool has_soundcore_uuid;
    GUID service_guid;
} sc_bt_device_t;

typedef struct sc_packet_log_entry {
    uint64_t seq;
    char timestamp[16];
    bool is_outbound;
    bool checksum_ok;
    uint8_t cmd[2];
    uint16_t raw_len;
    uint8_t raw[SC_MAX_PACKET_LEN];
} sc_packet_log_entry_t;

typedef enum sc_cmd_type {
    SC_WCMD_NONE = 0,
    SC_WCMD_SCAN_DEVICES,
    SC_WCMD_CONNECT,
    SC_WCMD_DISCONNECT,
    SC_WCMD_REQ_STATE,
    SC_WCMD_SET_ANC,
    SC_WCMD_SET_EQ,
    SC_WCMD_SET_DEMO
} sc_cmd_type_t;

typedef struct sc_worker_cmd {
    sc_cmd_type_t type;
    uint64_t target_addr;
    GUID target_guid;
    bool has_target_guid;
    char target_name[128];
    char target_mac[24];
    sc_ambient_mode_t ambient_mode;
    sc_anc_submode_t anc_submode;
    uint8_t anc_level;
    bool anc_from_slider;
    uint16_t eq_preset_id;
    uint8_t eq_bands[SC_EQ_BAND_COUNT];
    bool demo_enabled;
} sc_worker_cmd_t;

typedef struct sc_ui_toast {
    char title[64];
    char description[160];
    int tone; /* matches cui_tone enum values */
} sc_ui_toast_t;

typedef struct app_state {
    CRITICAL_SECTION lock;
    HANDLE wake_event;
    HWND notify_hwnd;
    bool stop_requested;

    /* Connection & protocol configuration */
    sc_conn_status_t conn_status;
    bool demo_mode;
    sc_checksum_mode_t checksum_mode;
    bool checksum_user_selected;
    sc_device_family_t dev_family;
    char status_text[128];
    char connected_name[128];
    char connected_mac[24];

    /* Discovered paired Bluetooth devices */
    sc_bt_device_t devices[SC_MAX_BT_DEVICES];
    int device_count;
    bool scanning;
    uint32_t devices_gen;

    /* Device telemetry */
    bool has_telemetry;
    uint8_t battery_percent;
    int8_t battery_left;
    int8_t battery_right;
    int8_t battery_case;
    bool is_charging;
    char firmware_version[32];
    char serial_number[32];

    /* Audio state synced with headphones */
    sc_ambient_mode_t ambient_mode;
    sc_anc_submode_t anc_submode;
    uint8_t anc_level;
    uint8_t anc_max_level;
    sc_eq_preset_t eq_preset;
    uint8_t eq_bands[SC_EQ_BAND_COUNT];
    uint32_t audio_sync_gen;

    /* D1202 (Soundcore R60i NC) protocol state & ACK-pending deltas */
    bool has_d1202_sound_modes;
    uint8_t d1202_sound_modes[8];
    bool has_d1202_hear_id;
    uint8_t d1202_hear_id[46];

    bool pending_anc_valid;
    sc_ambient_mode_t pending_anc_mode;
    sc_anc_submode_t pending_anc_sub;
    uint8_t pending_anc_lvl;
    uint8_t pending_d1202_sm[8];

    bool pending_eq_valid;
    uint16_t pending_eq_preset_id;
    uint8_t pending_eq_bands[SC_EQ_BAND_COUNT];

    /* Ring buffer for packet hex logs */
    sc_packet_log_entry_t logs[SC_LOG_RING_CAP];
    size_t log_head;
    size_t log_count;
    uint64_t log_seq;

    /* Command queue (UI -> worker) */
    sc_worker_cmd_t cmd_queue[SC_CMD_QUEUE_CAP];
    size_t cmd_head;
    size_t cmd_count;

    /* Toast queue (worker -> UI) */
    sc_ui_toast_t toasts[SC_TOAST_QUEUE_CAP];
    size_t toast_head;
    size_t toast_count;
} app_state_t;

static inline bool app_state_init(app_state_t *st, HWND notify_hwnd) {
    if (!st) {
        return false;
    }
    memset(st, 0, sizeof(*st));
    InitializeCriticalSection(&st->lock);
    st->wake_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!st->wake_event) {
        DeleteCriticalSection(&st->lock);
        return false;
    }
    st->notify_hwnd = notify_hwnd;
    st->conn_status = SC_CONN_DISCONNECTED;
    st->checksum_mode = SC_CHECKSUM_XOR8;
    st->dev_family = SC_DEV_GENERIC;
    snprintf(st->status_text, sizeof(st->status_text), "Disconnected");
    snprintf(st->firmware_version, sizeof(st->firmware_version), "--");
    st->battery_left = -1;
    st->battery_right = -1;
    st->battery_case = -1;
    st->ambient_mode = SC_AMBIENT_ANC;
    st->anc_submode = SC_ANC_SUB_TRANSPORT;
    st->anc_level = 8u;
    st->anc_max_level = 10u;
    st->eq_preset = SC_EQ_PRESET_SIGNATURE;
    sc_eq_preset_bands(SC_EQ_PRESET_SIGNATURE, st->eq_bands);
    return true;
}

static inline void app_state_destroy(app_state_t *st) {
    if (!st) {
        return;
    }
    if (st->wake_event) {
        CloseHandle(st->wake_event);
        st->wake_event = NULL;
    }
    DeleteCriticalSection(&st->lock);
}

static inline void app_state_wake_ui(app_state_t *st) {
    if (!st) {
        return;
    }
    EnterCriticalSection(&st->lock);
    HWND hwnd = st->notify_hwnd;
    LeaveCriticalSection(&st->lock);
    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
}

static inline void app_state_set_notify_hwnd(app_state_t *st, HWND hwnd) {
    if (!st) {
        return;
    }
    EnterCriticalSection(&st->lock);
    st->notify_hwnd = hwnd;
    LeaveCriticalSection(&st->lock);
}

static inline void app_state_push_toast(app_state_t *st, const char *title, const char *desc, int tone) {
    if (!st || !title) {
        return;
    }
    EnterCriticalSection(&st->lock);
    size_t idx;
    if (st->toast_count == SC_TOAST_QUEUE_CAP) {
        idx = st->toast_head;
        st->toast_head = (st->toast_head + 1u) % SC_TOAST_QUEUE_CAP;
    } else {
        idx = (st->toast_head + st->toast_count) % SC_TOAST_QUEUE_CAP;
        st->toast_count++;
    }
    sc_ui_toast_t *t = &st->toasts[idx];
    snprintf(t->title, sizeof(t->title), "%s", title);
    snprintf(t->description, sizeof(t->description), "%s", desc ? desc : "");
    t->tone = tone;
    HWND hwnd = st->notify_hwnd;
    LeaveCriticalSection(&st->lock);

    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
}

static inline bool app_state_pop_toast(app_state_t *st, sc_ui_toast_t *out) {
    if (!st || !out) {
        return false;
    }
    bool ok = false;
    EnterCriticalSection(&st->lock);
    if (st->toast_count > 0u) {
        *out = st->toasts[st->toast_head];
        st->toast_head = (st->toast_head + 1u) % SC_TOAST_QUEUE_CAP;
        st->toast_count--;
        ok = true;
    }
    LeaveCriticalSection(&st->lock);
    return ok;
}

static inline void app_state_push_log(app_state_t *st,
                                      bool is_outbound,
                                      bool checksum_ok,
                                      const uint8_t cmd[2],
                                      const uint8_t *raw,
                                      size_t raw_len) {
    if (!st || !raw || raw_len == 0u) {
        return;
    }
    SYSTEMTIME lt;
    GetLocalTime(&lt);

    EnterCriticalSection(&st->lock);
    size_t idx;
    if (st->log_count == SC_LOG_RING_CAP) {
        idx = st->log_head;
        st->log_head = (st->log_head + 1u) % SC_LOG_RING_CAP;
    } else {
        idx = (st->log_head + st->log_count) % SC_LOG_RING_CAP;
        st->log_count++;
    }
    sc_packet_log_entry_t *e = &st->logs[idx];
    memset(e, 0, sizeof(*e));
    e->seq = ++st->log_seq;
    snprintf(e->timestamp, sizeof(e->timestamp), "%02u:%02u:%02u.%03u",
             (unsigned)lt.wHour, (unsigned)lt.wMinute, (unsigned)lt.wSecond, (unsigned)lt.wMilliseconds);
    e->is_outbound = is_outbound;
    e->checksum_ok = checksum_ok;
    e->cmd[0] = cmd ? cmd[0] : 0u;
    e->cmd[1] = cmd ? cmd[1] : 0u;
    size_t copy_n = (raw_len > SC_MAX_PACKET_LEN) ? SC_MAX_PACKET_LEN : raw_len;
    e->raw_len = (uint16_t)copy_n;
    memcpy(e->raw, raw, copy_n);
    HWND hwnd = st->notify_hwnd;
    LeaveCriticalSection(&st->lock);

    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
}

static inline void app_state_clear_logs(app_state_t *st) {
    if (!st) {
        return;
    }
    EnterCriticalSection(&st->lock);
    st->log_head = 0u;
    st->log_count = 0u;
    LeaveCriticalSection(&st->lock);
}

static inline bool app_state_push_cmd(app_state_t *st, const sc_worker_cmd_t *cmd) {
    if (!st || !cmd) {
        return false;
    }
    EnterCriticalSection(&st->lock);
    if (st->cmd_count == SC_CMD_QUEUE_CAP) {
        /* Drop oldest queued command if saturated to stay non-blocking */
        st->cmd_head = (st->cmd_head + 1u) % SC_CMD_QUEUE_CAP;
        st->cmd_count--;
    }
    size_t idx = (st->cmd_head + st->cmd_count) % SC_CMD_QUEUE_CAP;
    st->cmd_queue[idx] = *cmd;
    st->cmd_count++;
    HANDLE ev = st->wake_event;
    LeaveCriticalSection(&st->lock);

    if (ev) {
        SetEvent(ev);
    }
    return true;
}

static inline bool app_state_pop_cmd(app_state_t *st, sc_worker_cmd_t *out) {
    if (!st || !out) {
        return false;
    }
    bool ok = false;
    EnterCriticalSection(&st->lock);
    if (st->cmd_count > 0u) {
        *out = st->cmd_queue[st->cmd_head];
        st->cmd_head = (st->cmd_head + 1u) % SC_CMD_QUEUE_CAP;
        st->cmd_count--;
        ok = true;
    }
    LeaveCriticalSection(&st->lock);
    return ok;
}

static inline void app_state_apply_parsed(app_state_t *st, const sc_parsed_state_t *ps) {
    if (!st || !ps) {
        return;
    }
    EnterCriticalSection(&st->lock);
    if (ps->has_battery) {
        st->has_telemetry = true;
        st->battery_percent = ps->battery_percent;
        if (ps->battery_left >= 0 || ps->battery_right >= 0 || ps->battery_case >= 0) {
            st->battery_left = ps->battery_left;
            st->battery_right = ps->battery_right;
            st->battery_case = ps->battery_case;
        }
        st->is_charging = ps->is_charging;
    }
    if (ps->is_d1202) {
        st->dev_family = SC_DEV_D1202;
        st->anc_max_level = 5u;
    }
    if (ps->has_d1202_hear_id) {
        st->has_d1202_hear_id = true;
        memcpy(st->d1202_hear_id, ps->d1202_hear_id, sizeof(st->d1202_hear_id));
    }
    if (ps->has_firmware && ps->firmware_version[0]) {
        snprintf(st->firmware_version, sizeof(st->firmware_version), "%s", ps->firmware_version);
    }
    if (ps->serial_number[0]) {
        snprintf(st->serial_number, sizeof(st->serial_number), "%s", ps->serial_number);
    }
    if (ps->has_ambient) {
        if (ps->is_d1202) {
            st->has_d1202_sound_modes = true;
            memcpy(st->d1202_sound_modes, ps->d1202_sound_modes, sizeof(st->d1202_sound_modes));
        }
        st->ambient_mode = ps->ambient_mode;
        if (ps->has_anc_params) {
            st->anc_submode = ps->anc_submode;
            st->anc_level = ps->anc_level;
        }
        st->audio_sync_gen++;
    }
    if (ps->has_eq) {
        st->eq_preset = ps->eq_preset;
        for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
            st->eq_bands[i] = sc_clamp_eq_byte((int)ps->eq_bands[i]);
        }
        st->audio_sync_gen++;
    }
    HWND hwnd = st->notify_hwnd;
    LeaveCriticalSection(&st->lock);

    if (hwnd && IsWindow(hwnd)) {
        PostMessageW(hwnd, WM_NULL, 0, 0);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* APP_STATE_H */
