#include "app_state.h"
#include "bt_rfcomm.h"
#include "soundcore_proto.h"

#include <cui/cui.h>
#include <cui/cui_app.h>

#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct ui_snapshot {
    sc_conn_status_t conn_status;
    bool demo_mode;
    sc_checksum_mode_t checksum_mode;
    char status_text[128];
    char connected_name[128];
    char connected_mac[24];

    sc_bt_device_t devices[SC_MAX_BT_DEVICES];
    int device_count;
    bool scanning;
    uint32_t devices_gen;

    bool has_telemetry;
    uint8_t battery_percent;
    int8_t battery_left;
    int8_t battery_right;
    int8_t battery_case;
    bool is_charging;
    char firmware_version[32];

    sc_ambient_mode_t ambient_mode;
    sc_anc_submode_t anc_submode;
    uint8_t anc_level;
    uint8_t anc_max_level;
    sc_eq_preset_t eq_preset;
    uint8_t eq_bands[SC_EQ_BAND_COUNT];
    uint32_t audio_sync_gen;

    sc_packet_log_entry_t logs[SC_LOG_RING_CAP];
    size_t log_count;
} ui_snapshot_t;

typedef struct ui_local_state {
    int active_tab;
    int selected_device_idx;
    char manual_mac[24];
    int checksum_idx;
    bool demo_toggle;

    int ambient_idx;      /* 0: Noise Cancellation, 1: Normal, 2: Transparency */
    int anc_submode_idx;  /* 0: Transport, 1: Indoor, 2: Outdoor */
    float anc_strength;   /* 1.0 .. 10.0 */
    bool anc_strength_pending;
    double last_anc_drag_send;

    int eq_preset_idx;
    float eq_db[SC_EQ_BAND_COUNT];
    bool eq_dirty;

    uint32_t last_audio_sync_gen;
    uint32_t last_devices_gen;
    bool initial_device_picked;
} ui_local_state_t;

static int ambient_proto_to_ui(sc_ambient_mode_t mode) {
    switch (mode) {
    case SC_AMBIENT_ANC:          return 0;
    case SC_AMBIENT_NORMAL:       return 1;
    case SC_AMBIENT_TRANSPARENCY: return 2;
    default:                      return 0;
    }
}

static sc_ambient_mode_t ambient_ui_to_proto(int ui_idx) {
    switch (ui_idx) {
    case 0:  return SC_AMBIENT_ANC;
    case 1:  return SC_AMBIENT_NORMAL;
    case 2:  return SC_AMBIENT_TRANSPARENCY;
    default: return SC_AMBIENT_ANC;
    }
}

static void take_snapshot(app_state_t *st, ui_snapshot_t *out) {
    memset(out, 0, sizeof(*out));
    EnterCriticalSection(&st->lock);
    out->conn_status = st->conn_status;
    out->demo_mode = st->demo_mode;
    out->checksum_mode = st->checksum_mode;
    snprintf(out->status_text, sizeof(out->status_text), "%s", st->status_text);
    snprintf(out->connected_name, sizeof(out->connected_name), "%s", st->connected_name);
    snprintf(out->connected_mac, sizeof(out->connected_mac), "%s", st->connected_mac);

    out->device_count = st->device_count;
    if (st->device_count > 0) {
        memcpy(out->devices, st->devices, (size_t)st->device_count * sizeof(sc_bt_device_t));
    }
    out->scanning = st->scanning;
    out->devices_gen = st->devices_gen;

    out->has_telemetry = st->has_telemetry;
    out->battery_percent = st->battery_percent;
    out->battery_left = st->battery_left;
    out->battery_right = st->battery_right;
    out->battery_case = st->battery_case;
    out->is_charging = st->is_charging;
    snprintf(out->firmware_version, sizeof(out->firmware_version), "%s", st->firmware_version);

    out->ambient_mode = st->ambient_mode;
    out->anc_submode = st->anc_submode;
    out->anc_level = st->anc_level;
    out->anc_max_level = (st->anc_max_level >= 1u) ? st->anc_max_level : 10u;
    out->eq_preset = st->eq_preset;
    memcpy(out->eq_bands, st->eq_bands, sizeof(out->eq_bands));
    out->audio_sync_gen = st->audio_sync_gen;

    out->log_count = st->log_count;
    for (size_t i = 0u; i < st->log_count; ++i) {
        size_t idx = (st->log_head + i) % SC_LOG_RING_CAP;
        out->logs[i] = st->logs[idx];
    }
    LeaveCriticalSection(&st->lock);
}

