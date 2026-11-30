#include "soundcore_proto.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

const uint8_t SC_OUTBOUND_HEADER[SC_HDR_LEN] = { 0x08u, 0xEEu, 0x00u, 0x00u, 0x00u };
const uint8_t SC_INBOUND_HEADER[SC_HDR_LEN]  = { 0x09u, 0xFFu, 0x00u, 0x00u, 0x01u };

static const uint8_t SC_PRESET_BANDS_TABLE[SC_EQ_PRESET_COUNT][SC_EQ_BAND_COUNT] = {
    /* Signature (0x0000): neutral 0.0 dB reference curve */
    { 120u, 120u, 120u, 120u, 120u, 120u, 120u, 120u },
    /* Bass Booster (0x0002): +4.0, +3.0, +1.0, 0, 0, 0, 0, 0 dB */
    { 160u, 150u, 130u, 120u, 120u, 120u, 120u, 120u },
    /* Acoustic (0x0001): +4.0, +1.0, +2.0, +2.0, +4.0, +4.0, +4.0, +2.0 dB */
    { 160u, 130u, 140u, 140u, 160u, 160u, 160u, 140u },
    /* Flat (0x0009): 0.0 dB across all 8 bands */
    { 120u, 120u, 120u, 120u, 120u, 120u, 120u, 120u },
    /* Custom (0xFEFE): starts at flat until adjusted */
    { 120u, 120u, 120u, 120u, 120u, 120u, 120u, 120u }
};

static const char *const SC_EQ_BAND_LABELS[SC_EQ_BAND_COUNT] = {
    "100Hz", "200Hz", "400Hz", "800Hz", "1.6kHz", "3.2kHz", "6.4kHz", "12.8kHz"
};

bool sc_is_safe_outbound_cmd(uint8_t cmd0, uint8_t cmd1) {
    /* Strict allowlist: never permit OTA / DFU / bootloader commands. */
    if (cmd0 == SC_CMD_STATE_0 && cmd1 == SC_CMD_STATE_1) {
        return true;
    }
    if (cmd0 == SC_CMD_ANC_SET_0 && cmd1 == SC_CMD_ANC_SET_1) {
        return true;
    }
    if (cmd0 == SC_CMD_EQ_SET_0 && cmd1 == SC_CMD_EQ_SET_1) {
        return true;
    }
    if (cmd0 == SC_CMD_EQ_D1202_0 && cmd1 == SC_CMD_EQ_D1202_1) {
        return true;
    }
    return false;
}

uint8_t sc_compute_checksum(const uint8_t *data, size_t len, sc_checksum_mode_t mode) {
    if (!data || len == 0u) {
        return 0u;
    }
    if (mode == SC_CHECKSUM_SUM8) {
        uint8_t sum = 0u;
        for (size_t i = 0u; i < len; ++i) {
            sum = (uint8_t)(sum + data[i]);
        }
        return sum;
    }
    uint8_t x = 0u;
    for (size_t i = 0u; i < len; ++i) {
        x ^= data[i];
    }
    return x;
}

uint8_t sc_clamp_eq_byte(int value) {
    if (value < (int)SC_EQ_BYTE_MIN) {
        return (uint8_t)SC_EQ_BYTE_MIN;
    }
    if (value > (int)SC_EQ_BYTE_MAX) {
        return (uint8_t)SC_EQ_BYTE_MAX;
    }
    return (uint8_t)value;
}

uint8_t sc_eq_db_to_byte(float db) {
    if (db < SC_EQ_DB_MIN) {
        db = SC_EQ_DB_MIN;
    } else if (db > SC_EQ_DB_MAX) {
        db = SC_EQ_DB_MAX;
    }
    long mapped = lroundf((db + 12.0f) * 10.0f);
    return sc_clamp_eq_byte((int)mapped);
}

float sc_eq_byte_to_db(uint8_t byte_val) {
    uint8_t clamped = sc_clamp_eq_byte((int)byte_val);
    return ((float)clamped - 120.0f) / 10.0f;
}

uint16_t sc_eq_preset_to_id(sc_eq_preset_t preset) {
    switch (preset) {
    case SC_EQ_PRESET_SIGNATURE:    return SC_EQ_ID_SIGNATURE;
    case SC_EQ_PRESET_BASS_BOOSTER: return SC_EQ_ID_BASS_BOOST;
    case SC_EQ_PRESET_ACOUSTIC:     return SC_EQ_ID_ACOUSTIC;
    case SC_EQ_PRESET_FLAT:         return SC_EQ_ID_FLAT;
    case SC_EQ_PRESET_CUSTOM:
    default:                        return SC_EQ_ID_CUSTOM;
    }
}

