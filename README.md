# esp32-audio-bridge (aura)

ESP32-S31 audio transmitter (USB + Auracast) on the ESP32-S31-Function-CoreBoard-1. Self-updating from GitHub Releases.
Roadmap and status: see `TODO.md`.

## Board
- ESP32-S31-WROOM-3: 16 MB flash, 16 MB PSRAM, Wi-Fi 6, Bluetooth 5.4 (LE audio capable), gigabit Ethernet (RJ45).
- Onboard analog mic -> ES8311 codec (I2S audio + I2C control). Default pins in Kconfig: MCLK 52, BCLK 53, DIN 54, WS 55, I2C SDA 51 / SCL 50 (taken from a community config for this board; check against the schematic).
- USB-C "USB Serial/JTAG" and USB-C to UART for flashing/console; the USB-A port is the OTG HS port wired as a host.

## First setup (once, over USB)
1. `cp sdkconfig.local.example sdkconfig.local` (git-ignored) and set the WiFi credentials.
2. `idf.py set-target esp32s31 && idf.py build flash monitor`.

## Deploy flow
- Work on branches. A pull request builds the firmware (nothing is published).
- Merging to `main` publishes release `v0.1.<run number>` and the board installs it within `CONFIG_AB_OTA_INTERVAL_MIN` (15 min). Docs-only changes do not redeploy.
- The workflow lives in `.github/workflows/release.yml`; the reference copy is `docs/github-workflows/release.yml`.
- Safety net: a new image that gets no network in 60 s is rolled back, and a version that was rolled back is not installed again. Audio health is not checked yet.

## Auracast diagnostics
Set `CONFIG_AB_AURACAST_SCAN=y` (see `sdkconfig.local.example`), put the JBL Flip 7 in Auracast source mode and read the `scan` log: it shows everything the speaker advertises so it can be copied (`docs/auracast-notes.md`, section 6).

## USB output
Plug the Flip 7 USB-C into the board's USB-A (OTG host) port with a USB-A to USB-C cable. By default it plays the same 440 Hz tone as the BIG (`CONFIG_AB_AUDIO_TONE_ONLY=y`); with the mic enabled it plays the mic. Read the `usb_out` log: it lists VID/PID, every audio format the speaker offers and warns if the speaker is UAC 2.0 (`usb_host_uac` only speaks UAC 1.0).

## Notes
- Local builds are `0.0.0-dev`. Set `CONFIG_AB_OTA_ENABLED=n` in `sdkconfig.local` while developing over USB so it is not overwritten.
- Next hardening step: signed app images so only your builds are accepted.
