# Auracast: estado y lo que queda por hacer en la placa

Estado: `out_auracast.c` codifica LC3, mide tiempos y ya genera (y registra en el log) los datos de anuncio que necesita el JBL. Falta entregarlos a la pila BLE (`backend_start` / `backend_send`).

## 1. Lo que necesita el JBL para ver el stream
Los receptores JBL en modo Auracast (botón Auracast pulsado sin estar reproduciendo) solo se unen a broadcasts cuyo anuncio incluye **datos de fabricante de Harman**:
- Company ID **87 (0x0057)**; payload = **16 bytes a cero + `DF FD`** (en el anuncio van como `FF 57 00 00… DF FD`). Dos fuentes independientes lo usan igual: la herramienta Auracast de Bumble (Google) y una demo de Collabora con BlueZ.
- Probado por ellos con un **JBL Go 4**, no con el Flip 7. Bumble avisa de que el final `DFFD` podría variar según el modelo. Por eso el valor es configurable (`AB_AURACAST_JBL_*` en Kconfig) y hay que probarlo con el Flip 7 real.
- Sin ese dato el JBL ignora el broadcast en silencio, y JBL solo anuncia compatibilidad con "altavoces JBL con Auracast".
- También usan el *Public Broadcast Announcement* (0x1856, calidad alta 0x04 para 48 kHz) y la apariencia "Broadcasting Device" (0x0885).
- El Flip 7 (firmware 0.7.2.0 o posterior, app JBL One) permite cambiar el nombre y poner contraseña del Auracast propio del altavoz; para recibir el nuestro hay que ponerlo en modo receptor con el botón Auracast.
- Código: `main/auracast_adv.c` (comprobado en PC: `test/host/run.sh`).

## 2. Pila BLE (ESP-IDF v6.1, S31)
- ESP-IDF v6.1 incluye **ESP-BLE-ISO** y **ESP-BLE-AUDIO** (`components/bt/esp_ble_audio`), con BAP Broadcast Source y PBP. Parte de la lógica de perfiles viene precompilada.
- Trabajo pendiente: leer los ejemplos de LE Audio del IDF y rellenar `backend_start()` / `backend_send()`: anuncio extendido (con los datos de `auracast_build_ext_adv`), anuncio periódico con el BASE (`auracast_build_base` sirve para contrastar), BIG con un BIS y envío de cada SDU.
- Comprobar cuántos BIG/BIS admite a la vez y si se pueden fijar RTN, latencia máxima, PHY y presentation delay.

## 3. Aceleración por hardware del S31
Usado ya:
- **SIMD de 128 bits**: solo está en el **core 1**. El codificador LC3 de `esp_audio_codec` (backend por defecto de `lc3_enc.c`) se ejecuta en una tarea fijada al core 1 (`AB_LC3_CORE`). Ojo: las rutinas ensambladas con SIMD fallan si corren en el core 0. La captura de audio va en el core 0, con la pila Bluetooth y el WiFi.
- **DMA del I2S** para la captura (buffers de 5 ms).

Pendiente (hace falta la placa o ver la API):
- **ASRC por hardware** (`espressif/esp_asrc` ~1.0.x, modo `ESP_ASRC_PERF_TYPE_AUTO`, hardware + software en el S31): para pasar de 48 kHz a 24/16 kHz si el JBL lo pide. Con el hardware cuesta ~3 % de CPU a 48→24 kHz mono frente a ~5 % en software (datos de Espressif en otro chip). No usar `esp_asrc` 1.1.0 en el S31 sin comprobarlo: hay avisos de cuelgues en sus rutinas ensambladas. Los buffers en PSRAM deben respetar la alineación (`esp_asrc_get_buffer_alignment()`).
- **Sincronización del I2S con el reloj Bluetooth** (hardware del S31): evita la deriva entre la captura y el ISO. Falta ver la API en el IDF 6.1.
- El cifrado del BIG (si se activa) lo hace el controlador, con el AES por hardware.

## 4. Pruebas con el JBL Flip 7
1. Stream sin cifrar, 48 kHz / 10 ms / 100 octetos, con los datos de Harman por defecto, y el Flip 7 en modo receptor.
2. Si no aparece: probar otro `AB_AURACAST_JBL_TAG`, y después 24 kHz (hace falta el ASRC).
3. Anotar aquí qué combinación funciona.

## 5. Salida USB (Fase 5)
La placa actúa como **host USB** y controla/alimenta el Flip 7 por su USB-C: es justo para lo que está cableado el USB-A de la placa (OTG de alta velocidad como host). Pendiente: clase de audio USB en modo host (UAC) y ver qué formatos acepta el Flip 7 por USB. El USB-C "Serial/JTAG" de la placa es solo consola.
