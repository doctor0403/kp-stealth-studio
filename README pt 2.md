# KP Stealth Studio — 10-Page Engineering & Architecture Reference

---

## Page 1: Executive Overview & System Architecture

### 1.1 Project Goal
**KP Stealth Studio** (`com.kp.stealthstudio`) eliminates the need for a Windows PC, macOS host, or Turtle Beach Control Center 2 by putting full firmware customization, live visual previewing, recovery, and USB-OTG flashing directly inside a standalone Android APK.

The system targets two completely different hardware architectures:
1. **Turtle Beach Stealth Ultra Controller (`LBX1482`)**
   - Dual-MCU Actions ATS285X platform: a **Main MCU** (`tag=0x1`, MIPS32/MIPS16e) running gamepad polling, rumble, RGB LEDs, and macro state machines, paired with a **Command Display LCD MCU** (`tag=0x5`, MIPS16e) managing the 320×172 OLED screen and an LZ4-compressed asset bank.
   - Packaged in an encrypted Actions `WFKW` container (`LBX1482*.wkfw`).
2. **Turtle Beach Stealth Pro Xbox Headset (`HaloXRx` / `8599`, `v4.14.1311`)**
   - **Microchip PIC32** application processor paired with a **Knowles IA8201** audio DSP.
   - Packaged in standard Microchip Intel HEX (`8599_firmware.hex`), flashed over USB HID using the Microchip AN1388 bootloader protocol.

### 1.2 End-to-End Platform Architecture
```
+-------------------------------------------------------------------------+
|                    KP STEALTH STUDIO (Android APK)                      |
|  Jetpack Compose Dark-Neon UI  |  50 FPS 11-LED + OLED Live Canvas      |
+-----------------------------------+-------------------------------------+
                                    |
        +---------------------------+---------------------------+
        v                                                       v
+-------------------------------+       +---------------------------------+
| ControllerFirmware.kt         |       | HeadsetFirmware.kt              |
| - Wkfw.kt (2-layer cipher)    |       | - Intel HEX TreeMap patcher     |
| - Lz4.kt (16KB dict codec)    |       | - Mode button dispatch tables   |
| - Patches ctrl_v2.wkfw data   |       | - IA8201 sidetone dB curve      |
+---------------+---------------+       +----------------+----------------+
                |                                        |
                +-------------------+--------------------+
                                    v
+-------------------------------------------------------------------------+
|                    UsbFlasher.kt (Android UsbManager)                   |
| - Actions ISP Recovery (0x2E2C:0x6026 -> 0x10F5:0x7074 LDRM)            |
| - PIC32 AN1388 HID Flasher (0x10F5:0x2197 -> 0x10F5:0x219B)             |
+-------------------------------------------------------------------------+
```

### 1.3 Brick-Proof Design Philosophy
Both firmware pipelines follow a strict **immutable bootloader & verified-bounds** rule:
- **Controller:** The `ATEM` INI, `tag=0x4` (`IPRM` recovery bootloader), `tag=0x2` (`LDRM` update bootloader), and all `tag=0x1` MIPS32/MIPS16e instructions remain untouched in the APK builder; only verified RGB palettes, UI text slots, accent tags, and LZ4 bitmap frames are modified, followed by a full decrypt + round-trip `verify()` pass.
- **Headset:** The PIC32 AN1388 bootloader resides in protected boot flash (`0x1FC00000`) and is never erased or written. `HeadsetFirmware.build()` enforces `minAddr == 0x1D007F00` and `maxAddr <= 0x1D03FFFF` before any USB packet is sent.

---

## Page 2: Controller Container Format (`WFKW`) & Two-Layer Cipher

### 2.1 Parsing the `WFKW` Container
Stock firmware (`LBX1482_stock_v1.1.4.wkfw`, `3,054,494` bytes) and `This One Works V2` (`LBX1482_GTA6_V2_ULTIMATE.wkfw`, `3,060,478` bytes) begin with a 12-byte little-endian header followed by a 16-byte-per-entry section directory:

