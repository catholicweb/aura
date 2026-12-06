# esp32-audio-bridge (aura)

ESP32-S31 audio transmitter (USB + Auracast). Stage 1: self-updating from GitHub Releases.
Roadmap and status: see `TODO.md`.

## First setup
1. The repo must be public; `CONFIG_AB_OTA_REPO` in `sdkconfig.defaults` points to `catholicweb/aura`.
2. `cp sdkconfig.local.example sdkconfig.local` (git-ignored) and set WiFi credentials.
3. Check the flash size (`esptool flash_id`). `partitions.csv` assumes 4 MB; for 8 MB see the hint in `sdkconfig.local.example` (`partitions-8mb.csv`).
4. `idf.py set-target esp32s31 && idf.py build flash monitor` (once, over USB).

## Releases (tag-driven)
- `scripts/release.sh` (or `git tag vX.Y.Z && git push --tags`) triggers `release.yml`, which builds and publishes `firmware.bin` + `manifest.json`.
- The board checks every 15 min (`CONFIG_AB_OTA_INTERVAL_MIN`), downloads newer versions, reboots, and rolls back if the new image gets no network.
- Pushes to `main` do NOT reach the board. `docs/github-workflows/ci.yml` is a proposed build-only check for every push/PR (move it to `.github/workflows/`).

## Notes
- Local builds are `0.0.0-dev` and will be replaced by the first release. Set `CONFIG_AB_OTA_ENABLED=n` in `sdkconfig.local` while developing.
- Rollback only validates network connectivity, not audio. Another reason to release by tag, not on every push.
- Next hardening step: signed app images so only your builds are accepted.
