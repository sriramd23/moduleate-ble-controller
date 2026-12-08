# Explicit, minimal dependencies. Listing PRIV_REQUIRES stops "main" from
# depending on every component; in particular esp_wifi, bt, esp_adc, driver /
# esp_driver_* (GPIO, I2C), nvs_flash and esp_psram are not required here.
idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES log freertos esp_common)