static void sync_local_from_snapshot(ui_local_state_t *u, const ui_snapshot_t *snap) {
    u->demo_toggle = snap->demo_mode;
    u->checksum_idx = (snap->checksum_mode == SC_CHECKSUM_SUM8) ? 1 : 0;

    if (snap->devices_gen != u->last_devices_gen) {
        u->last_devices_gen = snap->devices_gen;
        int manual_idx = snap->device_count;
        if (!u->initial_device_picked) {
            u->initial_device_picked = true;
            u->selected_device_idx = (snap->device_count > 0) ? 0 : manual_idx;
        } else if (u->selected_device_idx > manual_idx || u->selected_device_idx < 0) {
            u->selected_device_idx = manual_idx;
        }
    }

    if (snap->audio_sync_gen != u->last_audio_sync_gen) {
        u->last_audio_sync_gen = snap->audio_sync_gen;
        u->ambient_idx = ambient_proto_to_ui(snap->ambient_mode);
        u->anc_submode_idx = (int)snap->anc_submode;
        uint8_t max_lvl = (snap->anc_max_level >= 1u) ? snap->anc_max_level : 10u;
        uint8_t clamped_lvl = (snap->anc_level >= 1u && snap->anc_level <= max_lvl) ? snap->anc_level : max_lvl;
        u->anc_strength = (float)clamped_lvl;
        u->eq_preset_idx = (int)snap->eq_preset;
        for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
            u->eq_db[i] = sc_eq_byte_to_db(snap->eq_bands[i]);
        }
        u->eq_dirty = false;
        u->anc_strength_pending = false;
    }
}

static void push_anc_command(app_state_t *st, const ui_local_state_t *u, uint8_t max_lvl, bool from_slider) {
    sc_worker_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = SC_WCMD_SET_ANC;
    cmd.ambient_mode = ambient_ui_to_proto(u->ambient_idx);
    cmd.anc_submode = (sc_anc_submode_t)u->anc_submode_idx;
    cmd.anc_from_slider = from_slider;
    long max_l = (long)(max_lvl >= 1u ? max_lvl : 10u);
    long lvl = lroundf(u->anc_strength);
    if (lvl < 1L) lvl = 1L;
    if (lvl > max_l) lvl = max_l;
    cmd.anc_level = (uint8_t)lvl;
    app_state_push_cmd(st, &cmd);
}

static void push_eq_command(app_state_t *st, const ui_local_state_t *u) {
    sc_worker_cmd_t cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.type = SC_WCMD_SET_EQ;
    cmd.eq_preset_id = sc_eq_preset_to_id((sc_eq_preset_t)u->eq_preset_idx);
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        cmd.eq_bands[i] = sc_eq_db_to_byte(u->eq_db[i]);
    }
    app_state_push_cmd(st, &cmd);
}

static void render_header(cui_ctx *ui, app_state_t *st, ui_local_state_t *u, const ui_snapshot_t *snap) {
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 10) {
        cui_box(ui, .width = CUI_PX(32), .height = CUI_PX(32), .radius = 16,
                .bg = CUI_COLOR_ACCENT, .dir = CUI_STACK,
                .align = CUI_ALIGN_CENTER, .justify = CUI_JUSTIFY_CENTER) {
            cui_icon(ui, CUI_ICON_AUDIO_LINES, 17, CUI_COLOR_ACCENT_FOREGROUND);
        }
        cui_column(ui, .gap = 1, .width = CUI_FILL) {
            cui_row(ui, .gap = 6, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, "SoundcoreC", .font = CUI_FONT_MEDIUM, .size = 15, .nowrap = true);
                cui_badge(ui, "R60i", .tone = CUI_TONE_ACCENT, .size = CUI_SIZE_SM);
            }
            cui_text(ui, "RFCOMM Audio Control", .size = 11, .color = CUI_COLOR_TEXT_MUTED, .nowrap = true);
        }
        if (cui_switch(ui, "Demo", &u->demo_toggle)) {
            sc_worker_cmd_t cmd;
            memset(&cmd, 0, sizeof(cmd));
            cmd.type = SC_WCMD_SET_DEMO;
            cmd.demo_enabled = u->demo_toggle;
            app_state_push_cmd(st, &cmd);
        }
    }
    (void)snap;
}

