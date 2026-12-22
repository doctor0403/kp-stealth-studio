# Stealth Complete Edition — Controller, Headset & Android Studio

This folder contains the complete, self-contained release package for **Turtle Beach Stealth Ultra (LBX1482)**, **Turtle Beach Stealth Pro Xbox Headset (8599)**, and the standalone **KP Stealth Studio Android APK**.

---

## Folder Structure

- `Android_APK/` — Standalone Android app (`KP_Stealth_Studio.apk`) for customizing both devices, previewing 50 FPS lighting animations, building `.wkfw` firmware, recovering controllers, and flashing the headset directly over USB-C OTG.
- `Controller_Stealth_Ultra/` — Ready-to-flash `This One Works V2` controller firmware (`.wkfw` + `_MD5.bin`), Windows `.bat` recovery & flash scripts, and `Stock_Backup/`.
- `Headset_Stealth_Pro/` — Patched headset firmware (`stealth_pro_xbox_headset_PATCHED.hex`), macOS USB-C flasher (`flash_stealth_pro`), C source, and `Stock_Backup/`.
- `Documentation/` — Full 10-page technical architecture & engineering reference (`stealth_studio_complete_architecture.md`).

---

## Quick Start Installation

### 1. Android App (`KP_Stealth_Studio.apk`)
1. Copy `Android_APK/KP_Stealth_Studio.apk` to your Android phone or tablet (or install via ADB: `adb install -r Android_APK/KP_Stealth_Studio.apk`).
2. Allow **"Install from unknown sources"** if prompted, then open **KP Stealth Studio**.
3. Plug in your **Stealth Pro Headset** or **Stealth Ultra Controller** with a USB-C OTG cable and tap **Allow USB** when Android asks for permission.
   - See `Android_APK/README.md` for full features.

### 2. Stealth Ultra Controller (`Controller_Stealth_Ultra/`)
1. Connect the controller to Windows via USB.
2. If the controller is stuck in a bootloop / ISP mode, double-click **`1_RECOVER_CONTROLLER.bat`** first (or use **Unbrick ISP** inside the Android app).
3. Double-click **`2_FLASH_THIS_ONE_WORKS_V2.bat`** to start the local firmware server on port `8482`.
4. Open **Turtle Beach Control Center 2** and run **Force Update / Update All** so both the Main MCU and OLED Display update 100%.
   - See `Controller_Stealth_Ultra/README.md` for controls (20 smooth FX, 0–20 vibration, Profile 6 Combo Recorder).

### 3. Stealth Pro Xbox Headset (`Headset_Stealth_Pro/`)
- **From Android (No PC/Mac needed):** Open **KP Stealth Studio** → **Stealth Pro Headset** tab → customize your Mode Button & Sidetone Boost → tap **Flash Headset (USB-C)**.
- **From macOS Terminal:** Plug the headset directly into your Mac via USB-C and run:
  ```bash
  cd Headset_Stealth_Pro
  ./flash_stealth_pro --flash-patched
  ```
  To restore factory stock `v4.14.1311` anytime:
  ```bash
  ./flash_stealth_pro --flash Stock_Backup/8599_firmware.hex
  ```
  - See `Headset_Stealth_Pro/README.md` for full button & wheel mappings.