| Offset | Size | Field | Description |
| :--- | :--- | :--- | :--- |
| `0x00` | 4 B | `magic` | ASCII `"WFKW"` |
| `0x04` | 4 B | `version` | Container format version |
| `0x08` | 4 B | `count` | Number of sections (`5`) |
| `0x0C + i*16` | 16 B | `entry[i]` | `tag (u32)`, `length (u32)`, `offset (u32)`, `checksum (u32)` |

Each section's `checksum` is the unsigned 32-bit sum of every **encrypted** byte in that section (`sum(raw) & 0xFFFFFFFF`).

### 2.2 Section Inventory (`This One Works V2`)
| Index | Tag | Type | Size (Bytes) | Offset | Purpose |
| :--- | :--- | :--- | :--- | :--- | :--- |
| 0 | `0x4D455441` (`ATEM`) | Plaintext INI | `194` | `0x5C` | Firmware manifest & version metadata |
| 1 | `0x4` | `IPRM` | `47,328` | `0x11E` | Low-level Actions USB ISP recovery (`0x2E2C:0x6026`) |
| 2 | `0x1` | `APRM` | `425,856` | `0xB9FE` | Main MIPS32/MIPS16e MCU code + `cfw_v2.bin` |
| 3 | `0x2` | `LDRM` | `99,808` | `0x7397E` | LDRM firmware update bootloader (`0x10F5:0x7074`) |
| 4 | `0x5` | `APRM` | `2,487,200` | `0x8BF5E` | Display LCD MCU code + LZ4 asset bank |

### 2.3 Two-Layer Stream Cipher (`Wkfw.kt`)
Every section except `ATEM` is encrypted with two sequential layers:
1. **Layer 1 (Repeating 32-byte XOR):**
   ```
   KEY1 = 3ad6c894 f927acbb f70a567d cab3960c de8dbc7c dbe05170 d32215f8 4549971f
   ```
   Each byte at index `i` is XORed with `KEY1[i % 32]`.
2. **Layer 2 (Plaintext-Triggered 32-byte Block Stream Cipher):**
   ```
   KS31 = 02878995 6c9ff876 6ad3e282 450e9d99 7104eb77 09b58d7a 57893468 34bfa8
   ```
   Data is processed in 32-byte blocks (`blk = 0, 32, 64, ...`). Within each block:
   - During **encryption**, we inspect the *plaintext* byte `plain[blk + j]` (`0 <= j < blk_len - 1`). If `popcount(plain[blk + j] & 0x3C)` is odd, every subsequent byte `plain[blk + j + 1 .. end - 1]` is XORed with `KS31[0 .. len - j - 2]`.
   - During **decryption**, because `j` triggers *only* on bytes strictly after `j`, decrypting left-to-right recovers `plain[blk + j]` before evaluating its parity predicate, making decryption exact and deterministic.

### 2.4 `ACTH` Header/Tail Mirror & 32-Byte Alignment
Every decrypted `APRM` section (`tag=0x1` and `tag=0x5`) carries a 48-byte `ACTH` header at `0x00..0x2F` and an identical 48-byte `ACTH` tail mirror at `hdr_len - 0x30 .. hdr_len`, where `uint32_le` at offset `0x1C` stores `hdr_len`. Furthermore, `tag=0x1` must be a multiple of 32 bytes (`len % 32 == 0`) so Layer 2 terminates cleanly on a block boundary.

---

## Page 3: Solving the Controller Bootloop (`MEMORYCTL` SRAM Conflict)

### 3.1 Symptom Analysis Across Firmware Revisions
Before the fix, different builds behaved in a puzzling pattern:
- `LBX1482_GTA6_PINK_SAFE.wkfw` (no custom SRAM usage): **booted 100% reliably.**
- `LBX1482_GTA6_PINK_CFW.wkfw` (`macro_p6` running every 4 ms): **bootlooped immediately on power-on.**
- `THIS ONE WORKS` (`LBX1482_GTA6_V2_ULTIMATE.wkfw`): **booted initially**, showed the 20 effects, and **started bootlooping** once Mode 2 dynamic lighting was saved to NVRAM.

