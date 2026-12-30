cmake_minimum_required(VERSION 3.13)

option(MP3PW_HOST "Host build (unit tests) instead of Pico firmware" OFF)

# The version, one place: project() below, the banner, /api/status and picotool info all take it from here.
set(MP3PW_PROJECT_VERSION 1.2.0)

# Optional extra CMake file of a local setup (e.g. toolchain paths), included before project() and the SDK import;
# set it in CMakeUserPresets.json. Empty = none: the standalone build takes everything from the presets, the
# environment and PATH.
set(MP3PW_EXTRA_CMAKE "" CACHE FILEPATH "Extra CMake file included before project() (empty = none)")
if(MP3PW_EXTRA_CMAKE)
    if(NOT EXISTS "${MP3PW_EXTRA_CMAKE}")
        message(FATAL_ERROR "MP3PW_EXTRA_CMAKE: file not found: ${MP3PW_EXTRA_CMAKE}")
    endif()
    include("${MP3PW_EXTRA_CMAKE}")
endif()

if(MP3PW_HOST)
    project(mp3_player_wifi VERSION ${MP3PW_PROJECT_VERSION} LANGUAGES C)
else()
    set(PICO_BOARD pico_w)   # Pico W (RP2040 + CYW43439), the only supported board
    # Pico SDK (tested with 2.3.1): PICO_SDK_PATH from the environment or the cache; pico_sdk_import.cmake (an unchanged
    # copy from the SDK) can also fetch it with -DPICO_SDK_FETCH_FROM_GIT=ON.
    include(${CMAKE_CURRENT_LIST_DIR}/pico_sdk_import.cmake)
    project(mp3_player_wifi VERSION ${MP3PW_PROJECT_VERSION} LANGUAGES C CXX ASM)
    # No build-machine paths in the images (__FILE__ of SDK assertions, debug info): the trees get short names.
    # GCC uses the last matching map, so the more specific trees come later.
    add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=mp3-player-wifi -ffile-prefix-map=${CMAKE_BINARY_DIR}=build
                        -ffile-prefix-map=${PICO_SDK_PATH}=pico-sdk)
    pico_sdk_init()
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# Core: plain C11, no Pico SDK dependency (host-testable)
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS src/core/*.c)
# Embedded web files (web/*) -> generated web_assets.c (const data in flash)
set(WEB_FILES web/index.html web/admin.html web/style.css web/app.js)
list(TRANSFORM WEB_FILES PREPEND ${CMAKE_CURRENT_LIST_DIR}/)
set(WEB_ASSETS_C ${CMAKE_CURRENT_BINARY_DIR}/web_assets.c)
add_custom_command(OUTPUT ${WEB_ASSETS_C}
    COMMAND ${CMAKE_COMMAND} -DWEB_DIR=${CMAKE_CURRENT_LIST_DIR}/web -DOUT=${WEB_ASSETS_C}
            -P ${CMAKE_CURRENT_LIST_DIR}/cmake/web_assets.cmake
    DEPENDS ${WEB_FILES} ${CMAKE_CURRENT_LIST_DIR}/cmake/web_assets.cmake
    COMMENT "Embedding web files" VERBATIM)

add_library(mp3pw_core STATIC ${CORE_SOURCES} ${WEB_ASSETS_C})
target_include_directories(mp3pw_core PUBLIC include)
target_compile_options(mp3pw_core PRIVATE -Wall -Wextra -Werror)
set_target_properties(mp3pw_core PROPERTIES C_EXTENSIONS OFF)
# Firmware version string for the core (/api/status) and the firmware (banner), host and firmware build alike
target_compile_definitions(mp3pw_core PUBLIC MP3PW_VERSION="${PROJECT_VERSION}")

if(MP3PW_HOST)
    enable_testing()
    add_library(unity STATIC lib/unity/unity.c)
    target_include_directories(unity PUBLIC lib/unity)

    file(GLOB UNIT_TEST_SOURCES CONFIGURE_DEPENDS test/unit/test_*.c)
    add_executable(unit_tests ${UNIT_TEST_SOURCES} test/unit/sim_device.c test/unit/sim_flash.c test/unit/sim_w25n_chip.c test/unit/main_host.c)
    target_include_directories(unit_tests PRIVATE test/unit)
    target_link_libraries(unit_tests mp3pw_core unity)
    target_compile_options(unit_tests PRIVATE -Wall -Wextra)
    target_compile_definitions(unit_tests PRIVATE MP3PW_TEST_TMP_PREFIX="${CMAKE_CURRENT_BINARY_DIR}/unit_tests_")
    add_test(NAME unit_tests COMMAND unit_tests)
else()
    # Device firmware
    include(cmake/test_mp3.cmake)    # optional test MP3 via -DMP3PW_TEST_MP3=<path>
    add_executable(mp3pw
        src/hw/main.c
        src/hw/flash_cfg.c
        src/hw/wifi.c
        src/hw/http_server.c
        src/hw/api_backend.c
        src/hw/link_uart.c
        src/hw/nand_spi.c
        src/hw/fram_spi.c
        src/hw/radio_net.c
        src/hw/oled.c
        src/hw/display.c
        ${MP3PW_TEST_MP3_SOURCES}
    )
    target_include_directories(mp3pw PRIVATE include)
    target_link_libraries(mp3pw mp3pw_core pico_stdlib pico_unique_id pico_cyw43_arch_lwip_poll pico_lwip_mdns
        hardware_flash pico_flash hardware_watchdog hardware_uart hardware_dma hardware_irq hardware_spi)
    target_compile_definitions(mp3pw PRIVATE ${MP3PW_TEST_MP3_DEFS})
    # https radio: mbedTLS through lwIP altcp (include/mbedtls_config.h); the TLS handshake (bignum, certificate
    # parsing) runs on the main stack: all of SCRATCH_Y (4 KB)
    target_link_libraries(mp3pw pico_lwip_mbedtls pico_mbedtls)
    target_compile_definitions(mp3pw PRIVATE PICO_STACK_SIZE=0x1000)
    set_source_files_properties(src/hw/main.c src/hw/link_uart.c src/hw/nand_spi.c src/hw/fram_spi.c
        src/hw/http_server.c src/hw/api_backend.c src/hw/radio_net.c src/hw/oled.c src/hw/display.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
    target_compile_definitions(mp3pw PRIVATE PICO_DEFAULT_UART=0 PICO_DEFAULT_UART_TX_PIN=28 PICO_DEFAULT_UART_RX_PIN=13
        PICO_DEFAULT_UART_BAUD_RATE=115200)
    pico_enable_stdio_usb(mp3pw 1)    # keep: picotool -f --ser needs the USB reset interface; UART0 console is added in parallel
    pico_enable_stdio_uart(mp3pw 1)
    pico_set_program_version(mp3pw "${PROJECT_VERSION}")   # picotool info
    pico_add_extra_outputs(mp3pw)
    # firmware (+ embedded test MP3) must leave the config sector (last 4 KB) free
    add_custom_command(TARGET mp3pw POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE_DIR:mp3pw>/mp3pw.bin -DLIMIT=${MP3PW_FLASH_LIMIT}
                -P ${CMAKE_CURRENT_LIST_DIR}/cmake/check_flash.cmake
        VERBATIM)
endif()