static void render_device_card(cui_ctx *ui, app_state_t *st, ui_local_state_t *u, const ui_snapshot_t *snap) {
    bool is_connected = (snap->conn_status == SC_CONN_CONNECTED);
    bool is_connecting = (snap->conn_status == SC_CONN_CONNECTING);

    /* Build dropdown items cleanly inside frame-scoped buffers */
    const char *dev_labels[SC_MAX_BT_DEVICES + 1];
    char label_storage[SC_MAX_BT_DEVICES][96];
    for (int i = 0; i < snap->device_count; ++i) {
        const sc_bt_device_t *d = &snap->devices[i];
        snprintf(label_storage[i], sizeof(label_storage[i]), "%s%.22s (%s)",
                 d->has_soundcore_uuid ? "* " : "",
                 d->name,
                 d->mac_str);
        dev_labels[i] = label_storage[i];
    }
    int manual_idx = snap->device_count;
    dev_labels[manual_idx] = "Manual MAC Address...";
    int total_items = snap->device_count + 1;
    if (u->selected_device_idx < 0 || u->selected_device_idx >= total_items) {
        u->selected_device_idx = manual_idx;
    }
    bool manual_selected = (u->selected_device_idx == manual_idx);

    cui_card(ui, .pad = 10, .gap = 8) {
        /* Connection tag + checksum mode switcher */
        cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
            cui_tag_status tag_st = CUI_TAG_CUSTOM;
            const char *tag_label = "Disconnected";
            const char *tag_icon = CUI_ICON_CIRCLE_DOT;
            cui_tone tag_tone = CUI_TONE_NEUTRAL;
            if (snap->demo_mode) {
                tag_st = CUI_TAG_CUSTOM;
                tag_label = "Demo Link";
                tag_icon = CUI_ICON_SPARKLES;
                tag_tone = CUI_TONE_INFO;
            } else if (is_connected) {
                tag_st = CUI_TAG_SUCCESS;
                tag_label = "Connected";
                tag_icon = NULL;
            } else if (is_connecting) {
                tag_st = CUI_TAG_IN_PROGRESS;
                tag_label = "Connecting";
                tag_icon = NULL;
            } else if (snap->conn_status == SC_CONN_ERROR) {
                tag_st = CUI_TAG_FAILED;
                tag_label = "Error";
                tag_icon = NULL;
            }
            cui_status_tag(ui, tag_label, tag_st, .size = CUI_SIZE_SM, .icon = tag_icon, .tone = tag_tone);
            cui_spacer(ui);
            static const char *const csum_modes[2] = { "XOR8", "SUM8" };
            if (cui_segmented(ui, "csum-mode", csum_modes, 2, &u->checksum_idx, .size = CUI_SIZE_SM)) {
                EnterCriticalSection(&st->lock);
                st->checksum_user_selected = true;
                st->checksum_mode = (u->checksum_idx == 1) ? SC_CHECKSUM_SUM8 : SC_CHECKSUM_XOR8;
                LeaveCriticalSection(&st->lock);
                cui_toast(ui, u->checksum_idx == 1 ? "Checksum: SUM8 (R60i Hardware)" : "Checksum: XOR8 (Protocol Spec)",
                          .tone = CUI_TONE_INFO, .duration = 2.5f);
            }
            cui_tooltip(ui, "XOR8 = Spec framing | SUM8 = Physical Soundcore R60i hardware");
        }

        /* Paired Bluetooth dropdown + Refresh */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            cui_select(ui, "bt-devices", dev_labels, total_items, &u->selected_device_idx,
                       .width = CUI_FILL,
                       .placeholder = "Select Bluetooth device",
                       .disabled = is_connected || is_connecting || snap->demo_mode);
            if (cui_icon_button(ui, CUI_ICON_REFRESH_CW,
                                .variant = CUI_BUTTON_OUTLINE,
                                .tooltip = "Scan paired Windows Bluetooth devices",
                                .disabled = snap->scanning || is_connecting)) {
                sc_worker_cmd_t cmd;
                memset(&cmd, 0, sizeof(cmd));
                cmd.type = SC_WCMD_SCAN_DEVICES;
                app_state_push_cmd(st, &cmd);
            }
        }

        /* Manual MAC address fallback input (hidden while Demo Mode is active) */
        if (manual_selected && !snap->demo_mode) {
            uint64_t parsed = 0u;
            bool valid = (u->manual_mac[0] == '\0') || bt_rfcomm_parse_mac(u->manual_mac, &parsed);
            cui_input(ui, "manual-mac", u->manual_mac, sizeof(u->manual_mac),
                      .placeholder = "MAC e.g. AA:BB:CC:DD:EE:FF",
                      .icon = CUI_ICON_RADIO,
                      .clearable = true,
                      .error = valid ? NULL : "Enter 12 hex digits (AA:BB:CC:DD:EE:FF)",
                      .disabled = is_connected || is_connecting);
        }

        /* Connect / Disconnect + Poll State row */
        cui_row(ui, .width = CUI_FILL, .gap = 8, .align = CUI_ALIGN_CENTER) {
            if (is_connecting) {
                cui_spinner(ui, 16, .style = CUI_SPINNER_RIPPLE, .color = CUI_COLOR_ACCENT);
                cui_text(ui, snap->status_text, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY,
                         .width = CUI_FILL, .nowrap = true);
                if (cui_button(ui, "Cancel", .variant = CUI_BUTTON_OUTLINE, .size = CUI_SIZE_SM)) {
                    sc_worker_cmd_t cmd;
                    memset(&cmd, 0, sizeof(cmd));
                    cmd.type = SC_WCMD_DISCONNECT;
                    app_state_push_cmd(st, &cmd);
                }
            } else if (is_connected) {
                if (cui_button(ui, snap->demo_mode ? "Stop Demo" : "Disconnect",
                               .variant = CUI_BUTTON_DANGER,
                               .icon = CUI_ICON_LOG_OUT,
                               .width = CUI_FILL)) {
                    sc_worker_cmd_t cmd;
                    memset(&cmd, 0, sizeof(cmd));
                    cmd.type = snap->demo_mode ? SC_WCMD_SET_DEMO : SC_WCMD_DISCONNECT;
                    cmd.demo_enabled = false;
                    app_state_push_cmd(st, &cmd);
                }
            } else {
                uint64_t target_addr = 0u;
                bool can_connect = false;
                if (!manual_selected && u->selected_device_idx < snap->device_count) {
                    target_addr = snap->devices[u->selected_device_idx].bth_addr;
                    can_connect = (target_addr != 0u);
                } else {
                    can_connect = bt_rfcomm_parse_mac(u->manual_mac, &target_addr);
                }
                if (cui_button(ui, "Connect",
                               .variant = CUI_BUTTON_PRIMARY,
                               .icon = CUI_ICON_LOG_IN,
                               .width = CUI_FILL,
                               .disabled = !can_connect)) {
                    sc_worker_cmd_t cmd;
                    memset(&cmd, 0, sizeof(cmd));
                    cmd.type = SC_WCMD_CONNECT;
                    cmd.target_addr = target_addr;
                    if (!manual_selected && u->selected_device_idx < snap->device_count) {
                        const sc_bt_device_t *d = &snap->devices[u->selected_device_idx];
                        snprintf(cmd.target_name, sizeof(cmd.target_name), "%s", d->name);
                        snprintf(cmd.target_mac, sizeof(cmd.target_mac), "%s", d->mac_str);
                        cmd.has_target_guid = d->has_soundcore_uuid;
                        cmd.target_guid = d->service_guid;
                    } else {
                        bt_rfcomm_format_mac(target_addr, cmd.target_mac, sizeof(cmd.target_mac));
                        snprintf(cmd.target_name, sizeof(cmd.target_name), "%s", cmd.target_mac);
                    }
                    app_state_push_cmd(st, &cmd);
                }
            }

            if (cui_icon_button(ui, CUI_ICON_ACTIVITY,
                                .variant = CUI_BUTTON_OUTLINE,
                                .tooltip = "Request full device state (0x01 0x01)",
                                .disabled = !is_connected)) {
                sc_worker_cmd_t cmd;
                memset(&cmd, 0, sizeof(cmd));
                cmd.type = SC_WCMD_REQ_STATE;
                app_state_push_cmd(st, &cmd);
            }
        }

        cui_separator(ui);

        /* Battery & Firmware Telemetry */
        cui_column(ui, .width = CUI_FILL, .gap = 6) {
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                cui_icon(ui, snap->is_charging ? CUI_ICON_ZAP : CUI_ICON_BATTERY, 15,
                         snap->has_telemetry ? CUI_COLOR_SUCCESS : CUI_COLOR_TEXT_MUTED);
                cui_text(ui, "Battery", .font = CUI_FONT_MEDIUM, .size = 13);
                if (snap->has_telemetry && snap->battery_left >= 0 && snap->battery_right >= 0) {
                    char lr_buf[48];
                    if (snap->battery_case >= 0) {
                        snprintf(lr_buf, sizeof(lr_buf), "L %d%% · R %d%% · C %d%%",
                                 (int)snap->battery_left, (int)snap->battery_right, (int)snap->battery_case);
                    } else {
                        snprintf(lr_buf, sizeof(lr_buf), "L %d%% · R %d%%",
                                 (int)snap->battery_left, (int)snap->battery_right);
                    }
                    cui_text(ui, lr_buf, .size = 11, .color = CUI_COLOR_TEXT_MUTED, .tabular = true, .nowrap = true);
                }
                cui_spacer(ui);
                if (snap->has_telemetry) {
                    cui_textf(ui, "%u%%", (unsigned)snap->battery_percent);
                } else {
                    cui_text(ui, "--%", .color = CUI_COLOR_TEXT_MUTED);
                }
                char fw_badge[48];
                snprintf(fw_badge, sizeof(fw_badge), "FW %s", snap->firmware_version);
                cui_badge(ui, fw_badge, .tone = snap->has_telemetry ? CUI_TONE_INFO : CUI_TONE_NEUTRAL, .size = CUI_SIZE_SM);
            }
            float batt_val = snap->has_telemetry ? ((float)snap->battery_percent / 100.0f) : 0.0f;
            cui_tone batt_tone = CUI_TONE_ACCENT;
            if (snap->has_telemetry) {
                batt_tone = (snap->battery_percent <= 20u) ? CUI_TONE_DANGER
                          : (snap->battery_percent <= 45u) ? CUI_TONE_WARNING
                                                           : CUI_TONE_SUCCESS;
            }
            cui_progress(ui, batt_val, .tone = batt_tone, .height = 6);
        }
    }
}

