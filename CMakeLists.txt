# cmake -S . -B build && cmake --build build
cmake_minimum_required(VERSION 3.15)
project(x-t4-wifi C)

# wifi only: no USB backend, so nothing is downloaded at build time
option(PTP_NO_USB "" ON)
add_subdirectory(vendor/libfuji)

# the release stamp: one line in VERSION, printed at the end of --help
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" X_T4_WIFI_VERSION)
string(STRIP "${X_T4_WIFI_VERSION}" X_T4_WIFI_VERSION)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
configure_file(src/version.h.in "${CMAKE_CURRENT_BINARY_DIR}/version.h" @ONLY)

add_executable(x-t4-wifi src/x-t4-wifi.c src/ledger.c src/places.c src/cloud.c src/tether.c)
target_include_directories(x-t4-wifi PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_options(x-t4-wifi PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(x-t4-wifi PRIVATE fuji "-framework CoreFoundation")

# ledger and pick logic, tested without a camera (gate T3, T4)
add_executable(test-ledger tests/test_ledger.c src/ledger.c)
target_include_directories(test-ledger PRIVATE src)
target_compile_options(test-ledger PRIVATE -Wall -Wextra)

# tether naming, the delete rule, the offset file, calibration and the announce (P1, H2, H3)
add_executable(test-tether tests/test_tether.c src/tether.c src/ledger.c)
target_include_directories(test-tether PRIVATE src)
target_compile_options(test-tether PRIVATE -Wall -Wextra)
