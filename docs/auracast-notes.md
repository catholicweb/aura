# Auracast: lo que hay que averiguar con la placa

Estado: `out_auracast.c` codifica LC3 y mide tiempos, pero la parte BLE (`backend_start` / `backend_send`) está vacía a propósito: depende de la API de LE Audio del S31 en ESP-IDF 6.1, que no se ha podido ver sin compilar.

## 1. Stack BLE del S31 (primer paso con la placa)
- ¿Hay soporte de ISO broadcast (BIG) en el controlador del S31? ¿NimBLE o Bluedroid? ¿Cuántos BIG/BIS simultáneos admite?
- Mirar en el IDF: `examples/bluetooth/` (buscar `iso`, `le_audio`, `auracast`, `broadcast`) y `components/bt`.
- Rellenar `backend_start()` y `backend_send()`.

## 2. Encoder LC3
- Buscar `esp_audio_codec` / ESP-ADF con LC3. Si no hay, usar liblc3 (Apache-2.0) como componente y poner `AB_LC3_BACKEND = liblc3` en `sdkconfig.local`.
- Medir en el log `encode avg/max us` frente al presupuesto por frame (10000 µs para 10 ms).

## 3. Qué debe anunciarse para que el JBL lo vea (a confirmar contra la spec PBP y con la placa)
Según lo que recuerdo del Public Broadcast Profile (verificar en la especificación oficial):
- Anuncio extendido con *Broadcast Audio Announcement* (UUID 0x1852, Broadcast_ID de 3 bytes) y *Public Broadcast Announcement* (UUID 0x1856, con flags de cifrado y calidad estándar/alta).
- *Broadcast Name* en el anuncio.
- Periodic advertising con el BASE (UUID 0x1851): códec LC3, frecuencia, duración de frame, octetos, idioma y metadatos (p. ej. Program_Info).
- Calidad "estándar" del PBP suele ir con 16/24 kHz y "alta" con 48 kHz: si el JBL no ve el stream a 48 kHz, probar 24 kHz primero (habrá que añadir remuestreo, hoy la fuente y el BIG deben coincidir).

## 4. Pruebas con el JBL Flip 7
1. Stream sin cifrar, 48 kHz / 10 ms / 100 octetos (valor por defecto provisional).
2. Si no aparece: 24 kHz, y comprobar el nombre y los flags del anuncio.
3. Anotar aquí qué combinación funciona (nombre, idioma, metadatos, calidad).
4. Fijar la versión de ESP-IDF cuando funcione (LE Audio sigue en preview).
