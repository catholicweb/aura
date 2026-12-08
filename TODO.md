# TODO — pasos que faltan

Estado: ✅ Fase 0 hecha (OTA desde GitHub + rollback). Fases 1-4 preparadas sin placa. `[~]` = escrito pero sin verificar en hardware/CI.

## Fase 1 — Validar la base (antes de seguir)
- [ ] Compilar con ESP-IDF 6.1 en el S31 y corregir lo que falle (nombres de componentes, headers)
- [x] Confirmar tamaño de flash y ajustar `partitions.csv` (la placa trae 16 MB: dos slots OTA de 4 MB; falta confirmar offsets del bootloader en el primer build)
- [~] Confirmar que `esp-idf-ci-action` con `v6.1` + `esp32s31` compila en GitHub Actions (workflow nuevo en `docs/github-workflows/release.yml`: pegarlo en `.github/workflows/release.yml`)
- [~] Primer ciclo completo: flash por USB → merge a `main` → la placa se actualiza sola a `0.1.N` (despliegue automático en cada merge; las ramas solo compilan; falta pegar el workflow y probarlo con la placa)

## Fase 2 — Captura de audio
- [~] Driver del micro integrado, 48 kHz mono: micro analógico de la placa tras el códec ES8311 (I2S + I2C; pines por defecto en Kconfig, sacados de una config comunitaria de esta placa: contrastar con el esquemático; `mic_i2s.c` + `codec_es8311.c`, sin compilar ni probar)
- [~] Abstracción `audio_in` (fuente → ring buffer) para añadir más micros por otros pines (`audio_in.c`, `audio_source_read()`; fuente de tono 440 Hz con `AB_AUDIO_TEST_TONE` para probar sin micro)
- [ ] Medir latencia de captura (el log da una estimación teórica `cap latency`, ~15 ms con los valores por defecto; falta medirla de verdad con la placa)

## Fase 3 — PoC Auracast (el mayor riesgo, hacerlo pronto)
- [~] Encoder LC3: `esp_audio_codec` (SIMD del S31) como backend por defecto en `lc3_enc.c`, sin compilar; liblc3 queda como alternativa; la tarea de codificación va fijada al core 1, que es el del SIMD
- [~] Un BIG con un BIS: micro → LC3 → broadcast (BAP Broadcast Source) (hecho: fuente → LC3 → BAP Broadcast Source sobre NimBLE en `out_auracast.c` + `ble_host.c`, siguiendo el ejemplo del IDF 6.1; sin compilar ni probar en la placa, ver `docs/auracast-notes.md`)
- [ ] Probar con el JBL Flip 7 real: ¿lo ve y se une desde su interfaz sencilla? (plan de pruebas en `docs/auracast-notes.md`; sigue sin verlo con los datos de Harman por defecto)
- [~] Escáner Auracast (`CONFIG_AB_AURACAST_SCAN`, `auracast_scan.c`): con el Flip 7 como fuente, imprime su anuncio extendido + BASE para copiarlo (`AB_AURACAST_JBL_MFG_HEX`, `AB_AURACAST_EXTRA_AD_HEX`, PHY, contexto, canal); sin compilar ni probar en la placa
- [~] Preset **Interop** (BAP 48_2_2) por defecto en el BIG principal, por si el JBL rechaza el set de baja latencia
- [~] Averiguar qué necesita el JBL para reconocerlo: datos de fabricante de Harman (company ID 87 = 0x0057, 16 bytes a cero + DF FD) en el anuncio extendido; ya generados y comprobados en PC (`auracast_adv.c`, `test/host/run.sh`). Terceros lo han probado solo con un JBL Go 4: falta probar con el Flip 7 (ver `docs/auracast-notes.md`)
- [ ] Remuestreo con el ASRC por hardware (`esp_asrc` ~1.0.x, modo AUTO) cuando la fuente y el BIG no coincidan (p. ej. 48 → 24 kHz)
- [ ] Sincronizar el I2S con el reloj Bluetooth (hardware del S31) para evitar deriva entre captura e ISO: el ejemplo del IDF usa `CONFIG_EXAMPLE_AUDIO_TX_TIMESTAMP`, `esp_ble_audio_bap_stream_send_ts()` y `esp_ble_audio_bap_stream_get_tx_sync()` (LE Read ISO TX Sync); falta adaptarlo
- [ ] Fijar versión de ESP-IDF (LE Audio está en preview): el código se ha escrito contra v6.1.1

