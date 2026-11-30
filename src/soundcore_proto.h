#ifndef SOUNDCORE_PROTO_H
#define SOUNDCORE_PROTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Framing constants (Standard Soundcore RFCOMM binary protocol) */
#define SC_HDR_LEN           5u
#define SC_CMD_LEN           2u
#define SC_LEN_FIELD_LEN     2u
#define SC_CSUM_LEN          1u
#define SC_MIN_PACKET_LEN    (SC_HDR_LEN + SC_CMD_LEN + SC_LEN_FIELD_LEN + SC_CSUM_LEN) /* 10 bytes */
#define SC_MAX_PACKET_LEN    512u
#define SC_MAX_PAYLOAD_LEN   (SC_MAX_PACKET_LEN - SC_MIN_PACKET_LEN)

/* Command IDs (2 bytes on wire) */
#define SC_CMD_STATE_0       0x01u
#define SC_CMD_STATE_1       0x01u
#define SC_CMD_BATTERY_EVT_1 0x03u
#define SC_CMD_BATTERY_CHG_1 0x04u

#define SC_CMD_ANC_SET_0     0x06u
#define SC_CMD_ANC_SET_1     0x81u
#define SC_CMD_ANC_EVT_1     0x01u

#define SC_CMD_EQ_SET_0      0x02u
#define SC_CMD_EQ_SET_1      0x81u
#define SC_CMD_EQ_EVT_1      0x01u
#define SC_CMD_EQ_D1202_0    0x03u
#define SC_CMD_EQ_D1202_1    0x87u

/* Equalizer constants */
#define SC_EQ_BAND_COUNT     8u
#define SC_EQ_BYTE_MIN       0u
#define SC_EQ_BYTE_FLAT      120u
#define SC_EQ_BYTE_MAX       240u
#define SC_EQ_DB_MIN         (-12.0f)
#define SC_EQ_DB_MAX         (12.0f)

/* EQ Preset IDs (16-bit Little-Endian on wire) */
#define SC_EQ_ID_SIGNATURE   0x0000u
#define SC_EQ_ID_ACOUSTIC    0x0001u
#define SC_EQ_ID_BASS_BOOST  0x0002u
#define SC_EQ_ID_FLAT        0x0009u
#define SC_EQ_ID_CUSTOM      0xFEFEu

/* ANC / Ambient Sound modes */
typedef enum sc_ambient_mode {
    SC_AMBIENT_ANC          = 0x00,
    SC_AMBIENT_TRANSPARENCY = 0x01,
    SC_AMBIENT_NORMAL       = 0x02
} sc_ambient_mode_t;

typedef enum sc_anc_submode {
    SC_ANC_SUB_TRANSPORT = 0x00,
    SC_ANC_SUB_INDOOR    = 0x01,
    SC_ANC_SUB_OUTDOOR   = 0x02
} sc_anc_submode_t;

typedef enum sc_eq_preset {
    SC_EQ_PRESET_SIGNATURE = 0,
    SC_EQ_PRESET_BASS_BOOSTER,
    SC_EQ_PRESET_ACOUSTIC,
    SC_EQ_PRESET_FLAT,
    SC_EQ_PRESET_CUSTOM,
    SC_EQ_PRESET_COUNT
} sc_eq_preset_t;

typedef enum sc_device_family {
    SC_DEV_GENERIC = 0,
    SC_DEV_D1202   = 1   /* Soundcore R60i NC / D1202 family */
} sc_device_family_t;

typedef enum sc_checksum_mode {
    SC_CHECKSUM_XOR8 = 0, /* Spec default: cumulative XOR of all preceding bytes */
    SC_CHECKSUM_SUM8 = 1  /* Hardware R60i / Soundcore compatibility: sum mod 256 */
} sc_checksum_mode_t;

typedef enum sc_decode_status {
    SC_DECODE_OK = 0,
    SC_DECODE_INCOMPLETE,
    SC_DECODE_BAD_HEADER,
    SC_DECODE_BAD_LENGTH,
    SC_DECODE_BAD_CHECKSUM
} sc_decode_status_t;

typedef struct sc_packet {
    uint8_t cmd[2];
    uint16_t total_len;
    uint16_t payload_len;
    uint8_t payload[SC_MAX_PAYLOAD_LEN];
    uint8_t checksum;
} sc_packet_t;

typedef struct sc_parsed_state {
    bool has_battery;
    uint8_t battery_percent;      /* 0..100 */
    int8_t battery_left;          /* 0..100, or -1 if single/unknown */
    int8_t battery_right;         /* 0..100, or -1 if single/unknown */
    int8_t battery_case;          /* 0..100, or -1 if unknown */
    bool is_charging;

    bool has_firmware;
    char firmware_version[32];
    char serial_number[32];

    bool has_ambient;
    bool has_anc_params;
    sc_ambient_mode_t ambient_mode;
    sc_anc_submode_t anc_submode;
    uint8_t anc_level;            /* 1..10 */

    bool has_eq;
    uint16_t eq_preset_id;
    sc_eq_preset_t eq_preset;
    uint8_t eq_bands[SC_EQ_BAND_COUNT];

    bool is_d1202;
    uint8_t d1202_sound_modes[8];
    bool has_d1202_hear_id;
    uint8_t d1202_hear_id[46];
} sc_parsed_state_t;

