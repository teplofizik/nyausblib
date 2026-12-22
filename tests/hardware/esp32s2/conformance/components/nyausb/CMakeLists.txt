set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

idf_component_register(
    SRCS
        "${NYAUSB_ROOT}/src/core/control.c"
        "${NYAUSB_ROOT}/src/core/descriptor.c"
        "${NYAUSB_ROOT}/src/core/device.c"
        "${NYAUSB_ROOT}/src/core/endpoint.c"
        "${NYAUSB_ROOT}/src/core/rom.c"
        "${NYAUSB_ROOT}/src/functions/cdc_acm/cdc_acm.c"
        "${NYAUSB_ROOT}/port/controller/dwc2/nyausb_dwc2.c"
        "${NYAUSB_ROOT}/port/soc/esp32s2/nyausb_backend_esp32s2.c"
        "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
    INCLUDE_DIRS
        "${NYAUSB_ROOT}/include"
        "${NYAUSB_ROOT}/port/controller/dwc2"
        "${NYAUSB_ROOT}/port/soc/esp32s2"
        "${NYAUSB_ROOT}/tests/conformance"
    REQUIRES
        usb
        esp_hw_support
        log
        freertos
        soc
)