## Fase 4 — Perfiles de BIG
- [~] Estructura de config por BIG: nombre, idioma, códec (24/48 kHz, 7,5/10 ms), octetos/frame, retransmisiones, latencia máx., presentation delay, clave
- [~] Preset **baja latencia** (2M PHY, 7,5 ms, pocas retransmisiones)
- [~] Preset **largo alcance** (más retransmisiones, 10 ms, más potencia TX; Coded PHY solo si los altavoces lo reciben)
- [~] Varios BIG simultáneos; guardar en NVS (`big_manager.c`, `big_store.c`; cada BIG lee de su propio reader del `audio_in`; NimBLE admite como máximo 2 BIG, `big_manager` ignora el resto; falta comprobar que el controlador del S31 los acepte a la vez)
- [ ] Medir latencia extremo a extremo de cada preset

## Fase 5 — Salida USB
- [~] Anfitrión USB (clase de audio, UAC 1.0 con `espressif/usb_host_uac`) que envía el audio al USB-C del Flip 7 (`usb_out.c`; el USB-A de la placa va al OTG como host; elige formato entre los que anuncie el altavoz: 16/24/32 bits, mono/estéreo; compila en CI, sin probar en la placa)
- [ ] Probar con el Flip 7 real: ¿enumera? El log `usb_out` imprime VID/PID y cada alt setting. Si es UAC 2.0 el componente no lo ve (la sonda lo avisa) y habría que escribir un cliente UAC 2.0 propio
- [ ] Comprobar que el puerto USB-A da 5 V (si no, `CONFIG_AB_USB_VBUS_GPIO` con el pin del interruptor de VBUS, mirar el esquemático)
- [ ] Ajustar tamaños de buffer/paquete; medir latencia como monitor de escenario
- [ ] Reloj/ASRC entre USB y captura (usar el ASRC por hardware del S31)

## Fase 6 — Procesado (DSP)
- [ ] Grafo fuente → procesado → sinks
- [ ] Ganancia/volumen, HPF, EQ paramétrico simple, limitador
- [ ] Parámetros editables en caliente (sin cortes de audio)

## Fase 7 — Configuración por Bluetooth + web
- [~] Servicio GATT propio: característica de config (JSON) + estado (`cfg_gatt.c`, `app_cfg.c`, `cfg_json.c`; el estado se lee por polling cada 2,5 s en vez de notificaciones; sin probar en la placa)
- [~] Definir el esquema de parámetros (versionado): `v:1` en `cfg_json.h`, probado en PC (`test/host/test_cfg_json.c`); protocolo en `docs/gatt-config.md`
- [~] Emparejamiento/seguridad (evitar que cualquiera cambie la config): passkey estático `AB_CFG_PASSKEY` + bonding; cambiarlo en `sdkconfig.local` (el repo es público)
- [~] Web en `docs/index.html` (no `/web`) publicada en GitHub Pages (Settings > Pages > main, carpeta /docs) con Web Bluetooth; botón Demo para probarla sin placa
- [~] Provisioning de WiFi desde la web (`net_set_credentials`; dejar `CONFIG_AB_WIFI_SSID` vacío para que el arranque no las pise)
- [ ] Nota: iOS Safari no soporta Web Bluetooth (usar Bluefy o similar)
- [ ] Probar coexistencia GATT + Auracast + WiFi

## Fase 8 — Traducción con Gemini Live
- [ ] Cliente WebSocket TLS contra la API de Gemini Live (PCM 16 kHz de ida, audio de vuelta)
- [ ] Reconexión, gestión de errores y de la API key (no commitear; guardar en NVS)
- [ ] Salida traducida a un BIG/idioma propio
- [ ] Opción de activar/desactivar y elegir idioma desde la web
- [ ] Asumir 1–3 s de retardo (no usar en monitor de escenario)

## Fase 9 — Red y robustez
- [ ] Ethernet (la placa tiene RJ45 gigabit, PHY por RGMII) con fallback a WiFi
- [ ] Firmar imágenes (signed app images) para aceptar solo builds propios
- [ ] Watchdogs, logs y recuperación si falla un sink
- [ ] Separar el código en componentes: `audio_in`, `dsp`, `translate_gemini`, `out_usb`, `out_auracast`, `ble_config`, `ota_github`

## Fase 10 — Extras
- [ ] Más micros por otros pines (mezcla/selección)
- [ ] Medidores de nivel en la web
- [ ] Documentar el montaje en escenario
