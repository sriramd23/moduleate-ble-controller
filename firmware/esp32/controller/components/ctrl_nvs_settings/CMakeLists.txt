idf_component_register(SRCS "ctrl_nvs_settings.c"
                       INCLUDE_DIRS "include"
                       REQUIRES nvs_flash controller_logic)
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,-u,ctrl_nvs_settings_init" "-Wl,-u,ctrl_nvs_settings_load"
    "-Wl,-u,ctrl_nvs_settings_save")
