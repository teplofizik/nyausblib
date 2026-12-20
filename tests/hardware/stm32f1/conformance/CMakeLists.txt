cmake_minimum_required(VERSION 3.20)
project(nyausb_stm32f1_conformance C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(STM32F1_CUBE_DIR "" CACHE PATH
    "Path to a project containing CMSIS/ST/STM32F10x (core103/source)")
if(NOT EXISTS "${STM32F1_CUBE_DIR}/CMSIS/ST/STM32F10x/Include/stm32f10x.h")
    message(FATAL_ERROR
        "Set -DSTM32F1_CUBE_DIR=<path with CMSIS/ST/STM32F10x/Include/stm32f10x.h>")
endif()

set(STM32F1_CMSIS_COMPAT_DIR "" CACHE PATH
    "Optional directory with GCC cmsis_gcc.h for CMSIS core headers")
if(NOT STM32F1_CMSIS_COMPAT_DIR)
    get_filename_component(_f1_compat
        "${STM32F1_CUBE_DIR}/../../base/source/FreeRTOS/CMSIS_RTOS" ABSOLUTE)
    if(EXISTS "${_f1_compat}/cmsis_gcc.h")
        set(STM32F1_CMSIS_COMPAT_DIR "${_f1_compat}")
    endif()
endif()

set(F1_CMSIS_DIR "${STM32F1_CUBE_DIR}/CMSIS/ST/STM32F10x")
set(F1_SRC_DIR "${F1_CMSIS_DIR}/Source")
set(CPU_FLAGS -mcpu=cortex-m3 -mthumb)

add_executable(nyausb_stm32f1_conformance
    "${F1_SRC_DIR}/GCC/startup_stm32f10x_md.s"
    "${F1_SRC_DIR}/system_stm32f10x.c"
    src/main.c
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs/nyausb_stm32_usb_fs.c"
    "${NYAUSB_ROOT}/port/soc/stm32f1/nyausb_backend_stm32f1.c"
    "${NYAUSB_ROOT}/tests/conformance/conformance_device.c"
)

target_include_directories(nyausb_stm32f1_conformance PRIVATE
    ${STM32F1_CMSIS_COMPAT_DIR}
    "${STM32F1_CUBE_DIR}/CMSIS"
    "${F1_CMSIS_DIR}/Include"
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/stm32_usb_fs"
    "${NYAUSB_ROOT}/port/soc/stm32f1"
    "${NYAUSB_ROOT}/tests/conformance"
)

target_compile_definitions(nyausb_stm32f1_conformance PRIVATE
    STM32F10X_MD
    NYAUSB_MAX_FUNCTIONS=1
    NYAUSB_MAX_INTERFACES=1
    NYAUSB_MAX_ENDPOINTS=4
    NYAUSB_MAX_STRINGS=4
    NYAUSB_CONFIG_DESC_MAX=128
)

target_compile_options(nyausb_stm32f1_conformance PRIVATE
    ${CPU_FLAGS}
    -O2 -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_stm32f1_conformance PRIVATE
    ${CPU_FLAGS}
    -T${CMAKE_CURRENT_LIST_DIR}/STM32F103C8_FLASH.ld
    -Wl,--gc-sections
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32f1_conformance.map
)

add_custom_command(TARGET nyausb_stm32f1_conformance POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_stm32f1_conformance>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32f1_conformance.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_stm32f1_conformance>
)
