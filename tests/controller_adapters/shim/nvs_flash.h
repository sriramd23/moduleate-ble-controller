/* FAKE SDK SHIM (native tests). */
#ifndef FAKE_NVS_FLASH_H
#define FAKE_NVS_FLASH_H
#include "nvs.h"
esp_err_t nvs_flash_init(void);
esp_err_t nvs_flash_erase(void); /* counted; the adapter must never call it */
#endif
