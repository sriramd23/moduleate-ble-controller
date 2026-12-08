# Shared ADS1115 core is linked in place from driver/ (never copied).
set(repo_root "${CMAKE_CURRENT_LIST_DIR}/../../../..")

idf_component_register(
    SRCS "main.c"
         "joystick_i2c_adapter.c"
         "joystick_acquisition.c"
         "${repo_root}/driver/core/ads1115.c"
    INCLUDE_DIRS "." "${repo_root}/driver/include"
    REQUIRES esp_driver_i2c esp_driver_gpio esp_timer freertos esp_common log)
