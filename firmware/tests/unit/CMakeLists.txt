# Unit tests for the hardware-independent firmware modules, run on native_sim.
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(scope_unit_tests)

set(FW ${CMAKE_CURRENT_SOURCE_DIR}/../..)
set(COMMON ${FW}/../common)

target_include_directories(app PRIVATE ${FW}/src ${COMMON})
target_sources(app PRIVATE
  src/test_rate.c
  src/test_framer.c
  src/test_scope.c
  ${FW}/src/rate.c
  ${FW}/src/framer.c
  ${FW}/src/scope.c
  ${COMMON}/scope_proto.c
  ${COMMON}/spsc_ring.c
)
