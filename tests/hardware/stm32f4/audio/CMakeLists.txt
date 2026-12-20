cmake_minimum_required(VERSION 3.20)
project(nyausb_stm32f4_audio C ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

set(NYAUSB_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")
get_filename_component(NYAUSB_ROOT "${NYAUSB_ROOT}" ABSOLUTE)

set(STM32F4_CUBE_DIR "" CACHE PATH
    "Path to the stm32f411-usb-audio reference project (contains drivers/)")
if(NOT EXISTS "${STM32F4_CUBE_DIR}/drivers/STM32F4xx_HAL_Driver")
    message(FATAL_ERROR
        "Set -DSTM32F4_CUBE_DIR=<path to stm32f411-usb-audio> (needs drivers/)")
endif()

set(HAL_DIR "${STM32F4_CUBE_DIR}/drivers/STM32F4xx_HAL_Driver")
set(CMSIS_DIR "${STM32F4_CUBE_DIR}/drivers/CMSIS")

set(CPU_FLAGS -mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=softfp)

set(HAL_SOURCES
    "${HAL_DIR}/Src/stm32f4xx_hal.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_cortex.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_rcc.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_rcc_ex.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_flash.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_flash_ex.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_flash_ramfunc.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_gpio.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_pwr.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_pwr_ex.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_dma.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_dma_ex.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_i2s.c"
    "${HAL_DIR}/Src/stm32f4xx_hal_i2s_ex.c"
)

add_executable(nyausb_stm32f4_audio
    startup_stm32f411ceux.s
    src/main.c
    src/system_stm32f4xx.c
    ${HAL_SOURCES}
    "${NYAUSB_ROOT}/src/core/control.c"
    "${NYAUSB_ROOT}/src/core/descriptor.c"
    "${NYAUSB_ROOT}/src/core/device.c"
    "${NYAUSB_ROOT}/src/core/endpoint.c"
    "${NYAUSB_ROOT}/src/core/rom.c"
    "${NYAUSB_ROOT}/port/controller/dwc2/nyausb_dwc2.c"
    "${NYAUSB_ROOT}/port/soc/stm32f4/nyausb_backend_stm32f4.c"
    "${NYAUSB_ROOT}/src/functions/audio/audio.c"
)

target_include_directories(nyausb_stm32f4_audio PRIVATE
    inc
    "${HAL_DIR}/Inc"
    "${HAL_DIR}/Inc/Legacy"
    "${CMSIS_DIR}/Device/ST/STM32F4xx/Include"
    "${CMSIS_DIR}/Include"
    "${NYAUSB_ROOT}/include"
    "${NYAUSB_ROOT}/port/controller/dwc2"
    "${NYAUSB_ROOT}/port/soc/stm32f4"
)

target_compile_definitions(nyausb_stm32f4_audio PRIVATE
    USE_HAL_DRIVER
    STM32F411xE
)

target_compile_options(nyausb_stm32f4_audio PRIVATE
    ${CPU_FLAGS}
    -O2 -g3 -ffunction-sections -fdata-sections
    -Wall -Wextra -Wno-unused-parameter
)

target_link_options(nyausb_stm32f4_audio PRIVATE
    ${CPU_FLAGS}
    -T${CMAKE_CURRENT_LIST_DIR}/STM32F411CEUX_FLASH.ld
    -Wl,--gc-sections
    --specs=nosys.specs
    -Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32f4_audio.map
)

add_custom_command(TARGET nyausb_stm32f4_audio POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary
            $<TARGET_FILE:nyausb_stm32f4_audio>
            ${CMAKE_CURRENT_BINARY_DIR}/nyausb_stm32f4_audio.bin
    COMMAND ${CMAKE_SIZE} $<TARGET_FILE:nyausb_stm32f4_audio>
)
