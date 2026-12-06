# esp32-audio-bridge

ESP32-S31 audio transmitter (USB + Auracast). Stage 1: self-updating from GitHub Releases.

## First setup
1. Create the GitHub repo (public) and set `CONFIG_AB_OTA_REPO="owner/repo"` in `sdkconfig.defaults`.
2. Create `sdkconfig.local` (git-ignored):
       CONFIG_AB_WIFI_SSID="your-ssid"
       CONFIG_AB_WIFI_PASS="your-pass"
3. `idf.py set-target esp32s31 && idf.py build flash monitor` (once, over USB).
4. Release: `git tag v0.1.0 && git push --tags`. CI builds and publishes `firmware.bin` + `manifest.json`.
5. The board checks every 15 min, downloads newer versions, reboots, and rolls back if the new image gets no network.

## Notes
- Partition table assumes >= 4 MB flash.
- Local builds are `0.0.0-dev` and will be replaced by the first release. Disable with `CONFIG_AB_OTA_ENABLED=n` in sdkconfig.local while developing.
- Next hardening step: signed app images so only your builds are accepted.
