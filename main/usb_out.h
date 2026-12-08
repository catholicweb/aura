#pragma once
#include "esp_err.h"

// USB audio output: the board's USB-A (OTG HS) works as a USB host and plays the audio on a
// USB Audio Class 1.0 speaker, e.g. the USB-C port of a JBL Flip 7.
//
// Source: the 440 Hz test tone if CONFIG_AB_USB_PREFER_TONE and it exists, else the first
// registered audio source. Never fatal: main() only logs the result.
esp_err_t usb_out_start(void);