### 3.2 Hardware Root Cause in `bt_ctrl_init`
Disassembly of `02_tag_0x1.bin` at `0xbf04a5f0..0xbf04a608` (`bt_ctrl_init`) uncovered the exact hardware cause:
```c
*(volatile uint32_t *)0xc0000110 |= 0x31; // Actions ATS285X MEMORYCTL
```
On the Actions ATS285X SoC, writing `0x31` to `MEMORYCTL` (`0xc0000110`) remaps the SRAM banks at **`0xbfc3eae0..0xbfc41200`** (`URAM0`/`URAM1`/`DSPRAM`) **away from the MIPS CPU bus** and hands them exclusively to the Bluetooth Link-Layer baseband (`CT`).
- Our older CFW builds placed their state and frame buffers at **`0xbfc3f800`**—right inside `0xbfc3eae0..0xbfc41200`.
- When `cfw_home_x_cycle_fx` or Mode 2/3/4 ran (or on every 4 ms macro tick), the MIPS CPU attempted to load/store `0xbfc3f800`, triggering an unrecoverable hardware bus fault and watchdog reset.

### 3.3 Full Main MCU SRAM Map & Safe Linker Gap
By auditing `02_tag_0x1.bin`, we mapped every region of Main MCU SRAM:

| Address Range | Size | Owner | Safe for CFW? |
| :--- | :--- | :--- | :--- |
| `0xbfc21000..0xbfc26034` | ~20 KB | Stock `.data` | No |
| `0xbfc26038..0xbfc39768` | ~78 KB | Stock `.bss` | No |
| `0xbfc3eae0..0xbfc41200` | ~9.5 KB | **Bluetooth `MEMORYCTL` SRAM** | **NO (Causes Bootloop!)** |
| `0xbfc47fb8..0xbfc485b8` | `1,536` B | Highest static kernel thread stack (`0xbf052f86`) | No |
| **`0xbfc485c0..0xbfc487ff`** | **`576` B** | **Unused CPU SRAM Linker Padding** | **YES (100% Safe)** |
| `0xbfc48800..0xbfc4c000` | `14` KB | RTOS Buddy Heap (`7` pages × `2,048` B @ `0xbf063310`) | No (Keep stock `7`) |

### 3.4 Exact Layout of the `0xbfc485c0..0xbfc487ff` Safe Workspace
- **`0xbfc485c0..0xbfc485df` (32 B):** `CFW_M2_PHASE_FP`, `CFW_M3_PHASE_FP`, `CFW_M4_VAL_FP`, `CFW_M4_DIR`, `CFW_INIT_MAGIC` (`0x56433634`), `CFW_FX_SELECT` (`0..19`), `CFW_MAP_TARGET` (`0=P1, 1=P4`), `CFW_FRAME_CTR`.
- **`0xbfc485f0..0xbfc4861f` (48 B):** `MacroState` (`ST_MAGIC = 0x4b504d38`, `ST_TICK`, `ST_STATE`, `ST_PREV_RAW`, `ST_WAIT_REL`, `ST_LOOP_MODE`, `ST_DOWN_TICK`, `ST_PLAY_START_TICK`, `ST_SAVED_CNT`, `ST_REC_CNT`, `ST_PLAY_IDX`, `ST_STEP_TICKS`, `ST_LAST_BTN16`, quantized triggers/sticks, `ST_PREV_HASH`).
- **`0xbfc48620..0xbfc487ff` (480 B):** `SRAM_FRAMES` (`40` RLE-compressed macro frames × `12` bytes/frame).

---

## Page 4: Controller Custom Firmware (`cfw_v2.S` & `build_lbx1482_gta6_cfw.py`)

