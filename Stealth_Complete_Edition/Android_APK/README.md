# KP Stealth Studio — Android APK Guide

**File:** `KP_Stealth_Studio.apk` (`com.kp.stealthstudio`, Android 8.0+ / API 26+)

## Installation
- **Direct on Phone/Tablet:** Tap `KP_Stealth_Studio.apk` in your file manager and allow installation from unknown sources.
- **Via ADB (Mac/PC):**
  ```bash
  adb install -r KP_Stealth_Studio.apk
  ```

## Features
1. **Stealth Ultra Controller Tab:**
   - **Live 50 FPS Preview:** Real-time animated 11-LED ring + center OLED preview across all 20 effects (`Slow`, `Medium`, `Fast`).
   - **Custom Colors & Palettes:** Edit all 8 × 12-step RGB palettes and global UI accent color.
   - **0–20 Vibration & OLED Editor:** Set default rumble cap, Home Screen message, App Title, Version label, and pick any photo as a custom `320×172` OLED wallpaper.
   - **Build & Verify `.wkfw`:** Compiles and verifies `LBX1482_CUSTOM.wkfw` + `_MD5.bin` in `Android/data/com.kp.stealthstudio/files/firmware/`.
   - **Unbrick ISP:** Kicks a controller in Actions USB ISP mode (`0x2E2C:0x6026`) cleanly into LDRM (`0x10F5:0x7074`).
2. **Stealth Pro Headset Tab:**
   - **Side Mode Button Remapper:** Customize Single Press, Double Press, Hold/Long Press, and Triple Press.
   - **Sidetone / Mic Monitoring Boost:** Choose `Stock (-37..-15 dB)`, `Boosted (-18..+16 dB)`, or `Max Overdrive (-12..+20 dB)` and boot default step (`0–23`).
   - **Flash Headset (USB-C) & Restore Stock:** Flashes directly over USB-C OTG using the brick-proof PIC32 AN1388 bootloader protocol (`0x10F5:0x2197` → `0x10F5:0x219B`).
