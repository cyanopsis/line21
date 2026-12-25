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
set(PICO_BOARD pico2_w CACHE STRING "Board type")

# Pull in Raspberry Pi Pico SDK (must be before project)
include(pico_sdk_import.cmake)

project(line21 C CXX ASM)

# Initialise the Raspberry Pi Pico SDK
pico_sdk_init()

# Add executable. Default name is the project name, version 0.1

# Keep this list the same as set_source_files_properties further down (-Wall -Wextra), except dhcpserver.c and
# dnsserver.c: taken unchanged from pico-examples, so like the SDK they are built without the extra warnings
add_executable(line21 line21.c text.c cc.c srt.c files.c web.c player.c ir.c ir_decode.c menu.c settings.c biphase.c disc_log.c magic.c led.c selftest.c ota.c ap.c
        dhcpserver.c dnsserver.c)

pico_generate_pio_header(line21 ${CMAKE_CURRENT_LIST_DIR}/sync.pio)
pico_generate_pio_header(line21 ${CMAKE_CURRENT_LIST_DIR}/text_line.pio)
pico_generate_pio_header(line21 ${CMAKE_CURRENT_LIST_DIR}/vbi.pio)
pico_generate_pio_header(line21 ${CMAKE_CURRENT_LIST_DIR}/ir.pio)

pico_set_program_name(line21 "line21")
# The version picotool shows is LINE21_VERSION from version.h, not a number of its own
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/version.h LINE21_VERSION_LINE REGEX "^#define LINE21_VERSION ")
string(REGEX MATCH "\"([^\"]+)\"" LINE21_VERSION_QUOTED "${LINE21_VERSION_LINE}")
if(NOT CMAKE_MATCH_1)
    message(FATAL_ERROR "version.h: LINE21_VERSION not found")
endif()
pico_set_program_version(line21 "${CMAKE_MATCH_1}")

# page.h must be made from the page.html in the repo (python tools/page.py page.html page.h).
# The hash is taken with \n line ends, so a checkout with \r\n gives the same result.
file(READ ${CMAKE_CURRENT_LIST_DIR}/page.html LINE21_PAGE)
string(REPLACE "\r\n" "\n" LINE21_PAGE "${LINE21_PAGE}")
string(SHA256 LINE21_PAGE_HASH "${LINE21_PAGE}")
file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/page.h LINE21_PAGE_H_LINE REGEX "^// page.html sha256: ")
if(NOT LINE21_PAGE_H_LINE MATCHES "${LINE21_PAGE_HASH}")
    message(FATAL_ERROR "page.h is not made from this page.html: run python tools/page.py page.html page.h")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS version.h page.html page.h)

# Modify the below lines to enable/disable output over UART/USB
pico_enable_stdio_uart(line21 0)
pico_enable_stdio_usb(line21 1)
# Printing to the Serial Monitor must never block the sync for more than 2 ms
target_compile_definitions(line21 PRIVATE PICO_STDIO_USB_STDOUT_TIMEOUT_US=2000)

# Add the standard library to the build
target_link_libraries(line21
        pico_stdlib pico_multicore hardware_pio hardware_dma
        pico_cyw43_arch_lwip_poll pico_flash hardware_flash hardware_pwm hardware_watchdog)

# Add the standard include files to the build
target_include_directories(line21 PRIVATE
        ${CMAKE_CURRENT_LIST_DIR}
)

# Add any user requested libraries
target_link_libraries(line21 
        
        )

# Extra compiler warnings for Line21's own sources (not the SDK): -Wall and -Wextra
set_source_files_properties(line21.c text.c cc.c srt.c files.c web.c player.c ir.c ir_decode.c menu.c
        settings.c biphase.c disc_log.c magic.c led.c selftest.c ota.c ap.c
        PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")

# Two firmware halves A/B (partitions.json). A new firmware is only tried ("try before you
# buy"): line21.c confirms it at start, otherwise the chip goes back to the other half. The bootrom checks the image's
# SHA-256 hash before it starts it (a checksum, no signing).
target_compile_definitions(line21 PRIVATE PICO_CRT0_IMAGE_TYPE_TBYB=1)
pico_hash_binary(line21)
# cmake -DLINE21_TEST_NO_BUY=ON builds a test firmware that never confirms itself and stops at start, to
# prove that the box goes back to the other half by itself. Only for that test, in a build folder of its own.
option(LINE21_TEST_NO_BUY "G3 test firmware: never confirms itself" OFF)
if(LINE21_TEST_NO_BUY)
    target_compile_definitions(line21 PRIVATE LINE21_TEST_NO_BUY=1)
endif()

pico_add_extra_outputs(line21)

# The firmware must fit in one half: 1272 kB, the same as partitions.json and FW_PART_SIZE in files.h. Past that the
# bootrom would not start it, so the build stops instead.
add_custom_command(TARGET line21 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DBIN=$<TARGET_FILE_DIR:line21>/line21.bin -DMAX=1302528 -P ${CMAKE_CURRENT_LIST_DIR}/tools/check_size.cmake
        VERBATIM)

# The partition table as a .uf2 of its own, installed once via BOOTSEL before the first firmware with A/B
add_custom_command(TARGET line21 POST_BUILD
        COMMAND picotool partition create --quiet ${CMAKE_CURRENT_LIST_DIR}/partitions.json
                ${CMAKE_CURRENT_BINARY_DIR}/line21_partitions.uf2
        VERBATIM)

