cmake_minimum_required(VERSION 3.20)

set(DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
list(APPEND EXTRA_DTC_OVERLAY_FILE
     ${CMAKE_CURRENT_SOURCE_DIR}/../twr_checked_combined_common/board.overlay)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(basic_dstwr)

set(DSTWR_INITIATOR 1 CACHE STRING "1=initiator, 0=responder")
set(DSTWR_RESPONDERS 1 CACHE STRING "Number of responders addressed by the initiator")
set(DSTWR_RESPONDER_ID 1 CACHE STRING "ID of this responder")
set(DSTWR_ANT_DELAY 16385 CACHE STRING "TX and RX antenna delay in DW3000 time units")
zephyr_get(DSTWR_INITIATOR)
zephyr_get(DSTWR_RESPONDERS)
zephyr_get(DSTWR_RESPONDER_ID)
zephyr_get(DSTWR_ANT_DELAY)
if(NOT DSTWR_INITIATOR MATCHES "^[01]$")
    message(FATAL_ERROR "DSTWR_INITIATOR must be 0 or 1")
endif()
target_compile_definitions(app PRIVATE
    DSTWR_INITIATOR=${DSTWR_INITIATOR} DSTWR_ANT_DELAY=${DSTWR_ANT_DELAY}
    DSTWR_RESPONDERS=${DSTWR_RESPONDERS} DSTWR_RESPONDER_ID=${DSTWR_RESPONDER_ID})

add_subdirectory(../../drivers/dw3000 dw3000)
target_include_directories(app PRIVATE ../../drivers/dw3000/inc ../../drivers/platform)
target_sources(app PRIVATE src/main.c
    ../../drivers/platform/dw3000_hw.c ../../drivers/platform/dw3000_spi.c
    ../../drivers/platform/deca_port.c ../../drivers/platform/port.c)
