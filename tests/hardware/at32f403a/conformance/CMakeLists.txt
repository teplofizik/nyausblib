cmake_minimum_required(VERSION 3.20)
project(nyausb_at32f403a_conformance C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(AT32_CUBE_DIR "" CACHE PATH
    "Path to AT32F403A_407_Firmware_Library (libraries/cmsis, libraries/drivers)")
set(_at32_cmsis "${AT32_CUBE_DIR}/libraries/cmsis/cm4")
set(_at32_dev "${_at32_cmsis}/device_support")
if(NOT EXISTS "${_at32_dev}/at32f403a_407.h")
    message(FATAL_ERROR
        "Set -DAT32_CUBE_DIR=<AT32F403A_407_Firmware_Library root>")
endif()

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb)

add_executable(nyausb_at32f403a_conformance
    "${_at32_dev}/startup/gcc/startup_at32f403a_407.s"
    "${_at32_dev}/system_at32f403a_407.c"
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.c"
    "${NYAUSB_ROOT}/port/soc/at32f403a/nyausb_backend_at32f403a.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
)

target_include_directories(nyausb_at32f403a_conformance PRIVATE
    "${_at32_cmsis}/core_support"
    "${_at32_dev}"
    "${AT32_CUBE_DIR}/libraries/drivers/inc"
    "${CMAKE_CURRENT_LIST_DIR}/../inc"

    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs"
    "${NYAUSB_ROOT}/port/soc/at32f403a"
    "${NYAUSB_ROOT}/tests/conformance"
)

target_compile_definitions(nyausb_at32f403a_conformance PRIVATE
    AT32F403ACGU7
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=4
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=128
)

target_compile_options(nyausb_at32f403a_conformance PRIVATE
    ${CPU_FLAGS}
    -O2 -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_at32f403a_conformance PRIVATE
    ${CPU_FLAGS}
    -T${CMAKE_CURRENT_LIST_DIR}/AT32F403A_FLASH.ld
    -Wl,--gc-sections
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_at32f403a_conformance.map
)

add_custom_command(TARGET nyausb_at32f403a_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_at32f403a_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_at32f403a_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_at32f403a_conformance>
)


