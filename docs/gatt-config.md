# Config GATT protocol (web controller <-> board)

Implemented by `main/cfg_gatt.c` + `main/app_cfg.c`; the client is `docs/index.html`.
Schema version: `v: 1` (`main/cfg_json.h`).

Service `7a1c0000-4a3b-4c2d-9e6f-7a8b9c0d1e2f`, advertised by the board (legacy connectable set, name = device name).
The characteristics share the service UUID with the last byte of the first group changed:

| UUID `7a1c000N-...` | N | Access | Content |
|---|---|---|---|
| CONFIG | 1 | read, write | JSON configuration |
| COMMAND | 2 | write | ASCII: `ota`, `reboot`, `save`, `factory` |
| STATUS | 3 | read | JSON, polled every 2.5 s by the page |
| SECRETS | 4 | write | JSON `{"wifi_ssid":"..","wifi_pass":".."}`, never readable |

With `CONFIG_AB_CFG_PAIRING=y` (default) every access needs a bonded, authenticated link: the phone asks
for `CONFIG_AB_CFG_PASSKEY` the first time. The default is public (this repo): set your own in `sdkconfig.local`.

## Framing of writes to CONFIG and SECRETS
First byte = flag, rest = payload (UTF-8 JSON). `3` whole message, `1` first chunk, `0` middle chunk, `2` last chunk.
The page sends chunks of 200 bytes. Maximum message 1535 bytes. COMMAND is not framed.

## CONFIG
```json
{"v":1,
 "sys":{"name":"aura","usb":true,"auracast":true},
 "bigs":[{"name":"Aura","lang":"eng","src":0,"rate":48000,"frame_us":10000,"octets":100,
          "rtn":4,"lat_ms":65,"pd_us":80000,"phy":1,"tx_dbm":127,"enc":false,"code":"",
          "jbl":true,"bid":0}]}
```
- `phy`: 1 = 1M, 2 = 2M, 3 = Coded. `tx_dbm` 127 = controller default. `bid` 0 = derived from the MAC.
- `src`: index into STATUS `src`. `rate` must equal that source's `hz` (no resampler yet).
- Unknown keys are ignored; missing BIG keys take the Interop preset; the whole `bigs` array is replaced.
- A write is validated and **staged** only. A rejected write returns ATT error 0x13 and `err` in STATUS says why.
- `save` stores the staged config in NVS and restarts (BIGs are built once at boot). `factory` erases the saved
  config (not WiFi credentials or bonds) and restarts. `reboot` restarts without saving.
- At most `maxbig` BIGs (STATUS) can run; NimBLE supports 2.

## STATUS
```json
{"fw":"0.1.7","up":3700,"heap":180000,"wifi":"connected","ssid":"home","ota":"up to date",
 "maxbig":2,"dirty":false,"err":"","src":[{"i":0,"n":"tone-440","hz":48000}]}
```
`ota` is the state of the update task (`idle`, `queued`, `checking`, `up to date`, `updating`, `failed`...).
`dirty` = staged but not saved.

## COMMAND
`ota` check GitHub for a new release now; `reboot`; `save`; `factory`.