sc_eq_preset_t sc_eq_id_to_preset(uint16_t id) {
    switch (id) {
    case SC_EQ_ID_SIGNATURE:  return SC_EQ_PRESET_SIGNATURE;
    case SC_EQ_ID_BASS_BOOST: return SC_EQ_PRESET_BASS_BOOSTER;
    case SC_EQ_ID_ACOUSTIC:   return SC_EQ_PRESET_ACOUSTIC;
    case SC_EQ_ID_FLAT:       return SC_EQ_PRESET_FLAT;
    default:                  return SC_EQ_PRESET_CUSTOM;
    }
}

const char *sc_eq_preset_name(sc_eq_preset_t preset) {
    switch (preset) {
    case SC_EQ_PRESET_SIGNATURE:    return "Soundcore Signature";
    case SC_EQ_PRESET_BASS_BOOSTER: return "Bass Booster";
    case SC_EQ_PRESET_ACOUSTIC:     return "Acoustic";
    case SC_EQ_PRESET_FLAT:         return "Flat";
    case SC_EQ_PRESET_CUSTOM:
    default:                        return "Custom";
    }
}

void sc_eq_preset_bands(sc_eq_preset_t preset, uint8_t out_bands[SC_EQ_BAND_COUNT]) {
    if (!out_bands) {
        return;
    }
    int idx = (int)preset;
    if (idx < 0 || idx >= (int)SC_EQ_PRESET_COUNT) {
        idx = (int)SC_EQ_PRESET_FLAT;
    }
    memcpy(out_bands, SC_PRESET_BANDS_TABLE[idx], SC_EQ_BAND_COUNT);
}

const char *sc_eq_band_label(size_t index) {
    if (index >= SC_EQ_BAND_COUNT) {
        return "";
    }
    return SC_EQ_BAND_LABELS[index];
}

const char *sc_ambient_mode_name(sc_ambient_mode_t mode) {
    switch (mode) {
    case SC_AMBIENT_ANC:          return "Noise Cancellation";
    case SC_AMBIENT_TRANSPARENCY: return "Transparency";
    case SC_AMBIENT_NORMAL:       return "Normal";
    default:                      return "Unknown";
    }
}

const char *sc_anc_submode_name(sc_anc_submode_t sub) {
    switch (sub) {
    case SC_ANC_SUB_TRANSPORT: return "Transport";
    case SC_ANC_SUB_INDOOR:    return "Indoor";
    case SC_ANC_SUB_OUTDOOR:   return "Outdoor";
    default:                   return "Custom";
    }
}

const char *sc_command_name(uint8_t cmd0, uint8_t cmd1) {
    if (cmd0 == SC_CMD_STATE_0 && cmd1 == SC_CMD_STATE_1) {
        return "State Sync";
    }
    if (cmd0 == SC_CMD_STATE_0 && cmd1 == 0x7Fu) {
        return "Link Ready";
    }
    if (cmd0 == SC_CMD_STATE_0 && (cmd1 == SC_CMD_BATTERY_EVT_1 || cmd1 == SC_CMD_BATTERY_CHG_1)) {
        return "Battery Event";
    }
    if (cmd0 == SC_CMD_ANC_SET_0 && (cmd1 == SC_CMD_ANC_SET_1 || cmd1 == SC_CMD_ANC_EVT_1)) {
        return "Ambient/ANC";
    }
    if (cmd0 == SC_CMD_EQ_SET_0 && (cmd1 == SC_CMD_EQ_SET_1 || cmd1 == SC_CMD_EQ_EVT_1)) {
        return "Equalizer";
    }
    if (cmd0 == SC_CMD_EQ_D1202_0 && cmd1 == SC_CMD_EQ_D1202_1) {
        return "Equalizer (R60i)";
    }
    return "Vendor Frame";
}

static size_t encode_framed_packet(uint8_t *out_buf,
                                   size_t out_cap,
                                   const uint8_t header[SC_HDR_LEN],
                                   uint8_t cmd0,
                                   uint8_t cmd1,
                                   const uint8_t *payload,
                                   uint16_t payload_len,
                                   sc_checksum_mode_t csum_mode) {
    if (!out_buf || payload_len > SC_MAX_PAYLOAD_LEN) {
        return 0u;
    }
    if (payload_len > 0u && !payload) {
        return 0u;
    }

    uint16_t total_len = (uint16_t)(SC_MIN_PACKET_LEN + payload_len);
    if (out_cap < (size_t)total_len) {
        return 0u;
    }

    memcpy(out_buf, header, SC_HDR_LEN);
    out_buf[5] = cmd0;
    out_buf[6] = cmd1;
    out_buf[7] = (uint8_t)(total_len & 0xFFu);
    out_buf[8] = (uint8_t)((total_len >> 8) & 0xFFu);

    if (payload_len > 0u) {
        memcpy(out_buf + 9, payload, payload_len);
    }

    out_buf[total_len - 1u] = sc_compute_checksum(out_buf, (size_t)(total_len - 1u), csum_mode);
    return (size_t)total_len;
}

