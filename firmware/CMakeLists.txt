# Zephyr application: USB scope logger for the STM32 Blue Pill (stm32_min_dev).
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zephyr_usb_logger)

set(COMMON ${CMAKE_CURRENT_SOURCE_DIR}/../common)

target_include_directories(app PRIVATE src ${COMMON})
target_sources(app PRIVATE
  src/main.c
  src/rate.c
  src/framer.c
  src/scope.c
  src/acq_stm32.c
  src/siggen.c
  src/usb_scope.c
  ${COMMON}/scope_proto.c
  ${COMMON}/spsc_ring.c
)