### 4.1 MIPS32 / MIPS16e Cross-ISA Calling Rules
Stock `tag=0x1` code is compiled in **MIPS16e** (odd instruction addresses with LSB=1 for `jalr`), whereas `cfw_v2.S` is compiled in **pure MIPS32** (`.set nomips16`, `.set noreorder`) linked at `0xbf08e800` (`+0x66800` in `tag=0x1`).
- Stock hooks jump *into* `cfw_v2.bin` using `jalx` (e.g., `0xbf0434f6` → `jalx 0xbf08e838`).
- `cfw_v2.S` calls *back* into stock MIPS16e functions (`FN_GET_APP_CTX`, `FN_LED_APPLY`, `FN_SCHED_SAVE`, `FN_P1_P4_REMAP`, `FN_GAMEPAD_RUMBLE`, etc.) using `CALL_M16` (`lui/ori` odd address into `$t9`, then `jalr $t9; nop`) with **zero `jalx` instructions** inside MIPS32 code.

### 4.2 Jump Table & All 18 Tag 1 Hooks
The fixed 8-byte-aligned jump table at `0xbf08e800..0xbf08e838` exposes 8 entry points:
1. `+0x00` (`0xbf08e800`): `cfw_home_x_cycle_fx` — Hooked at `0xbf030142` (Home `X` button cycles `CFW_FX_SELECT` `0..19` and activates Mode 2).
2. `+0x08` (`0xbf08e808`): `cfw_home_b_toggle_eco` — Hooked at `0xbf02ffca` (Home `B` button toggles Battery Saver ECO mode).
3. `+0x10` (`0xbf08e810`): `cfw_vib_slider_handler` — Hooked at `0xbf02ef10` (0–20 vibration slider).
4. `+0x18` (`0xbf08e818`): `cfw_scale_rumble` — Hooked across all 8 GIP rumble motor slots (`0xbf0360f4..0xbf0367e8`), preserving `$v1, $s0..$s7, $t8, $t9` and scaling duty to `40..100%`.
5. `+0x20` (`0xbf08e820`): `cfw_led_mode2_dispatch` — Hooked at `0xbf031ff8` (20 smooth 50 FPS effects).
6. `+0x28` (`0xbf08e828`): `cfw_led_mode3_smooth` — Hooked at `0xbf03207a` (50 FPS Neon Wave).
7. `+0x30` (`0xbf08e830`): `cfw_led_mode4_smooth` — Hooked at `0xbf03224c` (50 FPS Smooth Breathing).
8. `+0x38` (`0xbf08e838`): `cfw_macro_and_remap_hook` — Hooked at `0xbf0434f6` (Profile 6 Combo Recorder).

### 4.3 Why the 20 Lighting Effects Were Fast & How We Smoothed Them
Previously, `cfw_led_mode2_dispatch` used `(frame * spd_mul * 3) % 360` (`600°/s` at Fast) and integer LED index modulo `(frame * spd_mul) % 11`, causing harsh 1-LED jumps.
In `cfw_v2.S`, Mode 2 now uses a **12.4 fixed-point sub-degree phase accumulator** (`CFW_M2_PHASE_FP`, `0..5759`):
- **Slow (`0`):** `+20` per `20 ms` (`1.25°/frame` → `5.76s` per 360° cycle)
- **Medium (`1`):** `+40` per `20 ms` (`2.50°/frame` → `2.88s` per 360° cycle)
- **Fast (`2`):** `+76` per `20 ms` (`4.75°/frame` → `1.52s` per 360° cycle)

Shared leaf helpers (`tri180_t0`, `scale180_t4`, `soft_wake_t3`, `wrap360_t1`) interpolate across all 11 LEDs continuously, keeping the entire `cfw_v2.bin` binary at `5,952` bytes so `tag=0x1` (`425,856` B = `0x67f80`) stays strictly below the `0x68000` boundary.

### 4.4 Profile 6 Combo Recorder & Triggers Cleanup
- **Recorder State Machine:** Runs **only** when `app_ctx->profile == 5` (Profile 6). Raw `P1` (`ev80+24` bit 29) and `P4` (`ev80+28` bit 3) are captured into `$s7` *before* stripping so `P1` or `P4` reliably stops recording, binds the macro to that paddle (`CFW_MAP_TARGET`), and compresses buttons (`16`-bit packed via `xbox_key_table`), triggers (`>>2`), and sticks (`>>8`) into 12-byte RLE frames.
- **Triggers Menu Cleanup:** Removed the 4 `TRIGGERS → RECORDER` string replacements in `tag=0x5` and removed forced digital hair-triggers so analog triggers behave normally on all profiles.

