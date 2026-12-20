cmake_minimum_required(VERSION 3.24)
project(nyausb_wch32v307_conformance C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(WCH32_SDK_ZIP "" CACHE FILEPATH
    "Path to CH32V307VCT.zip from the MounRiver CH32V307 SDK")
set(WCH32_SDK_DIR "" CACHE PATH
    "Extracted CH32V307 SDK template directory (with Core/, Peripheral/, Startup/, User/)")

if(WCH32_SDK_DIR STREQUAL "")
    if(WCH32_SDK_ZIP STREQUAL "")
        set(_wch_zip
            "C:/MounRiver/MounRiver_Studio3/resources/app/resources/win32/components/WCH/SDK/default/RISC-V/CH32V307/NoneOS/CH32V307VCT.zip")
        if(EXISTS "${_wch_zip}")
            set(WCH32_SDK_ZIP "${_wch_zip}")
        endif()
    endif()
    if(WCH32_SDK_ZIP STREQUAL "")
        message(FATAL_ERROR
            "Set -DWCH32_SDK_ZIP=<CH32V307VCT.zip> or -DWCH32_SDK_DIR=<extracted SDK>")
    endif()
    set(WCH32_SDK_DIR "${CMAKE_BINARY_DIR}/wch32v307_sdk")
    file(ARCHIVE_EXTRACT INPUT "${WCH32_SDK_ZIP}"
         DESTINATION "${WCH32_SDK_DIR}")
endif()

if(NOT EXISTS "${WCH32_SDK_DIR}/Peripheral/inc/ch32v30x.h" OR
   NOT EXISTS "${WCH32_SDK_DIR}/Startup/startup_ch32v30x_D8C.S")
    message(FATAL_ERROR "Invalid WCH32_SDK_DIR: ${WCH32_SDK_DIR}")
endif()

set(CPU_FLAGS -march=rv32imac -mabi=ilp32 -msmall-data-limit=8 -mno-save-restore)

add_executable(nyausb_wch32v307_conformance
    "${WCH32_SDK_DIR}/Startup/startup_ch32v30x_D8C.S"
    "${WCH32_SDK_DIR}/User/system_ch32v30x.c"
    "${WCH32_SDK_DIR}/Core/core_riscv.c"
    "${WCH32_SDK_DIR}/Peripheral/src/ch32v30x_rcc.c"
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/wch_usbfs/nyausb_wch_usbfs.c"
    "${NYAUSB_ROOT}/port/soc/wch32v307/nyausb_backend_wch32v307.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
)

target_include_directories(nyausb_wch32v307_conformance PRIVATE
    "${WCH32_SDK_DIR}/User"
    "${WCH32_SDK_DIR}/Core"
    "${WCH32_SDK_DIR}/Debug"
    "${WCH32_SDK_DIR}/Peripheral/inc"
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/wch_usbfs"
    "${NYAUSB_ROOT}/port/soc/wch32v307"
    "${NYAUSB_ROOT}/tests/conformance"
)

target_compile_definitions(nyausb_wch32v307_conformance PRIVATE
    CH32V30x_D8C
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=4
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=128
)

target_compile_options(nyausb_wch32v307_conformance PRIVATE
    ${CPU_FLAGS}
    -Os -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_wch32v307_conformance PRIVATE
    ${CPU_FLAGS}
    -T${WCH32_SDK_DIR}/Ld/Link.ld
    -nostartfiles
    -Wl,--gc-sections
    --specs=nano.specs
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_wch32v307_conformance.map
)

add_custom_command(TARGET nyausb_wch32v307_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_wch32v307_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_wch32v307_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_wch32v307_conformance>
)