static void render_tab_ambient(cui_ctx *ui, app_state_t *st, ui_local_state_t *u, uint8_t anc_max_lvl, bool can_send) {
    float max_f = (float)(anc_max_lvl >= 1u ? anc_max_lvl : 10u);
    if (u->anc_strength > max_f) {
        u->anc_strength = max_f;
    }
    cui_disabled_scope(ui, !can_send) {
        static const cui_choice modes[3] = {
            { "Noise Cancellation", "Block engine hum and ambient chatter", CUI_ICON_SHIELD, "ANC" },
            { "Normal",             "Standard listening with processing off", CUI_ICON_VOLUME_2, NULL },
            { "Transparency",       "Hear surroundings and voices clearly", CUI_ICON_MIC, NULL }
        };
        if (cui_radio_cards(ui, "ambient-mode-cards", modes, 3, &u->ambient_idx, .columns = 1)) {
            push_anc_command(st, u, anc_max_lvl, false);
            cui_toast(ui, sc_ambient_mode_name(ambient_ui_to_proto(u->ambient_idx)),
                      .tone = CUI_TONE_INFO, .duration = 2.0f);
        }

        cui_disabled_scope(ui, u->ambient_idx != 0) {
            cui_card(ui, .pad = 12, .gap = 8) {
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                    cui_text(ui, "ANC Scene & Intensity", .font = CUI_FONT_MEDIUM, .size = 13);
                    cui_spacer(ui);
                    char lvl_txt[32];
                    snprintf(lvl_txt, sizeof(lvl_txt), "%s · %.0f/%u",
                             sc_anc_submode_name((sc_anc_submode_t)u->anc_submode_idx),
                             (double)u->anc_strength, (unsigned)anc_max_lvl);
                    cui_badge(ui, lvl_txt, .tone = CUI_TONE_ACCENT, .size = CUI_SIZE_SM);
                }

                static const char *const sub_labels[3] = { "Transport", "Indoor", "Outdoor" };
                if (cui_segmented(ui, "anc-submode", sub_labels, 3, &u->anc_submode_idx, .full_width = true, .size = CUI_SIZE_SM)) {
                    push_anc_command(st, u, anc_max_lvl, false);
                }

                const char *slider_fmt = (anc_max_lvl == 5u) ? "%.0f / 5" : "%.0f / 10";
                if (cui_slider(ui, "ANC Intensity", &u->anc_strength, 1.0f, max_f,
                               .step = 1.0f, .show_value = true, .format = slider_fmt)) {
                    u->anc_strength_pending = true;
                }
            }
        }
    }
}