size_t sc_encode_packet(uint8_t *out_buf,
                        size_t out_cap,
                        uint8_t cmd0,
                        uint8_t cmd1,
                        const uint8_t *payload,
                        uint16_t payload_len,
                        sc_checksum_mode_t csum_mode) {
    if (!sc_is_safe_outbound_cmd(cmd0, cmd1)) {
        return 0u;
    }
    return encode_framed_packet(out_buf, out_cap, SC_OUTBOUND_HEADER, cmd0, cmd1, payload, payload_len, csum_mode);
}

size_t sc_encode_state_request(uint8_t *out_buf, size_t out_cap, sc_checksum_mode_t csum_mode) {
    return sc_encode_packet(out_buf, out_cap, SC_CMD_STATE_0, SC_CMD_STATE_1, NULL, 0u, csum_mode);
}

static uint8_t pack_anc_param(sc_ambient_mode_t mode, sc_anc_submode_t submode, uint8_t strength) {
    if (mode != SC_AMBIENT_ANC) {
        return 0x00u;
    }
    uint8_t sub = (uint8_t)submode;
    if (sub > (uint8_t)SC_ANC_SUB_OUTDOOR) {
        sub = (uint8_t)SC_ANC_SUB_TRANSPORT;
    }
    uint8_t lvl = strength;
    if (lvl < 1u) {
        lvl = 1u;
    } else if (lvl > 10u) {
        lvl = 10u;
    }
    return (uint8_t)(((lvl & 0x0Fu) << 4) | (sub & 0x0Fu));
}

static void unpack_anc_param(uint8_t param, sc_anc_submode_t *out_sub, uint8_t *out_lvl) {
    uint8_t hi = (uint8_t)((param >> 4) & 0x0Fu);
    uint8_t lo = (uint8_t)(param & 0x0Fu);

    if (hi > 0u) {
        *out_sub = (lo <= (uint8_t)SC_ANC_SUB_OUTDOOR) ? (sc_anc_submode_t)lo : SC_ANC_SUB_TRANSPORT;
        *out_lvl = (hi > 10u) ? 10u : hi;
    } else if (lo <= (uint8_t)SC_ANC_SUB_OUTDOOR) {
        *out_sub = (sc_anc_submode_t)lo;
        *out_lvl = 8u;
    } else {
        *out_sub = SC_ANC_SUB_TRANSPORT;
        *out_lvl = (lo > 10u) ? 10u : lo;
    }
}

size_t sc_encode_set_anc(uint8_t *out_buf,
                         size_t out_cap,
                         sc_ambient_mode_t mode,
                         sc_anc_submode_t submode,
                         uint8_t strength,
                         sc_checksum_mode_t csum_mode) {
    uint8_t mode_byte = (uint8_t)mode;
    if (mode_byte > (uint8_t)SC_AMBIENT_NORMAL) {
        mode_byte = (uint8_t)SC_AMBIENT_NORMAL;
    }
    uint8_t payload[2];
    payload[0] = mode_byte;
    payload[1] = pack_anc_param((sc_ambient_mode_t)mode_byte, submode, strength);
    return sc_encode_packet(out_buf, out_cap, SC_CMD_ANC_SET_0, SC_CMD_ANC_SET_1, payload, 2u, csum_mode);
}

size_t sc_encode_set_eq(uint8_t *out_buf,
                        size_t out_cap,
                        uint16_t preset_id,
                        const uint8_t bands[SC_EQ_BAND_COUNT],
                        sc_checksum_mode_t csum_mode) {
    if (!bands) {
        return 0u;
    }
    uint8_t payload[2u + SC_EQ_BAND_COUNT];
    payload[0] = (uint8_t)(preset_id & 0xFFu);
    payload[1] = (uint8_t)((preset_id >> 8) & 0xFFu);
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        payload[2u + i] = sc_clamp_eq_byte((int)bands[i]);
    }
    return sc_encode_packet(out_buf, out_cap, SC_CMD_EQ_SET_0, SC_CMD_EQ_SET_1, payload, (uint16_t)sizeof(payload), csum_mode);
}

size_t sc_encode_set_anc_d1202(uint8_t *out_buf,
                               size_t out_cap,
                               const uint8_t sound_modes[8],
                               sc_checksum_mode_t csum_mode) {
    if (!sound_modes) {
        return 0u;
    }
    return sc_encode_packet(out_buf, out_cap, SC_CMD_ANC_SET_0, SC_CMD_ANC_SET_1,
                            sound_modes, 8u, csum_mode);
}

