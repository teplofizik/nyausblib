cmake_minimum_required(VERSION 3.20)
project(nyausb_stm32wb55_conformance C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(STM32WB_CUBE_DIR "" CACHE PATH
    "Path to cmsis_device_wb (Include, Source/Templates) or STM32CubeWB")
set(_wb_dev "")
foreach(_cand "${STM32WB_CUBE_DIR}/Include"
              "${STM32WB_CUBE_DIR}/Drivers/CMSIS/Device/ST/STM32WBxx/Include")
    if(EXISTS "${_cand}/stm32wb55xx.h")
        get_filename_component(_wb_dev "${_cand}" DIRECTORY)
    endif()
endforeach()
if(NOT _wb_dev)
    message(FATAL_ERROR
        "Set -DSTM32WB_CUBE_DIR=<cmsis_device_wb or STM32CubeWB root>")
endif()
set(_wb_src "${_wb_dev}/Source/Templates")
set(_wb_core "")
foreach(_cand "${_wb_dev}/CMSIS/Include"
              "${STM32WB_CUBE_DIR}/Drivers/CMSIS/Include"
              "${STM32WB_CUBE_DIR}/CMSIS/Include")
    if(EXISTS "${_cand}/core_cm4.h")
        set(_wb_core "${_cand}")
        break()
    endif()
endforeach()
if(NOT _wb_core)
    message(FATAL_ERROR "CMSIS Core headers (core_cm4.h) not found")
endif()

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb)

add_executable(nyausb_stm32wb55_conformance
    "${_wb_src}/gcc/startup_stm32wb55xx_cm4.s"
    "${_wb_src}/system_stm32wbxx.c"
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.c"
    "${NYAUSB_ROOT}/port/soc/stm32wb55/nyausb_backend_stm32wb55.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
)

target_include_directories(nyausb_stm32wb55_conformance PRIVATE
    "${_wb_core}"
    "${_wb_dev}/Include"
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs"
    "${NYAUSB_ROOT}/port/soc/stm32wb55"
    "${NYAUSB_ROOT}/tests/conformance"
)

target_compile_definitions(nyausb_stm32wb55_conformance PRIVATE
    STM32WB55xx
    CORE_CM4
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=4
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=128
)

target_compile_options(nyausb_stm32wb55_conformance PRIVATE
    ${CPU_FLAGS}
    -O2 -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_stm32wb55_conformance PRIVATE
    ${CPU_FLAGS}
    -T${CMAKE_CURRENT_LIST_DIR}/STM32WB55_FLASH.ld
    -Wl,--gc-sections
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32wb55_conformance.map
)

add_custom_command(TARGET nyausb_stm32wb55_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_stm32wb55_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32wb55_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_stm32wb55_conformance>
)
