cmake_minimum_required(VERSION 3.13)
set(PICO_BOARD pico_w)
include($ENV{PICO_SDK_PATH}/external/pico_sdk_import.cmake)
project(keypico C CXX ASM)
pico_sdk_init()

set(SECRETS_DIR "/keys" CACHE PATH "Folder holding pico_secrets.h")
add_executable(keypico main.c)
target_include_directories(keypico PRIVATE ${CMAKE_CURRENT_LIST_DIR} ${SECRETS_DIR})
target_link_libraries(keypico
    pico_stdlib
    pico_cyw43_arch_lwip_poll
    pico_lwip_mbedtls
    pico_mbedtls)
pico_add_extra_outputs(keypico)