---

## Page 5: Stealth Ultra OLED Asset Bank & MIPS32 Simulation

### 5.1 Tag 5 (`0x5`) UI Strings & Global Accent Tagging
Inside decrypted `tag=0x5`, UI colors are embedded as 7-byte ASCII hex tags (`#13d7ff` in stock, `#ff2a9d` in `This One Works V2`). Every string slot is null-padded to its exact original byte length:
- Version banner at `0x19DBC4` (`29` B): `#<hex6> <label>%d.%d.%d#`
- Home status banner at `0x19DBEC` (`15` B): `<msg>#`
- App title at `0x5D09C` (`18` B): `<title>\0`
- Dynamic effect labels at `0x5CE28`, `0x5CE34`, `0x5CE44`, `0x5CE54` (`9`, `12`, `12`, `7` B)

### 5.2 The 4 KB LZ4 Asset Bank (`tag=0x5`)
All OLED bitmaps (320×172 RGB565 LE frames = `110,080` bytes each) live inside a contiguous LZ4-compressed asset bank:
- **External Dictionary:** `DICT_OFF = 0x19E3B4` (`16,384` bytes)
- **Offset Table:** `TBL_OFF = 0x1A23B4` (`1,434` `uint32_le` offsets → `1,433` 4 KB blocks)
- **Compressed Pool End:** `POOL_END = 0x250A94` (`708,728` bytes total budget)
- **Key Frame Offsets inside Uncompressed Bank:**
  - `HOME_BG`: `0x241972` (Home Screen Wallpaper)
  - `SPLASH_1`: `0x2FDA22` (Boot Splash Frame 1)
  - `SPLASH_2`: `0x318822` (Boot Splash Frame 2)

To edit any picture without corrupting neighboring assets, only the 4 KB blocks overlapped by the target frame are decompressed (using `dict_16k`), patched, recompressed with raw LZ4, verified against `POOL_END`, and written back with an updated 1,434-entry offset table.

### 5.3 MIPS32 Simulator Verification (`sim_cfw_v2.py`)
Every instruction in `cfw_v2.bin` was verified in a pure-Python MIPS32 simulator enforcing:
1. Strict caller-register preservation in `cfw_scale_rumble`.
2. Zero memory reads/writes inside `0xbfc3eae0..0xbfc41200` (Bluetooth SRAM) or `0xbfc48800..0xbfc4c000` (Buddy Heap) — all CFW accesses stayed strictly inside `0xbfc485c0..0xbfc48637`.
3. Smoothness check across all 20 Mode 2 effects (`<= 9%` max per-frame step at 50 FPS).
4. Full Profile 6 Combo Recorder lifecycle (hold `P1` 301 ticks → record buttons/triggers/sticks → tap `P1`/`P4` to bind → play once → double-tap loop → cancel).

---

## Page 6: Reverse Engineering the Stealth Pro Headset (`8599`, `v4.14.1311`)

### 6.1 Hardware & USB Enumeration
The Stealth Pro Xbox Headset (`8599`) uses two USB PIDs under Turtle Beach `VID 0x10F5`:
- **Application Mode (`0x10F5:0x2197`):** Exposes a 64-byte vendor HID interface (`UsagePage 0xFF00`). Responds to version query `[0x0B, 0x11, 0x00...]` with MCU version and Device ID.
- **PIC32 Bootloader Mode (`0x10F5:0x219B`):** Microchip AN1388 USB HID bootloader residing in protected boot flash (`0x1FC00000`).

### 6.2 Application Flash Layout & Brick-Proof Boundaries
The headset's Intel HEX image (`8599_firmware.hex`, `600,324` bytes) maps exclusively to physical addresses **`0x1D007F00..0x1D03FFFF`** (virtual `0x9D007F00..0x9D03FFFF`). Because the AN1388 bootloader never erases `0x1FC00000`, any failure or cable disconnect during flashing leaves the headset safely in `0x219B` bootloader mode, ready to retry or restore `8599_firmware.hex`.

