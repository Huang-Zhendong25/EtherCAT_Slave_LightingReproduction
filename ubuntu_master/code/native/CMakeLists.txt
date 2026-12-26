cmake_minimum_required(VERSION 3.16)
project(lustage_master LANGUAGES C CXX)
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "Build on Linux with the SOEM Linux raw Ethernet driver")
endif()
find_package(Threads REQUIRED)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()
set(SOEM "${CMAKE_CURRENT_SOURCE_DIR}/../vendor/soem" CACHE PATH "SOEM 2.x source tree")

# The board ships CMake 3.22. Build only the Linux objects and generate the
# options used by both SOEM and our C++ adapter from the same 2.x template.
# Keep the archive's default values, except for the maximum number of nodes.
set(EC_BUFSIZE EC_MAXECATFRAME)
set(EC_MAXBUF 16)
set(EC_MAXEEPBITMAP 128)
set(EC_MAXEEPBUF "EC_MAXEEPBITMAP << 5")
set(EC_LOGGROUPOFFSET 16)
set(EC_MAXELIST 64)
set(EC_MAXNAME 40)
set(EC_MAXSLAVE 800)
set(EC_MAXGROUP 2)
set(EC_MAXIOSEGMENTS 64)
set(EC_MAXMBX 1486)
set(EC_MBXPOOLSIZE 32)
set(EC_MAXEEPDO 0x200)
set(EC_MAXSM 8)
set(EC_MAXFMMU 4)
set(EC_MAXLEN_ADAPTERNAME 128)
set(EC_MAX_MAPT 1)
set(EC_MAXODLIST 1024)
set(EC_MAXOELIST 256)
set(EC_SOE_MAXNAME 60)
set(EC_SOE_MAXMAPPING 64)
set(EC_TIMEOUTRET 2000)
set(EC_TIMEOUTRET3 "EC_TIMEOUTRET * 3")
set(EC_TIMEOUTSAFE 20000)
set(EC_TIMEOUTEEP 20000)
set(EC_TIMEOUTTXM 20000)
set(EC_TIMEOUTRXM 700000)
set(EC_TIMEOUTSTATE 2000000)
set(EC_DEFAULTRETRIES 3)
set(EC_PRIMARY_MAC_ARRAY "{0x0101, 0x0101, 0x0101}")
set(EC_SECONDARY_MAC_ARRAY "{0x0404, 0x0404, 0x0404}")
configure_file("${SOEM}/include/soem/ec_options.h.in"
               "${CMAKE_CURRENT_BINARY_DIR}/include/soem/ec_options.h" @ONLY)

add_library(soem STATIC
    ${SOEM}/src/ec_base.c ${SOEM}/src/ec_coe.c ${SOEM}/src/ec_config.c
    ${SOEM}/src/ec_dc.c ${SOEM}/src/ec_eoe.c ${SOEM}/src/ec_foe.c
    ${SOEM}/src/ec_main.c ${SOEM}/src/ec_print.c ${SOEM}/src/ec_soe.c
    ${SOEM}/osal/linux/osal.c ${SOEM}/oshw/linux/oshw.c ${SOEM}/oshw/linux/nicdrv.c)
set_target_properties(soem PROPERTIES POSITION_INDEPENDENT_CODE ON C_STANDARD 11)
target_include_directories(soem PUBLIC
    "${CMAKE_CURRENT_BINARY_DIR}/include" "${SOEM}/include" "${SOEM}/osal"
    "${SOEM}/osal/linux" "${SOEM}/oshw/linux")
target_link_libraries(soem PUBLIC Threads::Threads rt)

add_library(lustage SHARED engine.cpp soem_bus.cpp soem_sii.cpp)
target_compile_features(lustage PRIVATE cxx_std_17)
target_compile_options(lustage PRIVATE -Wall -Wextra)
target_link_options(lustage PRIVATE -Wl,-z,defs)
target_link_libraries(lustage PRIVATE soem)