size_t sc_encode_set_eq_d1202(uint8_t *out_buf,
                              size_t out_cap,
                              uint16_t preset_id,
                              const uint8_t bands[SC_EQ_BAND_COUNT],
                              const uint8_t hear_id_46[46],
                              bool has_hear_id,
                              sc_checksum_mode_t csum_mode) {
    if (!bands) {
        return 0u;
    }

    uint8_t eq20[20];
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        eq20[i] = sc_clamp_eq_byte((int)bands[i]);
    }
    eq20[8] = SC_EQ_BYTE_FLAT;
    eq20[9] = 0u; /* 10th invisible band (-12.0 dB) per D1202 common_settings_type_2 */
    memcpy(eq20 + 10u, eq20, 10u);

    uint8_t payload[114];
    size_t idx = 0u;
    payload[idx++] = (uint8_t)(preset_id & 0xFFu);
    payload[idx++] = (uint8_t)((preset_id >> 8) & 0xFFu);
    payload[idx++] = 0u; /* hear_id favorite_music_genre (2 bytes) */
    payload[idx++] = 0u;
    memcpy(payload + idx, eq20, 20u);
    idx += 20u;
    payload[idx++] = 0u; /* unknown (2 bytes) */
    payload[idx++] = 0u;

    if (has_hear_id && hear_id_46) {
        memcpy(payload + idx, hear_id_46, 46u);
        payload[idx] = 0u; /* keep hear_id disabled when applying EQ */
    } else {
        payload[idx] = 0u; /* hear_id is_enabled = false */
        memset(payload + idx + 1u, SC_EQ_BYTE_FLAT, 20u);
        memset(payload + idx + 21u, 0, 4u); /* timestamp */
        payload[idx + 25u] = 2u;            /* hear_id_type */
        memset(payload + idx + 26u, SC_EQ_BYTE_FLAT, 20u);
    }
    idx += 46u;

    for (size_t j = 0u; j < 20u; ++j) {
        payload[idx++] = eq20[j];
        payload[idx++] = 0u;
    }
    payload[idx++] = 0u;
    payload[idx++] = 0u;

    return sc_encode_packet(out_buf, out_cap, SC_CMD_EQ_D1202_0, SC_CMD_EQ_D1202_1,
                            payload, (uint16_t)idx, csum_mode);
}

sc_decode_status_t sc_decode_inbound_packet(const uint8_t *buf,
                                            size_t buf_len,
                                            sc_checksum_mode_t csum_mode,
                                            sc_packet_t *out_pkt) {
    if (!buf || !out_pkt) {
        return SC_DECODE_BAD_LENGTH;
    }
    if (buf_len < SC_HDR_LEN) {
        return SC_DECODE_INCOMPLETE;
    }
    if (memcmp(buf, SC_INBOUND_HEADER, SC_HDR_LEN) != 0) {
        return SC_DECODE_BAD_HEADER;
    }
    if (buf_len < SC_MIN_PACKET_LEN) {
        return SC_DECODE_INCOMPLETE;
    }

    uint16_t total_len = (uint16_t)buf[7] | (uint16_t)((uint16_t)buf[8] << 8);
    if (total_len < SC_MIN_PACKET_LEN || total_len > SC_MAX_PACKET_LEN) {
        return SC_DECODE_BAD_LENGTH;
    }
    if (buf_len < (size_t)total_len) {
        return SC_DECODE_INCOMPLETE;
    }

    uint8_t expected_csum = sc_compute_checksum(buf, (size_t)(total_len - 1u), csum_mode);
    uint8_t actual_csum = buf[total_len - 1u];
    if (actual_csum != expected_csum) {
        return SC_DECODE_BAD_CHECKSUM;
    }

    memset(out_pkt, 0, sizeof(*out_pkt));
    out_pkt->cmd[0] = buf[5];
    out_pkt->cmd[1] = buf[6];
    out_pkt->total_len = total_len;
    out_pkt->payload_len = (uint16_t)(total_len - SC_MIN_PACKET_LEN);
    out_pkt->checksum = actual_csum;
    if (out_pkt->payload_len > 0u) {
        memcpy(out_pkt->payload, buf + 9, out_pkt->payload_len);
    }
    return SC_DECODE_OK;
}

static size_t find_header_offset(const uint8_t *buf, size_t len) {
    if (len < SC_HDR_LEN) {
        return len;
    }
    for (size_t i = 0u; i + SC_HDR_LEN <= len; ++i) {
        if (memcmp(buf + i, SC_INBOUND_HEADER, SC_HDR_LEN) == 0) {
            return i;
        }
    }
    return len;
}