### 6.3 Side Mode Button Dispatch Tables
Decompilation (`headset_8599_decompiled.c`) and disassembly (`build_patch.py`) located two identical 12-byte-per-entry UI dispatch tables—`.dinit State 2` at **`0x9D014D44`** and `.rodata State 3/4` at **`0x9D037AE8`**—where entries `+6` through `+9` store the MIPS16e function pointers (LSB=1) for Mode Button (`0x0B`) gestures:

| Table Slot | Gesture | Event Code | Verified Target Options |
| :--- | :--- | :--- | :--- |
| `+6*12 + 8` | Single Press | `0x0102` | `0x9D0338A1` (Master Vol ↔ Mix), `0x9D0337ED` (Mic Mon ↔ Mix), `0x9D033685` (Cycle EQ), `0x9D03383D` (Power Off) |
| `+7*12 + 8` | Double Press | `0x0502` | Same verified function pointers |
| `+8*12 + 8` | Triple Press | `0x0702` | Same verified function pointers |
| `+9*12 + 8` | Hold / Long Press | `0x0302` | Same verified function pointers |

### 6.4 Knowles IA8201 Sidetone / Mic Monitoring Curve
- **24-Step Gain Table (`0x9D031250`):** `24 × int16_le` dB values (step `0` = `-128 dB` mute).
  - Stock: `-37..-15 dB`
  - Boosted (`v2`): `-18..+16 dB` (up to `+31 dB` / `~35.5×` amplitude louder than stock max)
  - Max Overdrive: `-12..+20 dB`
- **Boot Default Step (`0x9D014378 + 6`):** `uint16_le` default step (`13` stock → `20` in `v2`, customizable `0..23` in the APK).
- **Boot Initialization (`FUN_9d00ee78`) & 10s Revert (`FUN_9d033868`):** `hs_v2.hex` already includes the verified MIPS16e patches forcing Mic Monitoring ON at boot (`DAT_800072cf = 0`), defaulting the Slide Wheel to Game/Chat Mix (`ID 8`), and auto-reverting temporary Volume/Sidetone modes after 10 seconds.

---

## Page 7: Standalone Android Firmware Engines (`Wkfw.kt`, `Lz4.kt`, `ControllerFirmware.kt`, `HeadsetFirmware.kt`)

### 7.1 Pure-Kotlin `Lz4.kt` & `Wkfw.kt`
To run completely offline on Android with zero native C/Python dependencies:
- **`Lz4.kt`** implements both:
  - `decompress(src, from, to, dict, expected)` with 16 KB external dictionary back-references (`offset > o` reads from `dict[dlen - (offset - o)]`).
  - `compress(src)` using a 4-byte sequence hash table (`HashMap<Int, IntArray>`) with a 16-entry ring buffer per 4-byte key, matching the Python builder's compression ratio so modified OLED wallpapers fit inside `POOL_END`.
- **`Wkfw.kt`** parses/packs `WFKW` headers, computes 32-bit additive checksums, runs Layer-1/Layer-2 encrypt/decrypt, and computes `MD5` via `MessageDigest.getInstance("MD5")`.

### 7.2 `ControllerFirmware.kt` Build Pipeline
1. Reads `assets/ctrl_v2.wkfw` (`This One Works V2`).
2. Preserves `ATEM`, `0x4`, and `0x2` bit-exact.
3. Decrypts `tag=0x1` and writes the user's `8 × 12` RGB palettes at `0x578D4`.
4. Decrypts `tag=0x5`, replaces all 23 `#ff2a9d` accent tags with the user's chosen `#RRGGBB` hex color, writes sanitized ASCII strings into `SLOT_VERSION`, `SLOT_HOME`, `SLOT_TITLE`, and `SLOT_FX[0..3]`, and—if a custom image was picked—calls `replaceImages()` to LZ4-patch `HOME_BG` (`0x241972`).
5. Runs `verify()` (re-parses `WFKW`, checks section tags `[ATEM, 0x4, 0x1, 0x2, 0x5]`, checks `tag=0x1` `len % 32 == 0 && len < 0x68000`, and verifies palette byte 0) before writing `LBX1482_CUSTOM.wkfw` and `LBX1482_CUSTOM_MD5.bin`.

