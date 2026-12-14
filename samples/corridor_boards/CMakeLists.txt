cmake_minimum_required(VERSION 3.20)

set(DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
list(APPEND EXTRA_DTC_OVERLAY_FILE
     ${CMAKE_CURRENT_SOURCE_DIR}/../twr_checked_combined_common/board.overlay)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(corridor_boards)

set(CORRIDOR_ROLE 0 CACHE STRING "0=transmitter, 1=reference receiver, 2=moving receiver")
set(CORRIDOR_RECEIVERS 2 CACHE STRING "Number of receivers to range")
zephyr_get(CORRIDOR_ROLE)
zephyr_get(CORRIDOR_RECEIVERS)
if(NOT CORRIDOR_ROLE MATCHES "^[012]$" OR NOT CORRIDOR_RECEIVERS MATCHES "^[12]$")
    message(FATAL_ERROR "Invalid corridor role or receiver count")
endif()
target_compile_definitions(app PRIVATE CORRIDOR_ROLE=${CORRIDOR_ROLE} CORRIDOR_RECEIVERS=${CORRIDOR_RECEIVERS})

add_subdirectory(../../drivers/dw3000 dw3000)
target_include_directories(app PRIVATE ../../drivers/dw3000/inc ../../drivers/platform)
target_sources(app PRIVATE src/main.c src/ranging.c
    ../../drivers/platform/dw3000_spi.c ../../drivers/platform/dw3000_hw.c
    ../../drivers/platform/port.c ../../drivers/platform/deca_port.c)
