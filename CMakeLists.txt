cmake_minimum_required(VERSION 3.16)
project(DoomsdayCW VERSION 0.1.0 DESCRIPTION "Offline CW appliance for ham radio" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_library(dcw_core STATIC
  src/morse.cpp
  src/wav.cpp
  src/fft.cpp
  src/generator.cpp
  src/decoder.cpp)
target_include_directories(dcw_core PUBLIC src)
target_compile_options(dcw_core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(dcw-gen tools/dcw-gen.cpp)
target_link_libraries(dcw-gen PRIVATE dcw_core)
add_executable(dcw-decode tools/dcw-decode.cpp)
target_link_libraries(dcw-decode PRIVATE dcw_core)

include(CTest)
if(BUILD_TESTING)
  add_executable(dcw-tests tests/test_decode.cpp)
  target_link_libraries(dcw-tests PRIVATE dcw_core)
  add_test(NAME decode_accuracy COMMAND dcw-tests)
endif()

install(TARGETS dcw-gen dcw-decode RUNTIME DESTINATION bin)
