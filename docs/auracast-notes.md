# Auracast: estado y lo que queda por hacer en la placa

Estado: `out_auracast.c` codifica LC3 y mide tiempos, pero la parte BLE (`backend_start` / `backend_send`) sigue vacía. Ya sabemos con qué hay que rellenarla (ver abajo).

## 1. Stack BLE: lo que dice la documentación de Espressif (ESP-IDF v6.1, S31)
- El S31 tiene LE Audio: ESP-IDF v6.1 incluye **ESP-BLE-ISO** (CIS/BIS) y **ESP-BLE-AUDIO** (`components/bt/esp_ble_audio`), con BAP *Broadcast Source* (Auracast) y *Public Broadcast Profile* (PBP). Ojo: parte de la lógica de perfiles viene como librería precompilada por chip.
- El trabajo es leer los ejemplos de LE Audio del propio IDF (`examples/bluetooth/`, buscar `broadcast`/`auracast`) y portar `backend_start()` / `backend_send()` a esa API: anuncio extendido + periódico con BASE, BIG con un BIS, envío de cada SDU.
- Pendiente de comprobar con el IDF delante: cuántos BIG/BIS simultáneos admite y si hay API para fijar RTN, latencia máxima, PHY y presentation delay (`big_profile_t` los tiene todos).

## 2. Encoder LC3
- La documentación cita `esp_audio_codec` con LC3 (componente de Espressif). Primera opción: añadir un backend `esp_audio_codec` en `lc3_enc.c` en lugar de portar liblc3. Falta ver su API.
- El S31 tiene ASRC por hardware (conversión de frecuencia de muestreo con muy poca CPU): sirve para pasar de 48 kHz a 24/16 kHz si el JBL lo necesita.
- Medir en el log `encode avg/max us` frente al presupuesto por frame.

## 3. Qué debe anunciarse para que el JBL lo vea (a confirmar contra la spec PBP y con la placa)
Según lo que recuerdo del Public Broadcast Profile (verificar en la especificación oficial):
- Anuncio extendido con *Broadcast Audio Announcement* (UUID 0x1852, Broadcast_ID de 3 bytes) y *Public Broadcast Announcement* (UUID 0x1856, con flags de cifrado y calidad estándar/alta).
- *Broadcast Name* en el anuncio.
- Periodic advertising con el BASE (UUID 0x1851): códec LC3, frecuencia, duración de frame, octetos, idioma y metadatos (p. ej. Program_Info).
- Calidad "estándar" del PBP suele ir con 16/24 kHz y "alta" con 48 kHz: si el JBL no ve el stream a 48 kHz, probar 24 kHz primero.

## 4. Pruebas con el JBL Flip 7
1. Stream sin cifrar, 48 kHz / 10 ms / 100 octetos.
2. Si no aparece: 24 kHz, y comprobar el nombre y los flags del anuncio.
3. Anotar aquí qué combinación funciona (nombre, idioma, metadatos, calidad).

## 5. Salida USB: ojo con la placa (Fase 5)
- El puerto USB-C "USB Serial/JTAG" es de función fija (consola/JTAG): no sirve para hacerse pasar por tarjeta de sonido.
- El puerto USB-A va al USB OTG de alta velocidad, pero cableado como **host** (con un interruptor de 5 V). Para que la placa actúe como dispositivo UAC hace falta un cable A-A sin línea de 5 V (o similar), y hay que revisarlo con el esquemático. Decidir antes de empezar la Fase 5.
