cmake_minimum_required(VERSION 3.20)
project(nyausb_atmega32u4_conformance C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

add_executable(nyausb_atmega32u4_conformance
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
    "${NYAUSB_ROOT}/port/controller/avr_usb/nyausb_avr_usb.c"
    "${NYAUSB_ROOT}/port/soc/atmega32u4/nyausb_backend_atmega32u4.c"
)

target_include_directories(nyausb_atmega32u4_conformance PRIVATE
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/tests/conformance"
    "${NYAUSB_ROOT}/port/controller/avr_usb"
    "${NYAUSB_ROOT}/port/soc/atmega32u4"
)

target_compile_definitions(nyausb_atmega32u4_conformance PRIVATE
    F_CPU=16000000UL
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=3
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=64
)

target_compile_options(nyausb_atmega32u4_conformance PRIVATE
    -mmcu=atmega32u4
    -Os -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
    -Wno-unused-parameter
)

target_link_options(nyausb_atmega32u4_conformance PRIVATE
    -mmcu=atmega32u4
    -Wl,--gc-sections
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_atmega32u4_conformance.map
)

add_custom_command(TARGET nyausb_atmega32u4_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O ihex
            $<TARGET_FILE:nyausb_atmega32u4_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_atmega32u4_conformance.hex
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_atmega32u4_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_atmega32u4_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_atmega32u4_conformance>
)
