#include "bt_rfcomm.h"

#include <ws2bth.h>
#include <bluetoothapis.h>
#include <process.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct bt_rfcomm_ctx {
    app_state_t *state;
    HANDLE thread;
    bool wsa_initialized;
    SOCKET sock;
    WSAEVENT sock_event;
};

/* Standard Serial Port Profile (SPP) UUID: 00001101-0000-1000-8000-00805F9B34FB */
static const GUID SC_GUID_SPP = {
    0x00001101u, 0x0000u, 0x1000u,
    { 0x80u, 0x00u, 0x00u, 0x80u, 0x5Fu, 0x9Bu, 0x34u, 0xFBu }
};

/* Soundcore R60i NC live RFCOMM UUID: 0CF12D31-FAC3-4553-BD80-D6832E71202C */
static const GUID SC_GUID_SOUNDCORE_R60I_NC = {
    0x0cf12d31u, 0xfac3u, 0x4553u,
    { 0xbdu, 0x80u, 0xd6u, 0x83u, 0x2eu, 0x71u, 0x20u, 0x2cu }
};

/* Soundcore R60i / D1202 variant UUID fallback */
static const GUID SC_GUID_SOUNDCORE_D1202 = {
    0x0cf12d31u, 0xfac3u, 0x4553u,
    { 0xbdu, 0x80u, 0xd6u, 0x83u, 0x2eu, 0x7du, 0x12u, 0x02u }
};

/* Soundcore R50i UUID fallback: 0CF12D31-FAC3-4553-BD80-D6832E7B394B */
static const GUID SC_GUID_SOUNDCORE_R50I = {
    0x0cf12d31u, 0xfac3u, 0x4553u,
    { 0xbdu, 0x80u, 0xd6u, 0x83u, 0x2eu, 0x7bu, 0x39u, 0x4bu }
};

/* Generic Soundcore vendor RFCOMM base UUID (masked with 0x70 on byte 5 of Data4) */
static const GUID SC_GUID_SOUNDCORE_BASE = {
    0x0cf12d31u, 0xfac3u, 0x4553u,
    { 0xbdu, 0x80u, 0xd6u, 0x83u, 0x2eu, 0x70u, 0x00u, 0x00u }
};

/* RFCOMM protocol UUID for SDP lookup: 00000003-0000-1000-8000-00805F9B34FB */
static const GUID SC_GUID_RFCOMM_PROTO = {
    0x00000003u, 0x0000u, 0x1000u,
    { 0x80u, 0x00u, 0x00u, 0x80u, 0x5Fu, 0x9Bu, 0x34u, 0xFBu }
};

static bool is_soundcore_vendor_guid(const GUID *g) {
    if (!g) {
        return false;
    }
    return g->Data1 == 0x0cf12d31u &&
           g->Data2 == 0xfac3u &&
           g->Data3 == 0x4553u &&
           g->Data4[0] == 0xbdu &&
           g->Data4[1] == 0x80u &&
           g->Data4[2] == 0xd6u &&
           g->Data4[3] == 0x83u &&
           g->Data4[4] == 0x2eu &&
           (g->Data4[5] & 0xF0u) == 0x70u;
}

static bool contains_icase(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) {
        return false;
    }
    size_t nlen = strlen(needle);
    for (size_t i = 0u; haystack[i]; ++i) {
        size_t j = 0u;
        while (j < nlen && haystack[i + j] &&
               tolower((unsigned char)haystack[i + j]) == tolower((unsigned char)needle[j])) {
            j++;
        }
        if (j == nlen) {
            return true;
        }
    }
    return false;
}

