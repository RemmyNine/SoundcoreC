#ifndef BT_RFCOMM_H
#define BT_RFCOMM_H

#include <stdbool.h>
#include <stdint.h>

#include "app_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bt_rfcomm_ctx bt_rfcomm_ctx_t;

/* Initializes Winsock2 (WSAStartup), creates the background RFCOMM worker
 * thread, and triggers an initial asynchronous scan of paired Bluetooth devices. */
bt_rfcomm_ctx_t *bt_rfcomm_start(app_state_t *state);

/* Signals worker thread shutdown, interrupts any active RFCOMM socket, joins
 * the worker thread cleanly, and calls WSACleanup(). */
void bt_rfcomm_stop(bt_rfcomm_ctx_t *ctx);

/* Synchronous helper to enumerate paired Windows Bluetooth devices via
 * BluetoothFindFirstDevice / BluetoothFindNextDevice (safe on worker thread). */
int bt_rfcomm_enumerate_paired(sc_bt_device_t *out_devices, int max_devices);

/* Parses "AA:BB:CC:DD:EE:FF", "AA-BB-CC-DD-EE-FF", or "AABBCCDDEEFF" into BTH_ADDR. */
bool bt_rfcomm_parse_mac(const char *mac_str, uint64_t *out_addr);

/* Formats a 48-bit Bluetooth address into "AA:BB:CC:DD:EE:FF". */
void bt_rfcomm_format_mac(uint64_t addr, char *out_str, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* BT_RFCOMM_H */