sc_decode_status_t sc_stream_extract_inbound(uint8_t *rx_buf,
                                             size_t *rx_len,
                                             sc_checksum_mode_t csum_mode,
                                             sc_packet_t *out_pkt,
                                             uint8_t *out_raw,
                                             size_t out_raw_cap,
                                             size_t *out_raw_len) {
    if (out_raw_len) {
        *out_raw_len = 0u;
    }
    if (!rx_buf || !rx_len || !out_pkt) {
        return SC_DECODE_BAD_LENGTH;
    }

    while (*rx_len > 0u) {
        size_t hdr_off = find_header_offset(rx_buf, *rx_len);
        if (hdr_off == *rx_len) {
            /* Keep at most 4 trailing bytes that could start SC_INBOUND_HEADER */
            size_t keep = 0u;
            size_t max_tail = (*rx_len < SC_HDR_LEN - 1u) ? *rx_len : (SC_HDR_LEN - 1u);
            for (size_t k = max_tail; k > 0u; --k) {
                if (memcmp(rx_buf + (*rx_len - k), SC_INBOUND_HEADER, k) == 0) {
                    keep = k;
                    break;
                }
            }
            if (keep > 0u && keep < *rx_len) {
                memmove(rx_buf, rx_buf + (*rx_len - keep), keep);
            }
            *rx_len = keep;
            return SC_DECODE_INCOMPLETE;
        }

        if (hdr_off > 0u) {
            memmove(rx_buf, rx_buf + hdr_off, *rx_len - hdr_off);
            *rx_len -= hdr_off;
        }

        if (*rx_len < SC_MIN_PACKET_LEN) {
            return SC_DECODE_INCOMPLETE;
        }

        uint16_t total_len = (uint16_t)rx_buf[7] | (uint16_t)((uint16_t)rx_buf[8] << 8);
        if (total_len < SC_MIN_PACKET_LEN || total_len > SC_MAX_PACKET_LEN) {
            /* Corrupted length field; advance past first header byte to resync */
            memmove(rx_buf, rx_buf + 1u, *rx_len - 1u);
            *rx_len -= 1u;
            return SC_DECODE_BAD_LENGTH;
        }

        if (*rx_len < (size_t)total_len) {
            return SC_DECODE_INCOMPLETE;
        }

        if (out_raw && out_raw_cap > 0u) {
            size_t copy_n = ((size_t)total_len < out_raw_cap) ? (size_t)total_len : out_raw_cap;
            memcpy(out_raw, rx_buf, copy_n);
            if (out_raw_len) {
                *out_raw_len = copy_n;
            }
        }

        sc_decode_status_t st = sc_decode_inbound_packet(rx_buf, (size_t)total_len, csum_mode, out_pkt);
        if (st == SC_DECODE_OK) {
            memmove(rx_buf, rx_buf + total_len, *rx_len - (size_t)total_len);
            *rx_len -= (size_t)total_len;
            return SC_DECODE_OK;
        }

        /* Bad checksum: drop the malformed frame header byte or frame so stream stays alive */
        if (st == SC_DECODE_BAD_CHECKSUM) {
            out_pkt->cmd[0] = rx_buf[5];
            out_pkt->cmd[1] = rx_buf[6];
            out_pkt->total_len = total_len;
            memmove(rx_buf, rx_buf + total_len, *rx_len - (size_t)total_len);
            *rx_len -= (size_t)total_len;
            return SC_DECODE_BAD_CHECKSUM;
        }

        memmove(rx_buf, rx_buf + 1u, *rx_len - 1u);
        *rx_len -= 1u;
        return st;
    }

    return SC_DECODE_INCOMPLETE;
}

static uint8_t normalize_battery_byte(uint8_t raw, bool offset_one_ten_scale) {
    if (offset_one_ten_scale) {
        if (raw <= 9u) {
            return (uint8_t)((raw + 1u) * 10u);
        }
        if (raw == 10u) {
            return 100u;
        }
    }
    if (raw <= 5u) {
        return (uint8_t)(raw * 20u);
    }
    if (raw <= 10u) {
        return (uint8_t)(raw * 10u);
    }
    if (raw > 100u) {
        return 100u;
    }
    return raw;
}

static bool is_fw_string_at(const uint8_t *p) {
    return isdigit(p[0]) && isdigit(p[1]) && p[2] == '.' && isdigit(p[3]) && isdigit(p[4]);
}

static void copy_ascii_clean(char *dst, size_t cap, const uint8_t *src, size_t len) {
    if (!dst || cap == 0u) {
        return;
    }
    size_t out = 0u;
    for (size_t i = 0u; i < len && out + 1u < cap; ++i) {
        if (src[i] >= 0x20u && src[i] <= 0x7Eu) {
            dst[out++] = (char)src[i];
        }
    }
    dst[out] = '\0';
}

