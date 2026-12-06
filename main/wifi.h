#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
esp_err_t net_start(void);
bool net_wait_ip(uint32_t timeout_ms);
