/* Native test shim: subset of ESP-IDF v5.5.5 esp_err.h codes used by the
 * adapter. Values mirror upstream esp_err.h; test-only, not SDK evidence. */
#ifndef SHIM_ESP_ERR_H
#define SHIM_ESP_ERR_H
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_TIMEOUT 0x107
#endif