bool sc_parse_inbound_payload(const sc_packet_t *pkt, sc_parsed_state_t *out_state) {
    if (!pkt || !out_state) {
        return false;
    }
    memset(out_state, 0, sizeof(*out_state));
    out_state->battery_left = -1;
    out_state->battery_right = -1;
    out_state->battery_case = -1;

    const uint8_t *p = pkt->payload;
    uint16_t n = pkt->payload_len;

    /* 0x01 0x01: Full device state update */
    if (pkt->cmd[0] == SC_CMD_STATE_0 && pkt->cmd[1] == SC_CMD_STATE_1) {
        /* Case A: TWS Dual-Bud layout with case FW (Soundcore R60i NC / D1202 family) */
        if (n >= 50u && is_fw_string_at(p + 6) &&
            (is_fw_string_at(p + 32) || memcmp(p + 16, "1202", 4u) == 0)) {
            bool has_l = (p[2] != 0xFFu);
            bool has_r = (p[3] != 0xFFu);
            if (has_l || has_r) {
                uint8_t l_pct = has_l ? normalize_battery_byte(p[2], true) : 100u;
                uint8_t r_pct = has_r ? normalize_battery_byte(p[3], true) : 100u;
                out_state->has_battery = true;
                out_state->battery_left = has_l ? (int8_t)l_pct : -1;
                out_state->battery_right = has_r ? (int8_t)r_pct : -1;
                if (has_l && has_r) {
                    out_state->battery_percent = (l_pct < r_pct) ? l_pct : r_pct;
                } else {
                    out_state->battery_percent = has_l ? l_pct : r_pct;
                }
                out_state->is_charging = (has_l && p[4] != 0u) || (has_r && p[5] != 0u);
            }
            if (p[37] != 0xFFu) {
                out_state->battery_case = (int8_t)normalize_battery_byte(p[37], true);
            }

            out_state->is_d1202 = true;
            out_state->has_firmware = true;
            copy_ascii_clean(out_state->firmware_version, sizeof(out_state->firmware_version), p + 6, 5u);
            copy_ascii_clean(out_state->serial_number, sizeof(out_state->serial_number), p + 16, 16u);

            out_state->has_eq = true;
            out_state->eq_preset_id = (uint16_t)p[38] | (uint16_t)((uint16_t)p[39] << 8);
            out_state->eq_preset = sc_eq_id_to_preset(out_state->eq_preset_id);
            for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                out_state->eq_bands[i] = sc_clamp_eq_byte((int)p[40u + i]);
            }

            if (n >= 107u) {
                out_state->has_d1202_hear_id = true;
                memcpy(out_state->d1202_hear_id, p + 61, 46u);
            }

            if (n >= 127u && p[119] <= (uint8_t)SC_AMBIENT_NORMAL) {
                out_state->has_ambient = true;
                out_state->has_anc_params = true;
                memcpy(out_state->d1202_sound_modes, p + 119, 8u);
                out_state->ambient_mode = (sc_ambient_mode_t)p[119];
                uint8_t lvl = (uint8_t)((p[120] >> 4) & 0x0Fu);
                out_state->anc_level = (lvl >= 1u && lvl <= 5u) ? lvl : 5u;
                /* D1202 MultiSceneAnc: 0=Transport, 1=Outdoor, 2=Indoor */
                if (p[125] == 1u) {
                    out_state->anc_submode = SC_ANC_SUB_OUTDOOR;
                } else if (p[125] == 2u) {
                    out_state->anc_submode = SC_ANC_SUB_INDOOR;
                } else {
                    out_state->anc_submode = SC_ANC_SUB_TRANSPORT;
                }
            }
            return true;
        }

        /* Case A2: Generic TWS Dual-Bud layout without case FW prefix (e.g. R50i / A3949 / A3959) */
        if (n >= 44u && is_fw_string_at(p + 6)) {
            bool has_l = (p[2] != 0xFFu);
            bool has_r = (p[3] != 0xFFu);
            if (has_l || has_r) {
                uint8_t l_pct = has_l ? normalize_battery_byte(p[2], false) : 100u;
                uint8_t r_pct = has_r ? normalize_battery_byte(p[3], false) : 100u;
                out_state->has_battery = true;
                out_state->battery_left = has_l ? (int8_t)l_pct : -1;
                out_state->battery_right = has_r ? (int8_t)r_pct : -1;
                out_state->battery_percent = (has_l && has_r)
                                                 ? ((l_pct < r_pct) ? l_pct : r_pct)
                                                 : (has_l ? l_pct : r_pct);
                out_state->is_charging = (has_l && p[4] != 0u) || (has_r && p[5] != 0u);
            }
            out_state->has_firmware = true;
            copy_ascii_clean(out_state->firmware_version, sizeof(out_state->firmware_version), p + 6, 5u);
            copy_ascii_clean(out_state->serial_number, sizeof(out_state->serial_number), p + 16, 16u);
            out_state->has_eq = true;
            out_state->eq_preset_id = (uint16_t)p[32] | (uint16_t)((uint16_t)p[33] << 8);
            out_state->eq_preset = sc_eq_id_to_preset(out_state->eq_preset_id);
            for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                out_state->eq_bands[i] = sc_clamp_eq_byte((int)p[34u + i]);
            }
            return true;
        }

        /* Case B: Standard single-device Soundcore layout (A3028 / Q30 family) */
        if (n >= 45u && is_fw_string_at(p + 40)) {
            out_state->has_battery = true;
            out_state->battery_percent = normalize_battery_byte(p[0], false);
            out_state->is_charging = (p[1] != 0u);

            out_state->has_eq = true;
            out_state->eq_preset_id = (uint16_t)p[2] | (uint16_t)((uint16_t)p[3] << 8);
            out_state->eq_preset = sc_eq_id_to_preset(out_state->eq_preset_id);
            for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                out_state->eq_bands[i] = sc_clamp_eq_byte((int)p[4u + i]);
            }

            out_state->has_ambient = true;
            out_state->has_anc_params = true;
            out_state->ambient_mode = (p[36] <= (uint8_t)SC_AMBIENT_NORMAL)
                                          ? (sc_ambient_mode_t)p[36]
                                          : SC_AMBIENT_NORMAL;
            out_state->anc_submode = (p[37] <= (uint8_t)SC_ANC_SUB_OUTDOOR)
                                         ? (sc_anc_submode_t)p[37]
                                         : SC_ANC_SUB_TRANSPORT;
            uint8_t cnc = p[39];
            out_state->anc_level = (cnc >= 1u && cnc <= 10u) ? cnc : 8u;

            out_state->has_firmware = true;
            copy_ascii_clean(out_state->firmware_version, sizeof(out_state->firmware_version), p + 40, 5u);
            if (n >= 61u) {
                copy_ascii_clean(out_state->serial_number, sizeof(out_state->serial_number), p + 45, 16u);
            }
            return true;
        }

        /* Case C: Compact SoundcoreC state packet (19 bytes) */
        if (n >= 19u) {
            out_state->has_battery = true;
            out_state->battery_percent = (p[0] > 100u) ? 100u : p[0];
            out_state->is_charging = (p[1] != 0u);

            out_state->has_firmware = true;
            copy_ascii_clean(out_state->firmware_version, sizeof(out_state->firmware_version), p + 2, 5u);

            out_state->has_ambient = true;
            out_state->ambient_mode = (p[7] <= (uint8_t)SC_AMBIENT_NORMAL)
                                          ? (sc_ambient_mode_t)p[7]
                                          : SC_AMBIENT_NORMAL;
            if (out_state->ambient_mode == SC_AMBIENT_ANC || p[8] != 0u) {
                out_state->has_anc_params = true;
                unpack_anc_param(p[8], &out_state->anc_submode, &out_state->anc_level);
            }

            out_state->has_eq = true;
            out_state->eq_preset_id = (uint16_t)p[9] | (uint16_t)((uint16_t)p[10] << 8);
            out_state->eq_preset = sc_eq_id_to_preset(out_state->eq_preset_id);
            for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                out_state->eq_bands[i] = sc_clamp_eq_byte((int)p[11u + i]);
            }
            return true;
        }

        return false;
    }

    /* 0x01 0x03 / 0x01 0x04: Battery push notification */
    if (pkt->cmd[0] == SC_CMD_STATE_0 && (pkt->cmd[1] == SC_CMD_BATTERY_EVT_1 || pkt->cmd[1] == SC_CMD_BATTERY_CHG_1)) {
        if (n >= 1u) {
            out_state->has_battery = true;
            if (pkt->cmd[1] == SC_CMD_BATTERY_CHG_1 && n >= 2u) {
                out_state->is_charging = (p[0] != 0u);
                out_state->battery_percent = normalize_battery_byte(p[1], false);
            } else {
                out_state->battery_percent = normalize_battery_byte(p[0], false);
                if (n >= 2u) {
                    out_state->is_charging = (p[1] != 0u);
                }
            }
            return true;
        }
        return false;
    }

    /* 0x06 0x81 / 0x06 0x01: Ambient Sound / ANC confirmation or push */
    if (pkt->cmd[0] == SC_CMD_ANC_SET_0 && (pkt->cmd[1] == SC_CMD_ANC_SET_1 || pkt->cmd[1] == SC_CMD_ANC_EVT_1)) {
        if (n >= 2u) {
            out_state->has_ambient = true;
            out_state->ambient_mode = (p[0] <= (uint8_t)SC_AMBIENT_NORMAL)
                                          ? (sc_ambient_mode_t)p[0]
                                          : SC_AMBIENT_NORMAL;
            if (n >= 4u) {
                out_state->has_anc_params = true;
                out_state->anc_submode = (p[1] <= (uint8_t)SC_ANC_SUB_OUTDOOR)
                                             ? (sc_anc_submode_t)p[1]
                                             : SC_ANC_SUB_TRANSPORT;
                out_state->anc_level = (p[3] >= 1u && p[3] <= 10u) ? p[3] : 8u;
            } else if (out_state->ambient_mode == SC_AMBIENT_ANC || p[1] != 0u) {
                out_state->has_anc_params = true;
                unpack_anc_param(p[1], &out_state->anc_submode, &out_state->anc_level);
            }
            return true;
        }
        /* Empty ACK (0 bytes): valid packet acknowledgment */
        return true;
    }

    /* 0x02 0x81 / 0x02 0x01 / 0x03 0x87: Equalizer confirmation or push */
    if ((pkt->cmd[0] == SC_CMD_EQ_SET_0 && (pkt->cmd[1] == SC_CMD_EQ_SET_1 || pkt->cmd[1] == SC_CMD_EQ_EVT_1)) ||
        (pkt->cmd[0] == SC_CMD_EQ_D1202_0 && pkt->cmd[1] == SC_CMD_EQ_D1202_1)) {
        if (n >= 2u + SC_EQ_BAND_COUNT) {
            out_state->has_eq = true;
            out_state->eq_preset_id = (uint16_t)p[0] | (uint16_t)((uint16_t)p[1] << 8);
            out_state->eq_preset = sc_eq_id_to_preset(out_state->eq_preset_id);
            for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
                out_state->eq_bands[i] = sc_clamp_eq_byte((int)p[2u + i]);
            }
            return true;
        }
        return true;
    }

    return false;
}

