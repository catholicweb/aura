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
- [~] Ver qué encoder LC3 ofrece el stack del S31 (ESP-ADF / esp_audio_codec); si no hay, portar liblc3 (wrapper `lc3_enc.c` listo con backend `liblc3`; falta el componente y ver qué ofrece el S31)
- [~] Un BIG con un BIS: micro → LC3 → broadcast (BAP Broadcast Source) (hecho: fuente → LC3 con tiempos en `out_auracast.c`, en "dry run"; falta el backend BLE/ISO, ver `docs/auracast-notes.md`)
- [ ] Probar con el JBL Flip 7 real: ¿lo ve y se une desde su interfaz sencilla? (plan de pruebas en `docs/auracast-notes.md`)
- [ ] Averiguar qué necesita el JBL para reconocerlo (broadcast name, metadatos PBP, "provider" personalizado) (hipótesis a verificar en `docs/auracast-notes.md`)
- [ ] Fijar versión de ESP-IDF (LE Audio está en preview)

## Fase 4 — Perfiles de BIG
- [~] Estructura de config por BIG: nombre, idioma, códec (24/48 kHz, 7,5/10 ms), octetos/frame, retransmisiones, latencia máx., presentation delay, clave
- [~] Preset **baja latencia** (2M PHY, 7,5 ms, pocas retransmisiones)
- [~] Preset **largo alcance** (más retransmisiones, 10 ms, más potencia TX; Coded PHY solo si los altavoces lo reciben)
- [~] Varios BIG simultáneos; guardar en NVS (`big_manager.c`, `big_store.c`; cada BIG lee de su propio reader del `audio_in`; falta saber cuántos BIG admite el controlador del S31)
- [ ] Medir latencia extremo a extremo de cada preset

## Fase 5 — Salida USB
- [ ] Dispositivo USB Audio Class (UAC2) con la menor latencia posible (OJO con la placa: el USB-C Serial/JTAG no sirve; el USB-A va al OTG pero como host; ver `docs/auracast-notes.md`)
- [ ] Ajustar tamaños de buffer/paquete; medir latencia como monitor de escenario
- [ ] Reloj/ASRC entre USB y captura (usar el ASRC por hardware del S31)

## Fase 6 — Procesado (DSP)
- [ ] Grafo fuente → procesado → sinks
- [ ] Ganancia/volumen, HPF, EQ paramétrico simple, limitador
- [ ] Parámetros editables en caliente (sin cortes de audio)

## Fase 7 — Configuración por Bluetooth + web
- [ ] Servicio GATT propio: característica de config (JSON/CBOR) + estado por notificaciones
- [ ] Definir el esquema de parámetros (versionado)
- [ ] Emparejamiento/seguridad (evitar que cualquiera cambie la config)
- [ ] Web en `/web` publicada en GitHub Pages (HTTPS) con Web Bluetooth
- [ ] Provisioning de WiFi desde la web (quitar credenciales de `sdkconfig.local`)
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