/* Header byte helpers */
extern const uint8_t SC_OUTBOUND_HEADER[SC_HDR_LEN];
extern const uint8_t SC_INBOUND_HEADER[SC_HDR_LEN];

/* Safety & Checksum helpers */
bool sc_is_safe_outbound_cmd(uint8_t cmd0, uint8_t cmd1);
uint8_t sc_compute_checksum(const uint8_t *data, size_t len, sc_checksum_mode_t mode);

/* EQ value conversions & presets */
uint8_t sc_clamp_eq_byte(int value);
uint8_t sc_eq_db_to_byte(float db);
float sc_eq_byte_to_db(uint8_t byte_val);
uint16_t sc_eq_preset_to_id(sc_eq_preset_t preset);
sc_eq_preset_t sc_eq_id_to_preset(uint16_t id);
const char *sc_eq_preset_name(sc_eq_preset_t preset);
void sc_eq_preset_bands(sc_eq_preset_t preset, uint8_t out_bands[SC_EQ_BAND_COUNT]);
const char *sc_eq_band_label(size_t index);

/* Mode name & command label helpers */
const char *sc_ambient_mode_name(sc_ambient_mode_t mode);
const char *sc_anc_submode_name(sc_anc_submode_t sub);
const char *sc_command_name(uint8_t cmd0, uint8_t cmd1);

/* Packet encoders (return encoded byte count, or 0 on error / unsafe opcode) */
size_t sc_encode_packet(uint8_t *out_buf,
                        size_t out_cap,
                        uint8_t cmd0,
                        uint8_t cmd1,
                        const uint8_t *payload,
                        uint16_t payload_len,
                        sc_checksum_mode_t csum_mode);

size_t sc_encode_state_request(uint8_t *out_buf, size_t out_cap, sc_checksum_mode_t csum_mode);

size_t sc_encode_set_anc(uint8_t *out_buf,
                         size_t out_cap,
                         sc_ambient_mode_t mode,
                         sc_anc_submode_t submode,
                         uint8_t strength,
                         sc_checksum_mode_t csum_mode);

size_t sc_encode_set_eq(uint8_t *out_buf,
                        size_t out_cap,
                        uint16_t preset_id,
                        const uint8_t bands[SC_EQ_BAND_COUNT],
                        sc_checksum_mode_t csum_mode);

/* D1202 (Soundcore R60i NC) protocol encoders */
size_t sc_encode_set_anc_d1202(uint8_t *out_buf,
                               size_t out_cap,
                               const uint8_t sound_modes[8],
                               sc_checksum_mode_t csum_mode);

size_t sc_encode_set_eq_d1202(uint8_t *out_buf,
                              size_t out_cap,
                              uint16_t preset_id,
                              const uint8_t bands[SC_EQ_BAND_COUNT],
                              const uint8_t hear_id_46[46],
                              bool has_hear_id,
                              sc_checksum_mode_t csum_mode);

/* Inbound packet validator / decoder */
sc_decode_status_t sc_decode_inbound_packet(const uint8_t *buf,
                                            size_t buf_len,
                                            sc_checksum_mode_t csum_mode,
                                            sc_packet_t *out_pkt);

/* Stream framer: scans rx_buf for 0x09 0xFF 0x00 0x00 0x01, validates length and
 * checksum, removes consumed bytes from rx_buf, and outputs raw frame + parsed packet. */
sc_decode_status_t sc_stream_extract_inbound(uint8_t *rx_buf,
                                             size_t *rx_len,
                                             sc_checksum_mode_t csum_mode,
                                             sc_packet_t *out_pkt,
                                             uint8_t *out_raw,
                                             size_t out_raw_cap,
                                             size_t *out_raw_len);

/* Parses validated inbound packet payload into device state deltas. */
bool sc_parse_inbound_payload(const sc_packet_t *pkt, sc_parsed_state_t *out_state);

/* Mock packet builder (uses inbound framing 0x09 0xFF 0x00 0x00 0x01) for Demo Mode */
size_t sc_encode_mock_inbound(uint8_t *out_buf,
                              size_t out_cap,
                              uint8_t cmd0,
                              uint8_t cmd1,
                              const uint8_t *payload,
                              uint16_t payload_len,
                              sc_checksum_mode_t csum_mode);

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
                                     sc_checksum_mode_t csum_mode);

/* Formats raw bytes as uppercase hex ("08 EE 00 ..."). */
void sc_format_hex(const uint8_t *data, size_t len, char *out_str, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* SOUNDCORE_PROTO_H */