### 7.3 `HeadsetFirmware.kt` Build Pipeline
1. Parses `assets/hs_v2.hex` (or `hs_stock.hex` for Stock Restore) into a `TreeMap<Int, Byte>` keyed by 32-bit physical address.
2. Patches both dispatch tables (`0x9D014D44` and `0x9D037AE8`) with the user's 4 selected `ButtonAction` pointers.
3. Writes the 24-step `int16_le` sidetone table at `0x9D031250` and default step at `0x9D014378 + 6`.
4. Enforces `minKey == 0x1D007F00 && maxKey <= 0x1D03FFFF` and generates checksummed Intel HEX records ready for `UsbFlasher.kt`.

---

## Page 8: Android USB-OTG Host Flasher & Recovery (`UsbFlasher.kt`)

### 8.1 USB Device Discovery & Permissions (`usb_devices.xml`)
`AndroidManifest.xml` declares `<uses-feature android:name="android.hardware.usb.host" />` and an `intent-filter` for `USB_DEVICE_ATTACHED` matching:
- `0x10F5:0x2197` (`4341:8599`) — Stealth Pro Headset (App)
- `0x10F5:0x219B` (`4341:8603`) — Stealth Pro Headset (PIC32 Bootloader)
- `0x10F5:0x7073` (`4341:28787`) — Stealth Ultra Controller (Normal)
- `0x10F5:0x7074` (`4341:28788`) — Stealth Ultra Controller (LDRM Update)
- `0x2E2C:0x6026` / `0x5826` (`11820:24614` / `22566`) — Stealth Ultra Actions USB ISP

`UsbFlasher.openVendorHid()` opens the `UsbDevice`, locates the HID interface (`USB_CLASS_HID`) with its `IN` and optional `OUT` interrupt/bulk endpoints, and claims it exclusively. If no `OUT` endpoint is exposed, `hidWrite64()` falls back to `controlTransfer(0x21, 0x09, 0x0200, 0, buf, 64, 1500)` (`HID Set_Report`).

### 8.2 Stealth Pro Headset PIC32 AN1388 Flash Sequence (`flashHeadset`)
1. **Enter Bootloader:** If `0x10F5:0x2197` is connected, sends the 64-byte `changeToBootloader` packet (`03 00 B3 29 16 28 E6 A4 21 61 D3 F4 24 C6 69 BF 5D`) and polls up to 12 seconds for `0x10F5:0x219B`.
2. **Handshake (`QueryInfo` ×2):** Sends `[0x02, 0x01]` and requires two valid replies (`rx[0] >= 4 && rx[1] == 0x01`).
3. **Erase Application Flash:** Sends `[0x02, 0x02]` with a 15-second timeout (`rx[0] >= 2 && rx[1] == 0x02`), followed by a `1,000 ms` settle delay.
4. **Stream Intel HEX Records:** For each `HexRecord`, builds a 64-byte packet `[len + 7, 0x03, raw_record_bytes...]` and checks `rx[3] == 0x00` (with 3 retries per record).
5. **Sign & Reboot:** Sends `SignFlash` (`[0x02, 0x06]`), waits `400 ms`, and sends `JumpToApp` (`[0x02, 0x05]`).

### 8.3 Stealth Ultra Controller Actions ISP Unbrick (`recoverControllerIsp`)
When a controller is in Actions USB ISP mode (`0x2E2C:0x6026` or `0x5826`), `recoverControllerIsp()` sends `CMD_CONNECT` (`0xAE` at byte 0), waits `250 ms`, and sends `CMD_RUN_LDROM` (`0xAC` at byte 0, `packno = 0x01` at byte 4), rebooting the controller cleanly into LDRM Update Mode (`0x10F5:0x7074`).

---

## Page 9: Jetpack Compose Live Dashboard (`MainActivity.kt`)

