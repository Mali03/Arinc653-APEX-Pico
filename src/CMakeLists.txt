# Generated Cmake Pico project file

cmake_minimum_required(VERSION 3.13)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Initialise pico_sdk from installed location
# (note this can come from environment, CMake cache etc)

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================
set(PICO_BOARD pico2 CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(src C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

add_subdirectory(lib/no-OS-FatFS-SD-SPI-RPi-Pico/FatFs_SPI build_fatfs)

# FreeRTOS (Raspberry Pi fork, RP2350_ARM_NTZ portu)
set(FREERTOS_KERNEL_PATH ${CMAKE_CURRENT_LIST_DIR}/lib/FreeRTOS-Kernel)
set(FREERTOS_CONFIG_FILE_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}/config)
include(${FREERTOS_KERNEL_PATH}/portable/ThirdParty/GCC/RP2350_ARM_NTZ/FreeRTOS_Kernel_import.cmake)

# Add executable. Default name is the project name, version 0.1

set(APP_SOURCES
    main.c
    drivers/mpu6050.c
    drivers/uart_log.c
    drivers/sd_log.c
)

add_executable(src ${APP_SOURCES})

# NFR-K-03: kendi kaynaklarimiz uyarisiz derlenmeli (SDK ve kutuphaneler haric)
set_source_files_properties(${APP_SOURCES} PROPERTIES
    COMPILE_OPTIONS "-Wall;-Wextra;-Werror")

target_link_libraries(src
    FatFs_SPI
    FreeRTOS-Kernel-Static
)

pico_set_program_name(src "src")
pico_set_program_version(src "0.1")

target_include_directories(src PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
)

target_link_libraries(src
    pico_stdlib
    hardware_i2c
)

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(src 1)
pico_enable_stdio_usb(src 0)

# Add the standard library to the build
target_link_libraries(src
        pico_stdlib)

# Add the standard include files to the build
target_include_directories(src PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
)

# Add any user requested libraries
target_link_libraries(src 
        hardware_spi
        hardware_i2c
        hardware_timer
        hardware_watchdog
        )

pico_add_extra_outputs(src)

