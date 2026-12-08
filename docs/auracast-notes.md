# Auracast: estado y lo que queda por hacer en la placa

Estado: `out_auracast.c` codifica LC3 y ya está conectado a la pila LE Audio del ESP-IDF 6.1 (BAP Broadcast Source sobre NimBLE): anuncio extendido con los datos de Harman, anuncio periódico con el BASE de la pila, BIG con un BIS por perfil y envío de cada SDU. **Escrito contra los headers del IDF v6.1.1 pero sin compilar ni probar en la placa** (ver sección 2).

## 1. Lo que necesita el JBL para ver el stream
Los receptores JBL en modo Auracast (botón Auracast pulsado sin estar reproduciendo) solo se unen a broadcasts cuyo anuncio incluye **datos de fabricante de Harman**:
- Company ID **87 (0x0057)**; payload = **16 bytes a cero + `DF FD`** (en el anuncio van como `FF 57 00 00… DF FD`). Dos fuentes independientes lo usan igual: la herramienta Auracast de Bumble (Google) y una demo de Collabora con BlueZ.
- Probado por ellos con un **JBL Go 4**, no con el Flip 7. Bumble avisa de que el final `DFFD` podría variar según el modelo. Por eso el valor es configurable (`AB_AURACAST_JBL_*` en Kconfig) y hay que probarlo con el Flip 7 real.
- Sin ese dato el JBL ignora el broadcast en silencio, y JBL solo anuncia compatibilidad con "altavoces JBL con Auracast".
- También usan el *Public Broadcast Announcement* (0x1856, calidad alta 0x04 para 48 kHz) y la apariencia "Broadcasting Device" (0x0885).
- El Flip 7 (firmware 0.7.2.0 o posterior, app JBL One) permite cambiar el nombre y poner contraseña del Auracast propio del altavoz; para recibir el nuestro hay que ponerlo en modo receptor con el botón Auracast.
- Código: `main/auracast_adv.c` (comprobado en PC: `test/host/run.sh`).

## 2. Pila BLE (ESP-IDF v6.1, S31)
Implementado en `main/ble_host.c` (arranque de NimBLE + anuncio extendido/periódico) y `main/out_auracast.c` (BAP). Se ha seguido el ejemplo oficial `examples/bluetooth/esp_ble_audio/bap/broadcast_source` (hay una variante `sdkconfig.defaults.esp32s31`).
- Orden de arranque (como el ejemplo): controlador + host NimBLE → `esp_ble_audio_common_init` → crear un `broadcast_source` por BIG (`out_auracast_start`) → `esp_ble_audio_common_start` → por BIG: anuncio extendido + periódico, `broadcast_adv_add`, `broadcast_source_start` (`out_auracast_go`).
- Un BIG = un broadcast source con un subgrupo y un BIS mono, tramas sin enmarcar, empaquetado secuencial. La configuración LC3 y el QoS (PHY, RTN, latencia máx., presentation delay) salen del `big_profile_t`; los metadatos llevan contexto Media+Unspecified (0x0005, como el Flip 7), idioma y nombre del programa.
- El anuncio extendido sigue saliendo de `auracast_adv.c` (con los datos de Harman); el BASE del anuncio periódico lo genera la pila y se compara en el log con el de `auracast_build_base`.
- **NimBLE admite como máximo 2 BIG** (`CONFIG_BT_NIMBLE_ISO_BIG`). `big_manager` ignora los perfiles que sobren.
- Los SDU se envían desde la tarea del codificador (core 1) con `esp_ble_audio_bap_stream_send`; el ritmo lo marca el anillo de captura. No hay aún sincronía con el reloj Bluetooth: el log mostrará SDU descartados ("dropped") de vez en cuando. El ejemplo del IDF lo resuelve con `CONFIG_EXAMPLE_AUDIO_TX_TIMESTAMP` + `esp_ble_audio_bap_stream_get_tx_sync()`: siguiente paso.
- `tx_power_dbm` del perfil solo se aplica al anuncio, no a los paquetes del BIS.
- QoS de los presets (RTN, latencia, PD) sin validar: si el controlador rechaza el BIG, subir RTN/PD (el set BAP 48_1_1 estándar usa RTN 4, 15 ms, PD 40 ms).
- Sin comprobar: que el S31 acepte los dos BIG a la vez, y que el JBL se una con un BIS sin asignación de canal (mono); si no, añadir `FRONT_LEFT|FRONT_RIGHT` en `build_codec_cfg`.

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

### Prueba SQ 24 kHz (`AB_AURACAST_QUALITY`)
Por defecto el broadcast sale ahora en **calidad estándar 24 kHz** (10 ms, 60 octetos, 48 kbps, BAP 24_2): el PBA pasa solo a `0x02` (SQ) y el BASE a 24 kHz; la captura va también a 24 kHz (no hay remuestreo). El BIS lleva **Audio Channel Allocation = front left** (`0x00000001`, como el BIS 1 del Flip 7). Se vuelve a 48 kHz con `AB_AURACAST_QUALITY_HQ_48` (borrar `sdkconfig`; los perfiles guardados en NVS tienen prioridad).
**No se han quitado** los datos de fabricante de Harman (`0x0057` / `0xFDDF`): varias fuentes y la captura del Flip 7 indican que el JBL ignora el broadcast sin ellos. Si el 24 kHz no cambia nada, probar con `AB_AURACAST_JBL_MFG_HEX` / `AB_AURACAST_PER_EXTRA_AD_HEX` vacíos como experimento aparte. El anuncio extendido ocupa unos 50 bytes, lejos del límite, así que no hay encadenamiento AUX_ADV_IND por tamaño.

### Captura del Flip 7 en modo fuente (escáner) y qué copiamos
- Igual que nosotros: datos Harman (`57 00` + 16 ceros + `DF FD`), PBA 0x04, apariencia 0x0885, nombre de broadcast, PHY 1M/2M, periódico 100 ms, LC3 48 kHz / 10 ms / 100 octetos.
- Copiado: presentation delay **80 ms**, **Codec Frame Blocks per SDU = 1** (`02 05 01`), contexto **0x0005**, **Complete Local Name** (0x09), Broadcast ID fijo **0x112233** (`AB_AURACAST_BROADCAST_ID`, 0 = derivar de la MAC) y tramas de **10 ms** también en el preset de baja latencia.
- Pendiente / distinto: el Flip 7 emite **2 BIS** (BIS 1 front left `0x00000001`, BIS 2 front right `0x00000002`) y nosotros 1 BIS mono; tras el BASE lleva además un AD de 7 bytes (`06 ff df fd 02 02 03`), que ya se copia (`AB_AURACAST_PER_EXTRA_AD_HEX`); los parámetros del BIG (PHY del BIS, RTN, latencia) no salen en el BASE, harían falta el BIGInfo.

## 5. Salida USB (Fase 5)
La placa actúa como **host USB** y controla/alimenta el Flip 7 por su USB-C: es justo para lo que está cableado el USB-A de la placa (OTG de alta velocidad como host). Pendiente: clase de audio USB en modo host (UAC) y ver qué formatos acepta el Flip 7 por USB. El USB-C "Serial/JTAG" de la placa es solo consola.
