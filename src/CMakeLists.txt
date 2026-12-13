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
    kernel/config.c
    kernel/safe_state.c
    kernel/sched.c
    kernel/hm.c
    kernel/console.c
    kernel/ports.c
    kernel/svc.c
    kernel/mpu.c
    kernel/inject.c
    apex/apex_inject.c
    kernel/klog.c
    apex/apex_stub.c
    partitions/apps.c
    partitions/p1_sensor.c
    partitions/p2_proc.c
    partitions/p3_comm.c
    partitions/p4_logger.c
    drivers/mpu6050.c
    drivers/uart_log.c
    drivers/uart_drv.c
    drivers/sd_log.c
)

# ---- Statik yapilandirma: derleme zamaninda dogrula, blob + CRC-32 uret (FR-4.1.5 - 4.1.10) ----
find_package(Python3 REQUIRED COMPONENTS Interpreter)
option(APEX_TEST_BUILD "Test derlemesi: hata enjeksiyonu (FR-4.7) acik" ON)
option(APEX_CORRUPT_CFG_TEST "Test: imaja yanlis CRC yaz (FR-4.1.12 guvenli durum)" OFF)
set(APEX_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
set(APEX_VALIDATOR_ARGS ${CMAKE_CURRENT_LIST_DIR}/config/system.json --out-dir ${APEX_GEN_DIR})
if (APEX_CORRUPT_CFG_TEST)
    list(APPEND APEX_VALIDATOR_ARGS --corrupt-crc)
endif()
add_custom_command(
    OUTPUT ${APEX_GEN_DIR}/config_gen.c ${APEX_GEN_DIR}/partitions_memory.ld ${APEX_GEN_DIR}/partitions_sections.ld
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_LIST_DIR}/tools/validate_config.py ${APEX_VALIDATOR_ARGS}
    DEPENDS ${CMAKE_CURRENT_LIST_DIR}/config/system.json ${CMAKE_CURRENT_LIST_DIR}/tools/validate_config.py
    COMMENT "Yapilandirma dogrulaniyor (system.json)"
    VERBATIM)

add_executable(src ${APP_SOURCES} ${APEX_GEN_DIR}/config_gen.c)

# ---- Bellek yerlesimi: cekirdek RAM'i partition bolgelerinin altinda biter ----
# (validate_config.py KERNEL_RAM_END ile ayni olmali)
pico_set_linker_script_var(src RAM_LENGTH 0x60000)
pico_add_linker_script_override_path(src ${CMAKE_CURRENT_LIST_DIR}/config/ld)
pico_add_linker_script_override_path(src ${APEX_GEN_DIR})
add_custom_target(apex_config_gen DEPENDS ${APEX_GEN_DIR}/partitions_memory.ld ${APEX_GEN_DIR}/partitions_sections.ld)
add_dependencies(src apex_config_gen)
pico_add_link_depend(src ${APEX_GEN_DIR}/partitions_memory.ld)
pico_add_link_depend(src ${APEX_GEN_DIR}/partitions_sections.ld)

# pico_printf her cagrida bir global isaretciye yazar (lazy_vsnprintf); yetkisiz
# P3 icin bu cekirdek bellegi ihlalidir. Her zaman dahil modunda yazma yok.
target_compile_definitions(src PRIVATE PICO_PRINTF_ALWAYS_INCLUDED=1)

if (APEX_TEST_BUILD)
    target_compile_definitions(src PRIVATE APEX_TEST_BUILD=1)
endif()

# UART CSV hizi (Hz): sensor 100 Hz orneklenir, P3 yalniz her (100/APEX_CSV_HZ). ornegi basar
set(APEX_CSV_HZ 100 CACHE STRING "UART'a basilan CSV satir hizi (100'u tam bolmeli)")
target_compile_definitions(src PRIVATE CSV_HZ=${APEX_CSV_HZ})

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
pico_enable_stdio_uart(src 0) # stdio: drivers/uart_drv.c (bloklamayan)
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
        hardware_exception
        )

pico_add_extra_outputs(src)

