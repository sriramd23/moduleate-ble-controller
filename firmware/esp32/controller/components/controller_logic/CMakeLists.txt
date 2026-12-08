# References the accepted portable sources in firmware/common/controller_logic
# by path. They are not copied or modified here.
get_filename_component(CTRL_COMMON_DIR
    "${CMAKE_CURRENT_LIST_DIR}/../../../../common/controller_logic" ABSOLUTE)
if(NOT EXISTS "${CTRL_COMMON_DIR}/controller_owner.c")
    message(FATAL_ERROR "controller_logic: portable sources not found at ${CTRL_COMMON_DIR}")
endif()

idf_component_register(SRCS "${CTRL_COMMON_DIR}/controller_axes.c"
                            "${CTRL_COMMON_DIR}/controller_motion.c"
                            "${CTRL_COMMON_DIR}/controller_button.c"
                            "${CTRL_COMMON_DIR}/controller_encoder.c"
                            "${CTRL_COMMON_DIR}/controller_settings.c"
                            "${CTRL_COMMON_DIR}/controller_report.c"
                            "${CTRL_COMMON_DIR}/controller_owner.c"
                       INCLUDE_DIRS "${CTRL_COMMON_DIR}")