size_t sc_encode_mock_inbound(uint8_t *out_buf,
                              size_t out_cap,
                              uint8_t cmd0,
                              uint8_t cmd1,
                              const uint8_t *payload,
                              uint16_t payload_len,
                              sc_checksum_mode_t csum_mode) {
    return encode_framed_packet(out_buf, out_cap, SC_INBOUND_HEADER, cmd0, cmd1, payload, payload_len, csum_mode);
}

size_t sc_encode_mock_state_response(uint8_t *out_buf,
                                     size_t out_cap,
                                     uint8_t battery_pct,
                                     bool charging,
                                     const char *fw_version,
                                     sc_ambient_mode_t ambient_mode,
                                     sc_anc_submode_t anc_submode,
                                     uint8_t anc_level,
                                     uint16_t eq_preset_id,
                                     const uint8_t eq_bands[SC_EQ_BAND_COUNT],
                                     sc_checksum_mode_t csum_mode) {
    uint8_t body[19];
    memset(body, 0, sizeof(body));
    body[0] = (battery_pct > 100u) ? 100u : battery_pct;
    body[1] = charging ? 1u : 0u;

    const char *fw = (fw_version && fw_version[0]) ? fw_version : "01.83";
    for (size_t i = 0u; i < 5u; ++i) {
        body[2u + i] = fw[i] ? (uint8_t)fw[i] : (uint8_t)'0';
    }

    body[7] = (uint8_t)ambient_mode;
    body[8] = pack_anc_param(ambient_mode, anc_submode, anc_level);
    body[9] = (uint8_t)(eq_preset_id & 0xFFu);
    body[10] = (uint8_t)((eq_preset_id >> 8) & 0xFFu);
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        body[11u + i] = eq_bands ? sc_clamp_eq_byte((int)eq_bands[i]) : (uint8_t)SC_EQ_BYTE_FLAT;
    }

    return sc_encode_mock_inbound(out_buf, out_cap, SC_CMD_STATE_0, SC_CMD_STATE_1, body, (uint16_t)sizeof(body), csum_mode);
}

void sc_format_hex(const uint8_t *data, size_t len, char *out_str, size_t out_cap) {
    if (!out_str || out_cap == 0u) {
        return;
    }
    out_str[0] = '\0';
    if (!data || len == 0u) {
        return;
    }

    size_t pos = 0u;
    for (size_t i = 0u; i < len; ++i) {
        int needed = (i + 1u < len) ? 3 : 2;
        if (pos + (size_t)needed >= out_cap) {
            if (pos + 4u < out_cap) {
                snprintf(out_str + pos, out_cap - pos, "...");
            }
            break;
        }
        int written = snprintf(out_str + pos, out_cap - pos, (i + 1u < len) ? "%02X " : "%02X", data[i]);
        if (written < 0) {
            break;
        }
        pos += (size_t)written;
    }
}
