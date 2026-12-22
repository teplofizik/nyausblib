cmake_minimum_required(VERSION 3.20)
project(nyausb_k1986be92fi_conformance C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(MDR32_CUBE_DIR "" CACHE PATH
    "Path to K1986BE92FI USB examples 'common' directory (Drivers, Startup)")
set(_mdr_drv "${MDR32_CUBE_DIR}/Drivers")
set(_mdr_startup "${MDR32_CUBE_DIR}/Startup/startup_gcc_MDR32F9Q2I.s")
if(NOT EXISTS "${_mdr_drv}/SPL/inc/MDR32FxQI_usb.h" OR
   NOT EXISTS "${_mdr_startup}")
    message(FATAL_ERROR
        "Set -DMDR32_CUBE_DIR=<path to common directory with Drivers and Startup>")
endif()

set(CPU_FLAGS -mcpu=cortex-m3 -mthumb -mfloat-abi=soft)

add_executable(nyausb_k1986be92fi_conformance
    "${_mdr_startup}"
    "${_mdr_drv}/CMSIS/DeviceSupport/startup/system_K1986VE9xI.c"
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/milandr_usb/nyausb_milandr_usb.c"
    "${NYAUSB_ROOT}/port/soc/k1986be92fi/nyausb_backend_k1986be92fi.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
)

target_include_directories(nyausb_k1986be92fi_conformance PRIVATE
    "${_mdr_drv}/CMSIS/CoreSupport"
    "${_mdr_drv}/CMSIS/DeviceSupport/inc"
    "${_mdr_drv}/CMSIS/DeviceSupport/startup"
    "${_mdr_drv}/SPL/inc"
    "${_mdr_drv}/SPL"
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/milandr_usb"
    "${NYAUSB_ROOT}/port/soc/k1986be92fi"
    "${NYAUSB_ROOT}/tests/conformance"
)

target_compile_definitions(nyausb_k1986be92fi_conformance PRIVATE
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=4
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=128
)

target_compile_options(nyausb_k1986be92fi_conformance PRIVATE
    ${CPU_FLAGS}
    -O2 -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_k1986be92fi_conformance PRIVATE
    ${CPU_FLAGS}
    -T${CMAKE_CURRENT_LIST_DIR}/MDR32F9Q2I.ld
    -Wl,--gc-sections
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_k1986be92fi_conformance.map
)

add_custom_command(TARGET nyausb_k1986be92fi_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_k1986be92fi_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_k1986be92fi_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_k1986be92fi_conformance>
)