### 9.1 Dark-Neon UI Design
`MainActivity.kt` implements a single-screen, high-contrast dark-neon interface (`#0A0A0F` background, `#13131C` glass cards, `#FF2A9D` Neon Pink & `#00F0FF` Neon Cyan accents):
- **Live USB Status Bar:** Automatically updates via `BroadcastReceiver` on `USB_DEVICE_ATTACHED`, `USB_DEVICE_DETACHED`, and `USB_PERMISSION`, showing a one-tap **Allow USB** button when permission is needed.
- **Device Switcher:** Instant toggle between **Stealth Ultra Controller** and **Stealth Pro Headset**.

### 9.2 Live 50 FPS Controller Preview (`LiveControllerPreview`)
- Uses `rememberInfiniteTransition` with `LinearEasing` over exact cycle durations matching `cfw_v2.S` (`5760 ms` Slow, `2880 ms` Medium, `1520 ms` Fast).
- Renders an **11-LED ring** with radial glow halos around a **320×172-proportioned OLED Command Display** frame displaying the user's live Home Screen message and accent color.
- **Interactive Editors:**
  - **Effect & Speed Selector:** Cycle all **20 lighting effects** (`Spectrum Flow` through `Cyber Wing`) and 3 speeds.
  - **Custom Color & Animation Designer:** Select any of the 8 palettes (`Vice Neon`, `Miami Sunset`, `Cyberwave`, `Police Strobe`, `Flamingo`, `Gold Fuchsia`, `Midnight Palm`, `Ultra Violet`), tap any of the 12 LED steps, and assign colors from the swatch bar, plus set the global UI accent color.
  - **Vibration & OLED Controls:** `0–20` vibration overdrive slider, text fields for Home Message, App Title, and Version Label, and an Android photo picker (`ActivityResultContracts.GetContent`) that scales any image to `320×172` RGB565 LE.

### 9.3 Headset Studio Controls
- **Side Mode Button Action Pickers:** Chip selectors for Single Press, Double Press, Hold/Long Press, and Triple Press.
- **Sidetone / Mic Monitoring Boost:** Preset chips (`Stock -37..-15 dB`, `Boosted -18..+16 dB`, `Max Overdrive -12..+20 dB`) + `0–23` boot default step slider showing live dB readout.
- **1-Tap Actions:** **Flash Headset (USB-C)** and **Restore Stock** with live progress bar.

---

## Page 10: Build, Verification & Tablet Deployment Summary

### 10.1 Unit Test Suite (`FirmwareTest.kt`)
All core codecs and firmware builders were verified with JUnit 4 (`./gradlew test assembleDebug`):
- **`lz4RoundTrip`:** Compresses and decompresses synthetic payload data with 100% byte-for-byte equality.
- **`controllerFirmwareBuildAndVerify`:** Loads `assets/ctrl_v2.wkfw`, applies custom accent color and OLED strings, runs `Wkfw` repack + `verify()`, and confirms `> 3,000,000` byte output and valid 32-char MD5.
- **`headsetFirmwareBuildAndVerify`:** Loads `assets/hs_v2.hex`, remaps Single Press to `CYCLE_EQ`, applies `MAX_OVERDRIVE` sidetone at step `18`, verifies the `0x1D007F00..0x1D03FFFF` range, and confirms `> 10,000` valid Intel HEX records ending with EOF (`type == 1`).

### 10.2 APK Output & Tablet Deployment
- **Build Command:** `JAVA_HOME=/Users/jasonhardaway/Applications/jdk-21.0.13+9/Contents/Home ./gradlew test assembleDebug` → **`BUILD SUCCESSFUL in 50s`** (`65` tasks, `testDebugUnitTest` & `testReleaseUnitTest` passed).
- **APK Artifact:** `/Users/jasonhardaway/Documents/new app maker/StealthStudio/app/build/outputs/apk/debug/app-debug.apk`
- **Target Device Deployment:** Installed via `adb install -r` onto `X10ULTRA` (`054669`) and launched cleanly into `com.kp.stealthstudio/.MainActivity`.

---

*End of 10-Page Technical Reference*