static void render_tab_equalizer(cui_ctx *ui, app_state_t *st, ui_local_state_t *u, bool can_send) {
    static const char *const preset_names[SC_EQ_PRESET_COUNT] = {
        "Soundcore Signature",
        "Bass Booster",
        "Acoustic",
        "Flat",
        "Custom"
    };

    cui_disabled_scope(ui, !can_send) {
        cui_card(ui, .pad = 12, .gap = 10) {
            if (cui_select(ui, "eq-preset", preset_names, SC_EQ_PRESET_COUNT, &u->eq_preset_idx,
                           .label = "Equalizer Preset", .width = CUI_FILL)) {
                if (u->eq_preset_idx != SC_EQ_PRESET_CUSTOM) {
                    uint8_t bands[SC_EQ_BAND_COUNT];
                    sc_eq_preset_bands((sc_eq_preset_t)u->eq_preset_idx, bands);
                    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                        u->eq_db[i] = sc_eq_byte_to_db(bands[i]);
                    }
                    u->eq_dirty = false;
                    push_eq_command(st, u);
                    cui_toast(ui, "Preset Applied", .description = preset_names[u->eq_preset_idx],
                              .tone = CUI_TONE_SUCCESS, .duration = 2.0f);
                }
            }

            cui_separator(ui);

            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER) {
                cui_text(ui, "8-Band Graphic EQ", .font = CUI_FONT_MEDIUM, .size = 13);
                cui_spacer(ui);
                if (u->eq_dirty) {
                    cui_badge(ui, "Pending Apply", .tone = CUI_TONE_WARNING, .size = CUI_SIZE_SM);
                } else {
                    cui_text(ui, "-12.0 .. +12.0 dB", .size = 11, .color = CUI_COLOR_TEXT_MUTED);
                }
            }

            /* 8 vertical dB faders spanning 100Hz to 12.8kHz */
            cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 2, .pad_y = 2) {
                for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                    char fid[16];
                    snprintf(fid, sizeof(fid), "eq-b-%u", (unsigned)i);
                    cui_push_id(ui, fid);
                    cui_column(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 4) {
                        if (cui_fader(ui, "##band", &u->eq_db[i], SC_EQ_DB_MIN, SC_EQ_DB_MAX,
                                      .label = "##band",
                                      .step = 0.1f,
                                      .format = "%+.1f",
                                      .length = 128.0f,
                                      .reset = 0.0f)) {
                            if (u->eq_db[i] < SC_EQ_DB_MIN) u->eq_db[i] = SC_EQ_DB_MIN;
                            if (u->eq_db[i] > SC_EQ_DB_MAX) u->eq_db[i] = SC_EQ_DB_MAX;
                            u->eq_preset_idx = SC_EQ_PRESET_CUSTOM;
                            u->eq_dirty = true;
                        }
                        cui_text(ui, sc_eq_band_label(i), .size = 9.5f,
                                 .color = CUI_COLOR_TEXT_SECONDARY,
                                 .align = CUI_TEXT_CENTER, .nowrap = true);
                    }
                    cui_pop_id(ui);
                }
            }

            cui_row(ui, .width = CUI_FILL, .gap = 10) {
                if (cui_button(ui, "Apply EQ",
                               .variant = CUI_BUTTON_PRIMARY,
                               .icon = CUI_ICON_CHECK,
                               .width = CUI_FILL)) {
                    push_eq_command(st, u);
                    u->eq_dirty = false;
                    cui_toast(ui, "Equalizer Sent",
                              .description = preset_names[u->eq_preset_idx],
                              .tone = CUI_TONE_SUCCESS, .duration = 2.0f);
                }
                if (cui_button(ui, "Reset to Flat",
                               .variant = CUI_BUTTON_OUTLINE,
                               .icon = CUI_ICON_ROTATE_CCW,
                               .width = CUI_FILL)) {
                    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                        u->eq_db[i] = 0.0f;
                    }
                    u->eq_preset_idx = SC_EQ_PRESET_FLAT;
                    u->eq_dirty = false;
                    push_eq_command(st, u);
                    cui_toast(ui, "EQ Reset to Flat (0.0 dB)", .tone = CUI_TONE_INFO, .duration = 2.0f);
                }
            }
        }
    }
}

