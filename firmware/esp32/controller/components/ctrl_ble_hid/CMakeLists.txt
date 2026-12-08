idf_component_register(SRCS "ctrl_ble_core.c" "ctrl_ble_hid.c"
                       INCLUDE_DIRS "include"
                       REQUIRES controller_logic bt freertos)
# Inert app does not call adapters; nevertheless resolve their SDK symbols.
target_link_libraries(${COMPONENT_LIB} INTERFACE
    "-Wl,-u,ctrl_ble_hid_validate_config"
    "-Wl,-u,ctrl_ble_hid_init" "-Wl,-u,ctrl_ble_hid_poll"
    "-Wl,-u,ctrl_ble_hid_begin_pairing" "-Wl,-u,ctrl_ble_hid_end_session"
    "-Wl,-u,ctrl_ble_hid_clear_oldest_bond" "-Wl,-u,ctrl_ble_hid_send")
