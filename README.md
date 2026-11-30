<p align="center">
  <img src="assets/logo.png" alt="SoundcoreC Logo" width="112" />
</p>

<h1 align="center">SoundcoreC</h1>

<p align="center">
  <strong>Lightweight, zero-dependency C99 Windows desktop controller for Anker Soundcore headphones over native Win32 Bluetooth RFCOMM.</strong>
</p>

<p align="center">
  <img alt="Language C99" src="https://img.shields.io/badge/C-C99-00599C?style=flat-square&logo=c&logoColor=white" />
  <img alt="Platform Windows 10/11 x64" src="https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D4?style=flat-square&logo=windows&logoColor=white" />
  <img alt="UI yappologistic/CUI v1.5.0" src="https://img.shields.io/badge/UI-CUI%20v1.5.0-2563EB?style=flat-square" />
  <img alt="License MIT" src="https://img.shields.io/badge/License-MIT-green?style=flat-square" />
</p>

---

## Overview

**SoundcoreC** brings the core controls of the Soundcore mobile app natively to Windows 10/11 in a fast, single-file `~698 KB` executable—with zero runtime dependencies, zero `.NET`/Electron overhead, and no third-party Bluetooth drivers required.

Built purely with **strict C99**, the Win32 Bluetooth stack (`ws2_32` + `bthprops`), and the immediate-mode UI framework [`yappologistic/CUI`](https://github.com/yappologistic/CUI) (`v1.5.0`), SoundcoreC has been verified live against **Anker Soundcore R60i NC (`D1202`, FW `03.89`)** hardware and supports classic Soundcore RFCOMM devices as well as an offline **Demo Mode**.

<p align="center">
  <img src="assets/screenshot_ambient.png" alt="SoundcoreC Ambient Sound & ANC View" width="360" />
  &nbsp;&nbsp;
  <img src="assets/screenshot_eq.png" alt="SoundcoreC 8-Band Equalizer View" width="360" />
</p>

---

## Features

- **Native Win32 Bluetooth RFCOMM Engine**
  - Enumerates paired Windows Bluetooth devices (`BluetoothFindFirstDevice` / `BluetoothEnumerateInstalledServices`) and sorts Soundcore headsets first.
  - Safe vendor-filtered SDP channel lookup (`WSALookupServiceBeginW` / `WSALookupServiceNextW`) with manual MAC address fallback—explicitly skipping OTA/DFU/TOTA/Watch channels.
  - Non-blocking background worker thread (`FIONBIO` `connect`/`select` + `WSAEventSelect`) keeps the UI smooth at all times.
- **Hardware-Verified Soundcore R60i NC (`D1202`) Support**
  - Auto-selects `SUM8` checksum on live hardware connections while preserving `XOR8` specification compliance and toggleability.
  - Telemetry for Left earbud, Right earbud, and Charging Case battery levels plus firmware & serial readout.
  - **Ambient Sound Tab**: Switch between **Noise Cancellation**, **Normal**, and **Transparency**, pick ANC scenes (**Transport**, **Indoor**, **Outdoor**), and adjust ANC intensity.
  - **8-Band Equalizer Tab**: Presets (**Soundcore Signature**, **Bass Booster**, **Acoustic**, **Flat**, **Custom**) plus 8 interactive frequency faders (`100Hz` – `12.8kHz`, `-12.0` to `+12.0 dB` mapped to `0..240`). Dispatches `0x03 0x87` payloads on `D1202` hardware and `0x02 0x81` frames on classic/demo targets.
  - **Packet Inspector Tab**: Real-time hex frame log showing timestamps, direction (`TX`/`RX`), decoded command names, byte lengths, and strict checksum status.
- **Built-in Demo Mode**: Test every tab, slider, preset, and framed RFCOMM log without physical headphones nearby.
- **Safety-First Framing**: Strict outbound opcode allowlist (`0x01 0x01`, `0x06 0x81`, `0x02 0x81`, `0x03 0x87`)—OTA/DFU firmware update commands are never emitted or permitted.

---

## Quick Start (Prebuilt Windows Executable)

1. Download **`soundcore_c.exe`** from the [**Releases**](../../releases/latest) page.
2. Ensure your Soundcore headphones are paired with Windows and powered on.
3. Run `soundcore_c.exe`, select your headphones from the dropdown (or enter a MAC address), and click **Connect**.

> **Portable single binary**: Dynamically links only standard Windows OS DLLs (`USER32`, `GDI32`, `OPENGL32`, `SHELL32`, `IMM32`, `ADVAPI32`, `WS2_32`, `bthprops.cpl`, `KERNEL32`). No installers or runtimes needed.

---

## Building from Source (Windows x64)

### Option A — CMake (`MSVC` or `MinGW-w64`)

Requires CMake `>= 3.14`, Git (for `FetchContent` pulling `yappologistic/CUI` `v1.5.0`), and a C99 Windows compiler toolchain (MSVC Build Tools / Visual Studio or MinGW-w64):

```bat
cmake -S . -B build
cmake --build build --config Release
```

The built binary is placed at `build\Release\soundcore_c.exe` (MSVC multi-config) or `build\soundcore_c.exe` (MinGW/Ninja).

---

## Project Architecture

| File | Responsibility |
| :--- | :--- |
| [CMakeLists.txt](CMakeLists.txt) | CMake `FetchContent` (`yappologistic/CUI` `v1.5.0`), strict C99 flags, Win32 BT libs |
| [src/soundcore_proto.h](src/soundcore_proto.h) / [src/soundcore_proto.c](src/soundcore_proto.c) | RFCOMM framing (`0x08 EE 00 00 00` / `0x09 FF 00 00 01`), `XOR8`/`SUM8`, state parser & encoders |
| [src/bt_rfcomm.h](src/bt_rfcomm.h) / [src/bt_rfcomm.c](src/bt_rfcomm.c) | Device discovery, filtered SDP port resolver, non-blocking RFCOMM worker & Demo engine |
| [src/app_state.h](src/app_state.h) | Thread-safe shared state protected by Win32 `CRITICAL_SECTION`, command & log ring buffers |
| [src/main.c](src/main.c) | Non-blocking CUI immediate-mode UI (`420 × 720`, dark theme, blue accent) |
| [src/soundcore_c.rc](src/soundcore_c.rc) | Embedded Windows resource icon (`assets/soundcore_c.ico`) & version metadata |

---

## Protocol Notes

| Direction | Frame Layout |
| :--- | :--- |
| **Outbound** | `08 EE 00 00 00` + `CMD(2)` + `LEN_LE(2)` + `PAYLOAD(0..N)` + `CSUM(1)` |
| **Inbound** | `09 FF 00 00 01` + `CMD(2)` + `LEN_LE(2)` + `PAYLOAD(0..N)` + `CSUM(1)` |
| **EQ Scale** | Band bytes clamped to `0..240` (`0` = `-12.0 dB`, `120` = `0.0 dB`, `240` = `+12.0 dB`) |

---

## Acknowledgments

- Immediate-mode C UI powered by [`yappologistic/CUI`](https://github.com/yappologistic/CUI) (`v1.5.0`).
- Protocol telemetry/command insights cross-checked cleanly with [`Oppzippy/OpenSCQ30`](https://github.com/Oppzippy/OpenSCQ30) and verified directly on hardware.

## License

Released under the [MIT License](LICENSE).