static void render_tab_inspector(cui_ctx *ui, app_state_t *st, const ui_snapshot_t *snap, bool can_send) {
    cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 8) {
        char count_str[32];
        snprintf(count_str, sizeof(count_str), "%u frame%s",
                 (unsigned)snap->log_count, snap->log_count == 1u ? "" : "s");
        cui_text(ui, count_str, .font = CUI_FONT_MONO, .size = 12, .color = CUI_COLOR_TEXT_SECONDARY);
        cui_spacer(ui);
        if (cui_button(ui, "Poll 01 01",
                       .size = CUI_SIZE_SM,
                       .variant = CUI_BUTTON_OUTLINE,
                       .icon = CUI_ICON_ACTIVITY,
                       .disabled = !can_send)) {
            sc_worker_cmd_t cmd;
            memset(&cmd, 0, sizeof(cmd));
            cmd.type = SC_WCMD_REQ_STATE;
            app_state_push_cmd(st, &cmd);
        }
        if (cui_button(ui, "Clear",
                       .size = CUI_SIZE_SM,
                       .variant = CUI_BUTTON_GHOST,
                       .icon = CUI_ICON_TRASH_2,
                       .disabled = snap->log_count == 0u)) {
            app_state_clear_logs(st);
        }
    }

    if (snap->log_count == 0u) {
        cui_empty_state(ui, "No RFCOMM frames yet",
                        .icon = CUI_ICON_TERMINAL,
                        .description = "Connect to your Soundcore R60i or enable Demo Mode to inspect outbound and inbound hex packets.");
        return;
    }

    /* Render newest packets first for immediate live visibility */
    cui_column(ui, .width = CUI_FILL, .gap = 8) {
        for (size_t rev = 0u; rev < snap->log_count; ++rev) {
            const sc_packet_log_entry_t *e = &snap->logs[snap->log_count - 1u - rev];
            char hex_buf[SC_MAX_PACKET_LEN * 3u + 8u];
            sc_format_hex(e->raw, e->raw_len, hex_buf, sizeof(hex_buf));

            char cmd_buf[64];
            snprintf(cmd_buf, sizeof(cmd_buf), "%02X %02X · %s",
                     e->cmd[0], e->cmd[1], sc_command_name(e->cmd[0], e->cmd[1]));

            char meta_buf[32];
            snprintf(meta_buf, sizeof(meta_buf), "%uB %s",
                     (unsigned)e->raw_len, e->checksum_ok ? "OK" : "BAD");

            cui_push_id_int(ui, (int)(e->seq & 0x7FFFFFFFu));
            cui_box(ui, .width = CUI_FILL, .bg = CUI_COLOR_SURFACE, .border = 1.0f,
                    .border_color = e->checksum_ok ? CUI_COLOR_BORDER : CUI_COLOR_DANGER,
                    .radius = 10.0f, .pad = 10.0f, .gap = 5.0f) {
                cui_row(ui, .width = CUI_FILL, .align = CUI_ALIGN_CENTER, .gap = 6) {
                    cui_text(ui, e->timestamp, .font = CUI_FONT_MONO, .size = 11,
                             .color = CUI_COLOR_TEXT_MUTED, .tabular = true);
                    cui_badge(ui, e->is_outbound ? "TX" : "RX",
                              .tone = e->is_outbound ? CUI_TONE_INFO
                                    : (e->checksum_ok ? CUI_TONE_SUCCESS : CUI_TONE_DANGER),
                              .size = CUI_SIZE_SM);
                    cui_text(ui, cmd_buf, .font = CUI_FONT_MEDIUM, .size = 12,
                             .width = CUI_FILL, .nowrap = true);
                    cui_badge(ui, meta_buf,
                              .tone = e->checksum_ok ? CUI_TONE_NEUTRAL : CUI_TONE_DANGER,
                              .size = CUI_SIZE_SM);
                }
                cui_text(ui, hex_buf, .font = CUI_FONT_MONO, .size = 11,
                         .color = CUI_COLOR_TEXT_SECONDARY, .width = CUI_FILL, .line_height = 1.35f);
            }
            cui_pop_id(ui);
        }
    }
}