static bool is_soundcore_name(const char *name) {
    return contains_icase(name, "soundcore") ||
           contains_icase(name, "anker") ||
           contains_icase(name, "r60i") ||
           contains_icase(name, "r50i");
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool bt_rfcomm_parse_mac(const char *mac_str, uint64_t *out_addr) {
    if (!mac_str || !out_addr) {
        return false;
    }
    uint8_t bytes[6];
    int count = 0;
    const char *p = mac_str;

    while (*p && count < 6) {
        while (*p == ' ' || *p == '\t' || *p == ':' || *p == '-') {
            p++;
        }
        if (!*p) {
            break;
        }
        int hi = hex_nibble(p[0]);
        int lo = hex_nibble(p[1]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        bytes[count++] = (uint8_t)((hi << 4) | lo);
        p += 2;
    }

    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (count != 6 || *p != '\0') {
        return false;
    }

    uint64_t addr = 0u;
    for (int i = 0; i < 6; ++i) {
        addr = (addr << 8) | (uint64_t)bytes[i];
    }
    if (addr == 0u) {
        return false;
    }
    *out_addr = addr;
    return true;
}

void bt_rfcomm_format_mac(uint64_t addr, char *out_str, size_t out_cap) {
    if (!out_str || out_cap == 0u) {
        return;
    }
    unsigned b[6];
    for (int i = 0; i < 6; ++i) {
        b[i] = (unsigned)((addr >> ((5 - i) * 8)) & 0xFFu);
    }
    snprintf(out_str, out_cap, "%02X:%02X:%02X:%02X:%02X:%02X",
             b[0], b[1], b[2], b[3], b[4], b[5]);
}

static int device_sort_score(const sc_bt_device_t *d) {
    int score = 0;
    if (d->has_soundcore_uuid) score += 100;
    if (is_soundcore_name(d->name)) score += 50;
    if (d->connected) score += 20;
    if (d->authenticated) score += 10;
    return score;
}

static int compare_bt_devices(const void *a, const void *b) {
    const sc_bt_device_t *da = (const sc_bt_device_t *)a;
    const sc_bt_device_t *db = (const sc_bt_device_t *)b;
    int sa = device_sort_score(da);
    int sb = device_sort_score(db);
    if (sa != sb) {
        return (sb > sa) ? 1 : -1;
    }
    return strcmp(da->name, db->name);
}

int bt_rfcomm_enumerate_paired(sc_bt_device_t *out_devices, int max_devices) {
    if (!out_devices || max_devices <= 0) {
        return 0;
    }

    BLUETOOTH_DEVICE_SEARCH_PARAMS btsp;
    memset(&btsp, 0, sizeof(btsp));
    btsp.dwSize = sizeof(btsp);
    btsp.fReturnAuthenticated = TRUE;
    btsp.fReturnRemembered = TRUE;
    btsp.fReturnConnected = TRUE;
    btsp.fReturnUnknown = FALSE;
    btsp.fIssueInquiry = FALSE;
    btsp.cTimeoutMultiplier = 1;
    btsp.hRadio = NULL;

    BLUETOOTH_DEVICE_INFO btdi;
    memset(&btdi, 0, sizeof(btdi));
    btdi.dwSize = sizeof(btdi);

    HBLUETOOTH_DEVICE_FIND hfind = BluetoothFindFirstDevice(&btsp, &btdi);
    if (!hfind) {
        return 0;
    }

    int count = 0;
    do {
        if (count >= max_devices) {
            break;
        }
        sc_bt_device_t dev;
        memset(&dev, 0, sizeof(dev));

        dev.bth_addr = (uint64_t)btdi.Address.ullLong;
        bt_rfcomm_format_mac(dev.bth_addr, dev.mac_str, sizeof(dev.mac_str));
        dev.connected = (btdi.fConnected != FALSE);
        dev.authenticated = (btdi.fAuthenticated != FALSE);
        dev.remembered = (btdi.fRemembered != FALSE);

        int n = WideCharToMultiByte(CP_UTF8, 0, btdi.szName, -1,
                                    dev.name, (int)sizeof(dev.name), NULL, NULL);
        if (n <= 1 || dev.name[0] == '\0') {
            snprintf(dev.name, sizeof(dev.name), "Bluetooth Device (%s)", dev.mac_str);
        }

        GUID guids[32];
        DWORD num_guids = 32u;
        DWORD svc_res = BluetoothEnumerateInstalledServices(NULL, &btdi, &num_guids, guids);
        if (svc_res == ERROR_SUCCESS || svc_res == ERROR_MORE_DATA) {
            DWORD lim = (num_guids > 32u) ? 32u : num_guids;
            for (DWORD i = 0u; i < lim; ++i) {
                if (is_soundcore_vendor_guid(&guids[i])) {
                    dev.has_soundcore_uuid = true;
                    dev.service_guid = guids[i];
                    break;
                }
            }
        }

        out_devices[count++] = dev;
        memset(&btdi, 0, sizeof(btdi));
        btdi.dwSize = sizeof(btdi);
    } while (BluetoothFindNextDevice(hfind, &btdi));

    BluetoothFindDeviceClose(hfind);

    if (count > 1) {
        qsort(out_devices, (size_t)count, sizeof(sc_bt_device_t), compare_bt_devices);
    }
    return count;
}

static bool is_stop_or_disconnect_pending(bt_rfcomm_ctx_t *ctx) {
    bool abort_now = false;
    EnterCriticalSection(&ctx->state->lock);
    if (ctx->state->stop_requested) {
        abort_now = true;
    } else if (ctx->state->cmd_count > 0u) {
        for (size_t i = 0u; i < ctx->state->cmd_count; ++i) {
            size_t idx = (ctx->state->cmd_head + i) % SC_CMD_QUEUE_CAP;
            sc_cmd_type_t t = ctx->state->cmd_queue[idx].type;
            if (t == SC_WCMD_DISCONNECT || (t == SC_WCMD_SET_DEMO && ctx->state->cmd_queue[idx].demo_enabled)) {
                abort_now = true;
                break;
            }
        }
    }
    LeaveCriticalSection(&ctx->state->lock);
    return abort_now;
}

static bool is_forbidden_ota_service_name(const char *svc_name) {
    return contains_icase(svc_name, "ota") ||
           contains_icase(svc_name, "tota") ||
           contains_icase(svc_name, "dfu") ||
           contains_icase(svc_name, "watch");
}

static void append_unique_port(ULONG out_ports[], int *count, int max_ports, ULONG port) {
    if (port == 0u || port > 30u || *count >= max_ports) {
        return;
    }
    for (int k = 0; k < *count; ++k) {
        if (out_ports[k] == port) {
            return;
        }
    }
    out_ports[(*count)++] = port;
}

static void sdp_query_guid_ports(const char *mac_str,
                                 const GUID *search_guid,
                                 bool require_soundcore_filter,
                                 ULONG out_ports[],
                                 int *count,
                                 int max_ports) {
    if (!mac_str || !search_guid || !out_ports || !count || *count >= max_ports) {
        return;
    }
    WCHAR wmac[64];
    char bracketed[64];
    snprintf(bracketed, sizeof(bracketed), "(%s)", mac_str);
    if (MultiByteToWideChar(CP_UTF8, 0, bracketed, -1, wmac, 64) <= 0) {
        return;
    }

    GUID svc_uuid = *search_guid;
    WSAQUERYSETW qs;
    memset(&qs, 0, sizeof(qs));
    qs.dwSize = sizeof(qs);
    qs.lpServiceClassId = &svc_uuid;
    qs.lpszContext = wmac;
    qs.dwNameSpace = NS_BTH;

    HANDLE hlookup = NULL;
    DWORD flags = LUP_FLUSHCACHE | LUP_RETURN_ADDR | LUP_RETURN_NAME | LUP_RETURN_TYPE;
    if (WSALookupServiceBeginW(&qs, flags, &hlookup) != 0) {
        return;
    }

    BYTE buf[4096];
    while (*count < max_ports) {
        DWORD sz = sizeof(buf);
        WSAQUERYSETW *res = (WSAQUERYSETW *)buf;
        if (WSALookupServiceNextW(hlookup, flags, &sz, res) != 0) {
            break;
        }
        char svc_name[128] = {0};
        if (res->lpszServiceInstanceName) {
            WideCharToMultiByte(CP_UTF8, 0, res->lpszServiceInstanceName, -1,
                                svc_name, (int)sizeof(svc_name), NULL, NULL);
        }
        if (is_forbidden_ota_service_name(svc_name)) {
            continue;
        }
        if (require_soundcore_filter) {
            bool match_guid = res->lpServiceClassId && is_soundcore_vendor_guid(res->lpServiceClassId);
            bool match_name = contains_icase(svc_name, "soundcore") || contains_icase(svc_name, "anker");
            if (!match_guid && !match_name) {
                continue;
            }
        }
        if (res->dwNumberOfCsAddrs > 0u && res->lpcsaBuffer &&
            res->lpcsaBuffer->RemoteAddr.lpSockaddr &&
            res->lpcsaBuffer->RemoteAddr.iSockaddrLength >= (INT)sizeof(SOCKADDR_BTH)) {
            const SOCKADDR_BTH *sa = (const SOCKADDR_BTH *)res->lpcsaBuffer->RemoteAddr.lpSockaddr;
            append_unique_port(out_ports, count, max_ports, sa->port);
        }
    }
    WSALookupServiceEnd(hlookup);
}

/* Queries Windows SDP strictly for Soundcore RFCOMM channels (excluding OTA/DFU/TOTA channels) */
static int sdp_query_soundcore_ports(const char *mac_str,
                                     const GUID *preferred_guid,
                                     bool has_preferred_guid,
                                     ULONG out_ports[],
                                     int max_ports) {
    int count = 0;
    if (has_preferred_guid && preferred_guid) {
        sdp_query_guid_ports(mac_str, preferred_guid, false, out_ports, &count, max_ports);
    }
    sdp_query_guid_ports(mac_str, &SC_GUID_SOUNDCORE_R60I_NC, false, out_ports, &count, max_ports);
    sdp_query_guid_ports(mac_str, &SC_GUID_SOUNDCORE_D1202, false, out_ports, &count, max_ports);
    sdp_query_guid_ports(mac_str, &SC_GUID_SOUNDCORE_R50I, false, out_ports, &count, max_ports);
    sdp_query_guid_ports(mac_str, &SC_GUID_RFCOMM_PROTO, true, out_ports, &count, max_ports);
    return count;
}

static SOCKET try_connect_endpoint(bt_rfcomm_ctx_t *ctx, uint64_t bt_addr, const GUID *guid, ULONG port, int *out_err) {
    SOCKET s = socket(AF_BTH, SOCK_STREAM, BTHPROTO_RFCOMM);
    if (s == INVALID_SOCKET) {
        if (out_err) *out_err = WSAGetLastError();
        return INVALID_SOCKET;
    }

    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);

    SOCKADDR_BTH sa;
    memset(&sa, 0, sizeof(sa));
    sa.addressFamily = AF_BTH;
    sa.btAddr = (BTH_ADDR)bt_addr;
    if (guid) {
        sa.serviceClassId = *guid;
    }
    sa.port = port;

    int rc = connect(s, (const struct sockaddr *)&sa, sizeof(sa));
    if (rc == 0) {
        return s;
    }

    int err = WSAGetLastError();
    if (err != WSAEWOULDBLOCK) {
        if (out_err) *out_err = err;
        closesocket(s);
        return INVALID_SOCKET;
    }

    /* Wait up to 4.5s in 100ms slices so user Disconnect/Quit interrupts quickly */
    for (int step = 0; step < 45; ++step) {
        if (is_stop_or_disconnect_pending(ctx)) {
            if (out_err) *out_err = WSAECANCELLED;
            closesocket(s);
            return INVALID_SOCKET;
        }
        fd_set wfds, efds;
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        FD_SET(s, &wfds);
        FD_SET(s, &efds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 100000;

        int sel = select(0, NULL, &wfds, &efds, &tv);
        if (sel > 0) {
            int so_err = 0;
            int optlen = (int)sizeof(so_err);
            getsockopt(s, SOL_SOCKET, SO_ERROR, (char *)&so_err, &optlen);
            if (FD_ISSET(s, &wfds) && so_err == 0) {
                return s;
            }
            if (out_err) *out_err = (so_err != 0) ? so_err : WSAECONNREFUSED;
            closesocket(s);
            return INVALID_SOCKET;
        }
        if (sel == SOCKET_ERROR) {
            if (out_err) *out_err = WSAGetLastError();
            closesocket(s);
            return INVALID_SOCKET;
        }
    }

    if (out_err) *out_err = WSAETIMEDOUT;
    closesocket(s);
    return INVALID_SOCKET;
}

static void close_active_socket(bt_rfcomm_ctx_t *ctx) {
    if (ctx->sock_event) {
        if (ctx->sock != INVALID_SOCKET) {
            WSAEventSelect(ctx->sock, ctx->sock_event, 0);
        }
        WSACloseEvent(ctx->sock_event);
        ctx->sock_event = NULL;
    }
    if (ctx->sock != INVALID_SOCKET) {
        shutdown(ctx->sock, SD_BOTH);
        closesocket(ctx->sock);
        ctx->sock = INVALID_SOCKET;
    }
}

static bool send_raw_all(SOCKET s, const uint8_t *buf, size_t len) {
    size_t sent = 0u;
    int retries = 0;
    while (sent < len) {
        int rc = send(s, (const char *)(buf + sent), (int)(len - sent), 0);
        if (rc > 0) {
            sent += (size_t)rc;
            retries = 0;
            continue;
        }
        if (rc == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK && retries < 20) {
            fd_set wfds;
            FD_ZERO(&wfds);
            FD_SET(s, &wfds);
            struct timeval tv = { 0, 100000 };
            if (select(0, NULL, &wfds, NULL, &tv) >= 0) {
                retries++;
                continue;
            }
        }
        return false;
    }
    return true;
}

static sc_checksum_mode_t get_checksum_mode(app_state_t *st) {
    EnterCriticalSection(&st->lock);
    sc_checksum_mode_t m = st->checksum_mode;
    LeaveCriticalSection(&st->lock);
    return m;
}

static void handle_validated_inbound(app_state_t *st,
                                     const sc_packet_t *pkt,
                                     const uint8_t *raw,
                                     size_t raw_len,
                                     bool checksum_ok) {
    app_state_push_log(st, false, checksum_ok, pkt->cmd, raw, raw_len);
    if (!checksum_ok) {
        app_state_push_toast(st, "Invalid Packet Checksum",
                             "Dropped inbound RFCOMM frame failing checksum check.", 3);
        return;
    }
    sc_parsed_state_t ps;
    bool parsed_any = sc_parse_inbound_payload(pkt, &ps);
    if (parsed_any) {
        app_state_apply_parsed(st, &ps);
    }

    /* Empty ACKs (0B payload) commit queued D1202 / generic control commands */
    EnterCriticalSection(&st->lock);
    bool updated = false;
    if (pkt->cmd[0] == SC_CMD_ANC_SET_0 && pkt->cmd[1] == SC_CMD_ANC_SET_1 &&
        !ps.has_ambient && st->pending_anc_valid) {
        st->pending_anc_valid = false;
        st->ambient_mode = st->pending_anc_mode;
        st->anc_submode = st->pending_anc_sub;
        st->anc_level = st->pending_anc_lvl;
        if (st->dev_family == SC_DEV_D1202) {
            st->has_d1202_sound_modes = true;
            memcpy(st->d1202_sound_modes, st->pending_d1202_sm, sizeof(st->d1202_sound_modes));
        }
        st->audio_sync_gen++;
        updated = true;
    } else if (((pkt->cmd[0] == SC_CMD_EQ_SET_0 && pkt->cmd[1] == SC_CMD_EQ_SET_1) ||
                (pkt->cmd[0] == SC_CMD_EQ_D1202_0 && pkt->cmd[1] == SC_CMD_EQ_D1202_1)) &&
               !ps.has_eq && st->pending_eq_valid) {
        st->pending_eq_valid = false;
        st->eq_preset = sc_eq_id_to_preset(st->pending_eq_preset_id);
        memcpy(st->eq_bands, st->pending_eq_bands, sizeof(st->eq_bands));
        st->audio_sync_gen++;
        updated = true;
    }
    LeaveCriticalSection(&st->lock);
    if (updated) {
        app_state_wake_ui(st);
    }
}

/* Simulates authentic R60i responses using real sc_encode_mock_* & sc_decode_inbound_packet */
static void demo_process_outbound(app_state_t *st, const uint8_t *tx_buf, size_t tx_len) {
    if (!tx_buf || tx_len < SC_MIN_PACKET_LEN) {
        return;
    }
    sc_checksum_mode_t csum = get_checksum_mode(st);
    uint8_t cmd[2] = { tx_buf[5], tx_buf[6] };
    app_state_push_log(st, true, true, cmd, tx_buf, tx_len);

    uint8_t rx_buf[SC_MAX_PACKET_LEN];
    size_t rx_len = 0u;

    EnterCriticalSection(&st->lock);
    uint8_t batt = st->has_telemetry ? st->battery_percent : 84u;
    bool chg = st->is_charging;
    char fw[32];
    snprintf(fw, sizeof(fw), "%s", (st->has_telemetry && st->firmware_version[0] != '-') ? st->firmware_version : "01.83");
    sc_ambient_mode_t amb = st->ambient_mode;
    sc_anc_submode_t sub = st->anc_submode;
    uint8_t lvl = st->anc_level;
    sc_eq_preset_t preset = st->eq_preset;
    uint8_t bands[SC_EQ_BAND_COUNT];
    memcpy(bands, st->eq_bands, sizeof(bands));
    LeaveCriticalSection(&st->lock);

    if (cmd[0] == SC_CMD_STATE_0 && cmd[1] == SC_CMD_STATE_1) {
        rx_len = sc_encode_mock_state_response(rx_buf, sizeof(rx_buf), batt, chg, fw,
                                               amb, sub, lvl, sc_eq_preset_to_id(preset),
                                               bands, csum);
    } else if (cmd[0] == SC_CMD_ANC_SET_0 && cmd[1] == SC_CMD_ANC_SET_1) {
        uint16_t plen = (uint16_t)(tx_len - SC_MIN_PACKET_LEN);
        rx_len = sc_encode_mock_inbound(rx_buf, sizeof(rx_buf), SC_CMD_ANC_SET_0, SC_CMD_ANC_SET_1,
                                        tx_buf + 9, plen, csum);
    } else if (cmd[0] == SC_CMD_EQ_SET_0 && cmd[1] == SC_CMD_EQ_SET_1) {
        uint16_t plen = (uint16_t)(tx_len - SC_MIN_PACKET_LEN);
        rx_len = sc_encode_mock_inbound(rx_buf, sizeof(rx_buf), SC_CMD_EQ_SET_0, SC_CMD_EQ_SET_1,
                                        tx_buf + 9, plen, csum);
    } else if (cmd[0] == SC_CMD_EQ_D1202_0 && cmd[1] == SC_CMD_EQ_D1202_1) {
        rx_len = sc_encode_mock_inbound(rx_buf, sizeof(rx_buf), SC_CMD_EQ_D1202_0, SC_CMD_EQ_D1202_1,
                                        NULL, 0u, csum);
    }

    if (rx_len > 0u) {
        sc_packet_t pkt;
        sc_decode_status_t dst = sc_decode_inbound_packet(rx_buf, rx_len, csum, &pkt);
        handle_validated_inbound(st, &pkt, rx_buf, rx_len, dst == SC_DECODE_OK);
    }
}

static void dispatch_outbound_packet(bt_rfcomm_ctx_t *ctx, const uint8_t *tx_buf, size_t tx_len) {
    app_state_t *st = ctx->state;
    if (!tx_buf || tx_len < SC_MIN_PACKET_LEN) {
        return;
    }

    EnterCriticalSection(&st->lock);
    bool demo = st->demo_mode;
    sc_conn_status_t cs = st->conn_status;
    LeaveCriticalSection(&st->lock);

    if (demo) {
        demo_process_outbound(st, tx_buf, tx_len);
        return;
    }

    if (cs != SC_CONN_CONNECTED || ctx->sock == INVALID_SOCKET) {
        app_state_push_toast(st, "Not Connected", "Connect to Soundcore headphones or enable Demo Mode.", 3);
        return;
    }

    uint8_t cmd[2] = { tx_buf[5], tx_buf[6] };
    if (!send_raw_all(ctx->sock, tx_buf, tx_len)) {
        close_active_socket(ctx);
        EnterCriticalSection(&st->lock);
        st->conn_status = SC_CONN_ERROR;
        snprintf(st->status_text, sizeof(st->status_text), "Send failed (link lost)");
        LeaveCriticalSection(&st->lock);
        app_state_push_toast(st, "RFCOMM Send Failed", "Connection to headphones was lost.", 4);
        return;
    }
    app_state_push_log(st, true, true, cmd, tx_buf, tx_len);
}

static void handle_scan_devices(bt_rfcomm_ctx_t *ctx) {
    app_state_t *st = ctx->state;
    EnterCriticalSection(&st->lock);
    st->scanning = true;
    LeaveCriticalSection(&st->lock);
    app_state_wake_ui(st);

    sc_bt_device_t found[SC_MAX_BT_DEVICES];
    int n = bt_rfcomm_enumerate_paired(found, SC_MAX_BT_DEVICES);

    EnterCriticalSection(&st->lock);
    st->device_count = n;
    if (n > 0) {
        memcpy(st->devices, found, (size_t)n * sizeof(sc_bt_device_t));
    }
    st->scanning = false;
    st->devices_gen++;
    LeaveCriticalSection(&st->lock);
    app_state_wake_ui(st);
}

static void handle_connect(bt_rfcomm_ctx_t *ctx, const sc_worker_cmd_t *cmd) {
    app_state_t *st = ctx->state;
    close_active_socket(ctx);

    EnterCriticalSection(&st->lock);
    if (st->demo_mode) {
        st->demo_mode = false;
    }
    /* All physical Soundcore hardware (R60i NC / R50i / Q30) expects SUM8 checksums.
     * Keep user override if they explicitly toggled XOR8/SUM8 in the UI. */
    if (!st->checksum_user_selected) {
        st->checksum_mode = SC_CHECKSUM_SUM8;
    }
    bool is_r60i = contains_icase(cmd->target_name, "r60i");
    st->dev_family = is_r60i ? SC_DEV_D1202 : SC_DEV_GENERIC;
    st->anc_max_level = is_r60i ? 5u : 10u;
    st->has_d1202_sound_modes = false;
    st->has_d1202_hear_id = false;
    st->pending_anc_valid = false;
    st->pending_eq_valid = false;
    st->conn_status = SC_CONN_CONNECTING;
    st->has_telemetry = false;
    snprintf(st->connected_name, sizeof(st->connected_name), "%s",
             cmd->target_name[0] ? cmd->target_name : cmd->target_mac);
    snprintf(st->connected_mac, sizeof(st->connected_mac), "%s", cmd->target_mac);
    snprintf(st->status_text, sizeof(st->status_text), "Connecting to %s...", st->connected_name);
    LeaveCriticalSection(&st->lock);
    app_state_wake_ui(st);

    SOCKET s = INVALID_SOCKET;
    int last_err = 0;

    /* 1. Try discovered Soundcore vendor RFCOMM GUID first */
    if (cmd->has_target_guid) {
        s = try_connect_endpoint(ctx, cmd->target_addr, &cmd->target_guid, 0u, &last_err);
    }

    /* 2. Query SDP strictly for Soundcore RFCOMM channels (great for manual MACs; skips OTA/DFU) */
    if (s == INVALID_SOCKET && !is_stop_or_disconnect_pending(ctx)) {
        ULONG ports[8] = { 0 };
        int pcount = sdp_query_soundcore_ports(cmd->target_mac, &cmd->target_guid, cmd->has_target_guid, ports, 8);
        for (int i = 0; i < pcount && s == INVALID_SOCKET; ++i) {
            s = try_connect_endpoint(ctx, cmd->target_addr, NULL, ports[i], &last_err);
        }
    }

    /* 3. Try known Soundcore R60i NC / D1202 / R50i / base vendor UUIDs */
    static const GUID *const vendor_fallbacks[] = {
        &SC_GUID_SOUNDCORE_R60I_NC,
        &SC_GUID_SOUNDCORE_D1202,
        &SC_GUID_SOUNDCORE_R50I,
        &SC_GUID_SOUNDCORE_BASE,
        &SC_GUID_SPP
    };
    for (size_t i = 0u; i < sizeof(vendor_fallbacks) / sizeof(vendor_fallbacks[0]); ++i) {
        if (s != INVALID_SOCKET || is_stop_or_disconnect_pending(ctx)) {
            break;
        }
        s = try_connect_endpoint(ctx, cmd->target_addr, vendor_fallbacks[i], 0u, &last_err);
    }

    if (s == INVALID_SOCKET) {
        EnterCriticalSection(&st->lock);
        bool cancelled = (last_err == WSAECANCELLED) || st->stop_requested;
        st->conn_status = cancelled ? SC_CONN_DISCONNECTED : SC_CONN_ERROR;
        if (cancelled) {
            snprintf(st->status_text, sizeof(st->status_text), "Disconnected");
        } else {
            snprintf(st->status_text, sizeof(st->status_text), "RFCOMM error %d", last_err);
        }
        LeaveCriticalSection(&st->lock);

        if (!cancelled) {
            char msg[160];
            snprintf(msg, sizeof(msg),
                     "Winsock error %d. Ensure headphones are powered on, in range, or try Demo Mode.",
                     last_err);
            app_state_push_toast(st, "Bluetooth Connection Failed", msg, 4);
        }
        app_state_wake_ui(st);
        return;
    }

    ctx->sock = s;
    ctx->sock_event = WSACreateEvent();
    if (ctx->sock_event) {
        WSAEventSelect(ctx->sock, ctx->sock_event, FD_READ | FD_CLOSE);
    }

    EnterCriticalSection(&st->lock);
    st->conn_status = SC_CONN_CONNECTED;
    snprintf(st->status_text, sizeof(st->status_text), "Connected to %s", st->connected_name);
    LeaveCriticalSection(&st->lock);

    app_state_push_toast(st, "Connected", st->connected_name, 2);

    /* Immediately request full device state (0x01 0x01) */
    uint8_t tx_buf[SC_MIN_PACKET_LEN];
    sc_checksum_mode_t csum = get_checksum_mode(st);
    size_t tx_len = sc_encode_state_request(tx_buf, sizeof(tx_buf), csum);
    if (tx_len > 0u) {
        dispatch_outbound_packet(ctx, tx_buf, tx_len);
    }
}

static void handle_disconnect(bt_rfcomm_ctx_t *ctx, const char *reason_toast) {
    app_state_t *st = ctx->state;
    close_active_socket(ctx);

    EnterCriticalSection(&st->lock);
    st->demo_mode = false;
    st->dev_family = SC_DEV_GENERIC;
    st->anc_max_level = 10u;
    st->has_d1202_sound_modes = false;
    st->has_d1202_hear_id = false;
    st->pending_anc_valid = false;
    st->pending_eq_valid = false;
    st->conn_status = SC_CONN_DISCONNECTED;
    st->has_telemetry = false;
    st->battery_left = -1;
    st->battery_right = -1;
    st->battery_case = -1;
    snprintf(st->firmware_version, sizeof(st->firmware_version), "--");
    snprintf(st->status_text, sizeof(st->status_text), "Disconnected");
    st->connected_name[0] = '\0';
    st->connected_mac[0] = '\0';
    LeaveCriticalSection(&st->lock);

    if (reason_toast) {
        app_state_push_toast(st, "Disconnected", reason_toast, 1);
    }
    app_state_wake_ui(st);
}

static void handle_set_demo(bt_rfcomm_ctx_t *ctx, bool enabled) {
    app_state_t *st = ctx->state;
    if (!enabled) {
        handle_disconnect(ctx, "Exited Demo Mode.");
        return;
    }

    close_active_socket(ctx);
    EnterCriticalSection(&st->lock);
    st->demo_mode = true;
    st->dev_family = SC_DEV_GENERIC;
    st->anc_max_level = 10u;
    if (!st->checksum_user_selected) {
        st->checksum_mode = SC_CHECKSUM_XOR8;
    }
    st->has_d1202_sound_modes = false;
    st->has_d1202_hear_id = false;
    st->pending_anc_valid = false;
    st->pending_eq_valid = false;
    st->conn_status = SC_CONN_CONNECTED;
    st->has_telemetry = true;
    st->battery_percent = 84u;
    st->battery_left = 84;
    st->battery_right = 86;
    st->battery_case = 60;
    st->is_charging = false;
    snprintf(st->firmware_version, sizeof(st->firmware_version), "01.83");
    snprintf(st->serial_number, sizeof(st->serial_number), "D1202C-R60I-DEMO");
    snprintf(st->connected_name, sizeof(st->connected_name), "Soundcore R60i (Demo)");
    snprintf(st->connected_mac, sizeof(st->connected_mac), "D1:20:2C:R6:01:00");
    snprintf(st->status_text, sizeof(st->status_text), "Demo Mode · R60i Simulated");
    LeaveCriticalSection(&st->lock);

    app_state_push_toast(st, "Demo Mode Active", "Simulating Anker Soundcore R60i RFCOMM link.", 1);

    uint8_t tx_buf[SC_MIN_PACKET_LEN];
    size_t tx_len = sc_encode_state_request(tx_buf, sizeof(tx_buf), get_checksum_mode(st));
    if (tx_len > 0u) {
        demo_process_outbound(st, tx_buf, tx_len);
    }
}

static size_t encode_anc_command_for_target(app_state_t *st,
                                            const sc_worker_cmd_t *cmd,
                                            sc_checksum_mode_t csum,
                                            uint8_t *tx_buf,
                                            size_t tx_cap) {
    uint8_t sm[8] = { 0x00u, 0x51u, 0x00u, 0x02u, 0x01u, 0x00u, 0x00u, 0x01u };
    bool use_d1202 = false;

    EnterCriticalSection(&st->lock);
    use_d1202 = (!st->demo_mode && st->dev_family == SC_DEV_D1202);
    if (st->has_d1202_sound_modes) {
        memcpy(sm, st->d1202_sound_modes, sizeof(sm));
    }
    uint8_t lvl = cmd->anc_level;
    if (use_d1202) {
        if (lvl < 1u) lvl = 1u;
        if (lvl > 5u) lvl = 5u;
        sm[0] = (uint8_t)cmd->ambient_mode;
        sm[1] = (uint8_t)(((lvl & 0x0Fu) << 4) | (sm[1] & 0x0Fu));
        if (cmd->ambient_mode == SC_AMBIENT_ANC) {
            sm[3] = cmd->anc_from_slider ? 0u : 2u; /* 0=Manual, 2=MultiScene */
        }
        sm[5] = 0x00u;
        /* D1202 MultiSceneAnc: 0=Transport, 1=Outdoor, 2=Indoor */
        if (cmd->anc_submode == SC_ANC_SUB_INDOOR) {
            sm[6] = 2u;
        } else if (cmd->anc_submode == SC_ANC_SUB_OUTDOOR) {
            sm[6] = 1u;
        } else {
            sm[6] = 0u;
        }
    }
    st->pending_anc_valid = true;
    st->pending_anc_mode = cmd->ambient_mode;
    st->pending_anc_sub = cmd->anc_submode;
    st->pending_anc_lvl = lvl;
    memcpy(st->pending_d1202_sm, sm, sizeof(sm));
    LeaveCriticalSection(&st->lock);

    if (use_d1202) {
        return sc_encode_set_anc_d1202(tx_buf, tx_cap, sm, csum);
    }
    return sc_encode_set_anc(tx_buf, tx_cap, cmd->ambient_mode, cmd->anc_submode, cmd->anc_level, csum);
}

static size_t encode_eq_command_for_target(app_state_t *st,
                                           const sc_worker_cmd_t *cmd,
                                           sc_checksum_mode_t csum,
                                           uint8_t *tx_buf,
                                           size_t tx_cap) {
    bool use_d1202 = false;
    bool has_hear = false;
    uint8_t hear[46];

    EnterCriticalSection(&st->lock);
    use_d1202 = (!st->demo_mode && st->dev_family == SC_DEV_D1202);
    has_hear = st->has_d1202_hear_id;
    if (has_hear) {
        memcpy(hear, st->d1202_hear_id, sizeof(hear));
    }
    st->pending_eq_valid = true;
    st->pending_eq_preset_id = cmd->eq_preset_id;
    for (size_t i = 0u; i < SC_EQ_BAND_COUNT; ++i) {
        st->pending_eq_bands[i] = sc_clamp_eq_byte((int)cmd->eq_bands[i]);
    }
    LeaveCriticalSection(&st->lock);

    if (use_d1202) {
        return sc_encode_set_eq_d1202(tx_buf, tx_cap, cmd->eq_preset_id, cmd->eq_bands,
                                      hear, has_hear, csum);
    }
    return sc_encode_set_eq(tx_buf, tx_cap, cmd->eq_preset_id, cmd->eq_bands, csum);
}

static unsigned __stdcall worker_thread_proc(void *arg) {
    bt_rfcomm_ctx_t *ctx = (bt_rfcomm_ctx_t *)arg;
    app_state_t *st = ctx->state;

    uint8_t rx_buf[2048];
    size_t rx_len = 0u;

    /* Initial paired device scan */
    handle_scan_devices(ctx);

    for (;;) {
        EnterCriticalSection(&st->lock);
        bool stop = st->stop_requested;
        LeaveCriticalSection(&st->lock);
        if (stop) {
            break;
        }

        /* Drain pending commands from UI */
        sc_worker_cmd_t cmd;
        while (app_state_pop_cmd(st, &cmd)) {
            EnterCriticalSection(&st->lock);
            stop = st->stop_requested;
            LeaveCriticalSection(&st->lock);
            if (stop) {
                break;
            }

            sc_checksum_mode_t csum = get_checksum_mode(st);
            uint8_t tx_buf[SC_MAX_PACKET_LEN];
            size_t tx_len = 0u;

            switch (cmd.type) {
            case SC_WCMD_SCAN_DEVICES:
                handle_scan_devices(ctx);
                break;
            case SC_WCMD_CONNECT:
                rx_len = 0u;
                handle_connect(ctx, &cmd);
                break;
            case SC_WCMD_DISCONNECT:
                rx_len = 0u;
                handle_disconnect(ctx, "RFCOMM connection closed.");
                break;
            case SC_WCMD_SET_DEMO:
                rx_len = 0u;
                handle_set_demo(ctx, cmd.demo_enabled);
                break;
            case SC_WCMD_REQ_STATE:
                tx_len = sc_encode_state_request(tx_buf, sizeof(tx_buf), csum);
                if (tx_len > 0u) {
                    dispatch_outbound_packet(ctx, tx_buf, tx_len);
                }
                break;
            case SC_WCMD_SET_ANC:
                tx_len = encode_anc_command_for_target(st, &cmd, csum, tx_buf, sizeof(tx_buf));
                if (tx_len > 0u) {
                    dispatch_outbound_packet(ctx, tx_buf, tx_len);
                }
                break;
            case SC_WCMD_SET_EQ:
                tx_len = encode_eq_command_for_target(st, &cmd, csum, tx_buf, sizeof(tx_buf));
                if (tx_len > 0u) {
                    dispatch_outbound_packet(ctx, tx_buf, tx_len);
                }
                break;
            default:
                break;
            }
        }

        EnterCriticalSection(&st->lock);
        stop = st->stop_requested;
        LeaveCriticalSection(&st->lock);
        if (stop) {
            break;
        }

        if (ctx->sock != INVALID_SOCKET && ctx->sock_event) {
            HANDLE handles[2] = { st->wake_event, ctx->sock_event };
            DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (wait == WAIT_OBJECT_0 + 1u) {
                WSANETWORKEVENTS nev;
                memset(&nev, 0, sizeof(nev));
                if (WSAEnumNetworkEvents(ctx->sock, ctx->sock_event, &nev) == 0) {
                    if (nev.lNetworkEvents & FD_READ) {
                        for (;;) {
                            if (rx_len >= sizeof(rx_buf)) {
                                /* Keep latest tail on extreme flood to remain bounded */
                                memmove(rx_buf, rx_buf + sizeof(rx_buf) / 2u, sizeof(rx_buf) / 2u);
                                rx_len = sizeof(rx_buf) / 2u;
                            }
                            int n = recv(ctx->sock, (char *)(rx_buf + rx_len),
                                         (int)(sizeof(rx_buf) - rx_len), 0);
                            if (n > 0) {
                                rx_len += (size_t)n;
                                for (;;) {
                                    sc_packet_t pkt;
                                    uint8_t raw[SC_MAX_PACKET_LEN];
                                    size_t raw_len = 0u;
                                    sc_decode_status_t dst = sc_stream_extract_inbound(
                                        rx_buf, &rx_len, get_checksum_mode(st),
                                        &pkt, raw, sizeof(raw), &raw_len);
                                    if (dst == SC_DECODE_OK) {
                                        handle_validated_inbound(st, &pkt, raw, raw_len, true);
                                    } else if (dst == SC_DECODE_BAD_CHECKSUM) {
                                        handle_validated_inbound(st, &pkt, raw, raw_len, false);
                                    } else if (dst == SC_DECODE_BAD_LENGTH) {
                                        continue;
                                    } else {
                                        break;
                                    }
                                }
                            } else if (n == 0) {
                                rx_len = 0u;
                                handle_disconnect(ctx, "Headphones closed the RFCOMM link.");
                                break;
                            } else {
                                int err = WSAGetLastError();
                                if (err != WSAEWOULDBLOCK) {
                                    rx_len = 0u;
                                    handle_disconnect(ctx, "Bluetooth link disconnected.");
                                }
                                break;
                            }
                        }
                    }
                    if ((nev.lNetworkEvents & FD_CLOSE) && ctx->sock != INVALID_SOCKET) {
                        rx_len = 0u;
                        handle_disconnect(ctx, "Bluetooth link closed.");
                    }
                }
            }
        } else {
            WaitForSingleObject(st->wake_event, INFINITE);
        }
    }

    close_active_socket(ctx);
    return 0u;
}

bt_rfcomm_ctx_t *bt_rfcomm_start(app_state_t *state) {
    if (!state) {
        return NULL;
    }
    bt_rfcomm_ctx_t *ctx = (bt_rfcomm_ctx_t *)calloc(1u, sizeof(*ctx));
    if (!ctx) {
        return NULL;
    }
    ctx->state = state;
    ctx->sock = INVALID_SOCKET;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        free(ctx);
        return NULL;
    }
    ctx->wsa_initialized = true;

    uintptr_t th = _beginthreadex(NULL, 0u, worker_thread_proc, ctx, 0u, NULL);
    if (th == 0u) {
        WSACleanup();
        free(ctx);
        return NULL;
    }
    ctx->thread = (HANDLE)th;
    return ctx;
}

void bt_rfcomm_stop(bt_rfcomm_ctx_t *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->state) {
        EnterCriticalSection(&ctx->state->lock);
        ctx->state->stop_requested = true;
        ctx->state->notify_hwnd = NULL;
        HANDLE ev = ctx->state->wake_event;
        LeaveCriticalSection(&ctx->state->lock);
        if (ev) {
            SetEvent(ev);
        }
    }
    if (ctx->thread) {
        WaitForSingleObject(ctx->thread, 5000u);
        CloseHandle(ctx->thread);
        ctx->thread = NULL;
    }
    close_active_socket(ctx);
    if (ctx->wsa_initialized) {
        WSACleanup();
        ctx->wsa_initialized = false;
    }
    free(ctx);
}
