cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico_w)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(keypico C CXX ASM)
pico_sdk_init()

set(SECRETS_DIR "/keys" CACHE PATH "Folder holding pico_secrets.h")
add_executable(keypico main.c wifi_setup.c)
target_include_directories(keypico PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${SECRETS_DIR})
target_link_libraries(keypico
    pico_stdlib
    hardware_flash
    pico_unique_id
    pico_cyw43_arch_lwip_poll
    pico_lwip_mbedtls
    pico_mbedtls)
# Log over the USB cable (a COM port on the PC). It never prints secrets.
pico_enable_stdio_usb(keypico 1)
pico_enable_stdio_uart(keypico 0)
pico_add_extra_outputs(keypico)

# gcc 14 at -O3 miscompiles AES-GCM on the RP2040 (its mbedTLS self-test fails),
# which breaks every TLS connection.
set_source_files_properties($ENV{PICO_SDK_PATH}/lib/mbedtls/library/gcm.c
    PROPERTIES COMPILE_OPTIONS "-O1")