int main(void) {
    cui_app *app = cui_app_create(&(cui_app_desc){
        .title = "SoundcoreC",
        .width = 420,
        .height = 720,
        .min_width = 390,
        .min_height = 600,
        .theme = CUI_THEME_DARK,
        .accent = CUI_ACCENT_BLUE
    });
    if (!app) {
        return 1;
    }

    app_state_t state;
    if (!app_state_init(&state, (HWND)cui_app_native_window(app))) {
        cui_app_destroy(app);
        return 1;
    }

    bt_rfcomm_ctx_t *bt = bt_rfcomm_start(&state);
    if (!bt) {
        app_state_destroy(&state);
        cui_app_destroy(app);
        return 1;
    }

    ui_local_state_t ui_state;
    memset(&ui_state, 0, sizeof(ui_state));
    ui_state.anc_strength = 8.0f;
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        ui_state.eq_db[i] = 0.0f;
    }

    static const char *const tab_names[3] = { "Ambient", "Equalizer", "Inspector" };
    static const char *const tab_icons[3] = { CUI_ICON_SHIELD, CUI_ICON_SLIDERS_HORIZONTAL, CUI_ICON_TERMINAL };

    while (cui_app_frame(app)) {
        cui_ctx *ui = cui_app_ui(app);

        /* Drain pending worker-thread toast notifications on UI thread */
        sc_ui_toast_t toast;
        while (app_state_pop_toast(&state, &toast)) {
            cui_toast(ui, toast.title,
                      .description = toast.description[0] ? toast.description : NULL,
                      .tone = (cui_tone)toast.tone);
        }

        ui_snapshot_t snap;
        take_snapshot(&state, &snap);
        sync_local_from_snapshot(&ui_state, &snap);

        /* Debounce continuous ANC slider drags while guaranteeing final delivery */
        if (ui_state.anc_strength_pending) {
            double now = cui_time(ui);
            bool mouse_held = cui_mouse_down(ui, CUI_MOUSE_LEFT);
            if (!mouse_held || (now - ui_state.last_anc_drag_send) >= 0.12) {
                ui_state.anc_strength_pending = false;
                ui_state.last_anc_drag_send = now;
                push_anc_command(&state, &ui_state, snap.anc_max_level, true);
            } else {
                cui_request_wakeup(ui, 0.06f);
            }
        }

        bool can_send = (snap.conn_status == SC_CONN_CONNECTED);

        cui_column(ui, .width = CUI_FILL, .height = CUI_FILL,
                   .bg = CUI_COLOR_BACKGROUND, .pad = 12, .gap = 8) {
            render_header(ui, &state, &ui_state, &snap);
            render_device_card(ui, &state, &ui_state, &snap);

            cui_tabs(ui, "main-tabs", tab_names, 3, &ui_state.active_tab,
                     .variant = CUI_TABS_PILL, .icons = tab_icons, .full_width = true);

            cui_scroll(ui, .id = "tab-scroll", .width = CUI_FILL, .height = CUI_FILL,
                       .gap = 8, .fade_edges = true) {
                switch (ui_state.active_tab) {
                case 0:
                    render_tab_ambient(ui, &state, &ui_state, snap.anc_max_level, can_send);
                    break;
                case 1:
                    render_tab_equalizer(ui, &state, &ui_state, can_send);
                    break;
                default:
                    render_tab_inspector(ui, &state, &snap, can_send);
                    break;
                }
            }
        }
    }

    bt_rfcomm_stop(bt);
    app_state_destroy(&state);
    cui_app_destroy(app);
    return 0;
}
