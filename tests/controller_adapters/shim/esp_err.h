/* FAKE SDK SHIM for native tests only. Not ESP-IDF; values mirror the
 * documented codes where named. Behaviour here is never hardware evidence. */
#ifndef FAKE_ESP_ERR_H
#define FAKE_ESP_ERR_H
#include <stdint.h>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#endif
