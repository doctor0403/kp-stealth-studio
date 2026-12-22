# Stealth Pro Xbox Headset (`8599`, `v4.14.1311`) — Flashing & Controls

## Files
- `stealth_pro_xbox_headset_PATCHED.hex` — Pre-built v2 firmware (Game/Chat Mix default wheel, remapped Side Mode Button, Boosted Sidetone `-18..+16 dB`).
- `flash_stealth_pro` / `flash_stealth_pro.c` — Native macOS USB-C HID flasher.
- `Stock_Backup/8599_firmware.hex` — 100% factory stock `v4.14.1311` image.

## Patched Controls (`v2`)
- **Slide Wheel (Default):** Game / Chat Mix (always active, never times out).
- **Side Mode Button:**
  - **Single Press:** Master Volume ↔ Game/Chat Mix (10s auto-revert)
  - **Double Press:** Mic Monitoring Intensity ↔ Game/Chat Mix (10s auto-revert)
  - **Hold / Long Press:** Cycle 5 Audio / EQ Profiles
  - **Triple Press:** Clean Power Off Headset
- **Mic Monitoring:** Forced ON at boot with boosted `-18..+16 dB` gain curve.

## Flashing on macOS
Plug the headset directly into your Mac via USB-C:
```bash
./flash_stealth_pro --status
./flash_stealth_pro --flash stealth_pro_xbox_headset_PATCHED.hex
```
To restore stock firmware:
```bash
./flash_stealth_pro --flash Stock_Backup/8599_firmware.hex
```
*(You can also customize and flash directly from your phone/tablet using `Android_APK/KP_Stealth_Studio.apk`.)*
