cmake_minimum_required(VERSION 3.16)
project(DoomsdayCW VERSION 0.5.1 DESCRIPTION "Offline CW appliance for ham radio" LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)

# Packaging builds set this so a missing library is an error, not a silent
# fallback to a smaller program set.
option(DCW_FULL_BUILD "Require SQLite, ALSA, Hamlib and llama.cpp" OFF)

find_package(Threads REQUIRED)

add_library(dcw_core STATIC
  src/morse.cpp
  src/wav.cpp
  src/fft.cpp
  src/generator.cpp
  src/decoder.cpp
  src/stream.cpp
  src/rftune.cpp
  src/bandsim.cpp)
target_include_directories(dcw_core PUBLIC src)
target_compile_options(dcw_core PRIVATE -Wall -Wextra -Wpedantic)

add_executable(dcw-gen tools/dcw-gen.cpp)
target_link_libraries(dcw-gen PRIVATE dcw_core)
add_executable(dcw-decode tools/dcw-decode.cpp)
target_link_libraries(dcw-decode PRIVATE dcw_core)

# ---------------------------------------------------------------------------
# Phase 2: SQLite log, in-process llama.cpp, embedded web UI
# ---------------------------------------------------------------------------
find_package(SQLite3)
if(NOT SQLite3_FOUND)
  find_path(SQLite3_INCLUDE_DIRS sqlite3.h)
  find_library(SQLite3_LIBRARIES sqlite3)
  if(SQLite3_INCLUDE_DIRS AND SQLite3_LIBRARIES)
    set(SQLite3_FOUND TRUE)
  endif()
endif()

option(DCW_ALSA "Build ALSA audio capture support" ON)
if(DCW_ALSA)
  find_path(ALSA_INCLUDE_DIR alsa/asoundlib.h)
  find_library(ALSA_LIBRARY asound)
endif()

# llama.cpp is linked in-process. Point DCW_LLAMA_DIR at a llama.cpp source
# checkout (it is built as part of this build), or set DCW_LLAMA_PREBUILT_DIR
# to a directory containing an already built llama.cpp (with its static
# libraries in lib/ or the build tree). Without llama.cpp the station still
# builds and runs, and reports the model as unavailable.
set(DCW_LLAMA_DIR "" CACHE PATH "llama.cpp source directory")
set(DCW_LLAMA_PREBUILT_DIR "" CACHE PATH "prebuilt llama.cpp directory")
set(DCW_HAVE_LLAMA FALSE)
if(DCW_LLAMA_DIR)
  set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
  set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
  set(LLAMA_CURL OFF CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  add_subdirectory(${DCW_LLAMA_DIR} ${CMAKE_BINARY_DIR}/llama.cpp EXCLUDE_FROM_ALL)
  set(DCW_HAVE_LLAMA TRUE)
  set(DCW_LLAMA_LIBS llama)
elseif(DCW_LLAMA_PREBUILT_DIR)
  find_library(DCW_LIB_LLAMA llama PATHS ${DCW_LLAMA_PREBUILT_DIR} PATH_SUFFIXES lib src build/src NO_DEFAULT_PATH)
  if(DCW_LIB_LLAMA)
    set(DCW_HAVE_LLAMA TRUE)
    set(DCW_LLAMA_LIBS ${DCW_LIB_LLAMA})
    foreach(l ggml ggml-cpu ggml-base)
      find_library(DCW_LIB_${l} ${l} PATHS ${DCW_LLAMA_PREBUILT_DIR}
                   PATH_SUFFIXES lib ggml/src build/ggml/src NO_DEFAULT_PATH)
      if(DCW_LIB_${l})
        list(APPEND DCW_LLAMA_LIBS ${DCW_LIB_${l}})
      endif()
    endforeach()
    find_path(DCW_LLAMA_INC llama.h PATHS ${DCW_LLAMA_PREBUILT_DIR} PATH_SUFFIXES include NO_DEFAULT_PATH)
    find_path(DCW_GGML_INC ggml.h PATHS ${DCW_LLAMA_PREBUILT_DIR} PATH_SUFFIXES include ggml/include NO_DEFAULT_PATH)
  endif()
endif()

if(SQLite3_FOUND)
# ---------------------------------------------------------------------------
# Phase 3: Hamlib CAT control, DTR/RTS keyer, beginner keyboard sending
# ---------------------------------------------------------------------------
option(DCW_HAMLIB "Build Hamlib CAT support" ON)
set(DCW_HAVE_HAMLIB FALSE)
if(DCW_HAMLIB)
  find_path(HAMLIB_INCLUDE_DIR hamlib/rig.h)
  find_library(HAMLIB_LIBRARY hamlib)
  if(HAMLIB_INCLUDE_DIR AND HAMLIB_LIBRARY)
    set(DCW_HAVE_HAMLIB TRUE)
  endif()
endif()


  # Embed web/index.html into the binary.
  set(DCW_WEB_HTML ${CMAKE_CURRENT_SOURCE_DIR}/web/index.html)
  set(DCW_WEB_HDR ${CMAKE_CURRENT_BINARY_DIR}/generated/web_index.hpp)
  add_custom_command(
    OUTPUT ${DCW_WEB_HDR}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${DCW_WEB_HTML} -DOUTPUT=${DCW_WEB_HDR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_html.cmake
    DEPENDS ${DCW_WEB_HTML} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed_html.cmake
    VERBATIM)

  add_executable(dcw-station tools/dcw-station.cpp src/store.cpp src/llm.cpp src/http_server.cpp
                 src/sendtext.cpp src/config.cpp src/replies.cpp src/stationid.cpp src/idstate.cpp src/tz.cpp src/txgate.cpp
                 src/cat.cpp src/detect.cpp src/keyer.cpp
                 ${DCW_WEB_HDR})
  target_include_directories(dcw-station PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated ${SQLite3_INCLUDE_DIRS})
  target_link_libraries(dcw-station PRIVATE dcw_core ${SQLite3_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})
  target_compile_options(dcw-station PRIVATE -Wall -Wextra -Wpedantic)

  if(DCW_HAVE_HAMLIB)
    target_compile_definitions(dcw-station PRIVATE DCW_WITH_HAMLIB)
    target_include_directories(dcw-station PRIVATE ${HAMLIB_INCLUDE_DIR})
    target_link_libraries(dcw-station PRIVATE ${HAMLIB_LIBRARY})
  endif()

  if(DCW_ALSA AND ALSA_INCLUDE_DIR AND ALSA_LIBRARY)
    target_compile_definitions(dcw-station PRIVATE DCW_WITH_ALSA)
    target_include_directories(dcw-station PRIVATE ${ALSA_INCLUDE_DIR})
    target_link_libraries(dcw-station PRIVATE ${ALSA_LIBRARY})
    message(STATUS "ALSA capture: enabled")
  else()
    message(STATUS "ALSA capture: disabled (libasound development files not found)")
  endif()

  if(DCW_HAVE_LLAMA)
    target_compile_definitions(dcw-station PRIVATE DCW_WITH_LLAMA)
    target_link_libraries(dcw-station PRIVATE ${DCW_LLAMA_LIBS})
    if(DCW_LLAMA_DIR)
      target_include_directories(dcw-station PRIVATE ${DCW_LLAMA_DIR}/include ${DCW_LLAMA_DIR}/ggml/include)
    else()
      target_include_directories(dcw-station PRIVATE ${DCW_LLAMA_INC} ${DCW_GGML_INC})
    endif()
    message(STATUS "llama.cpp: linked in-process")
  else()
    message(STATUS "llama.cpp: not found, dcw-station will report the model as unavailable")
  endif()
else()
  message(STATUS "SQLite3 development files not found: dcw-station will not be built")
endif()


add_library(dcw_tx STATIC src/txgate.cpp src/sendtext.cpp src/keyer.cpp src/cat.cpp src/config.cpp src/replies.cpp src/stationid.cpp src/idstate.cpp src/tz.cpp src/detect.cpp src/llm.cpp)
target_include_directories(dcw_tx PUBLIC src)
target_compile_options(dcw_tx PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(dcw_tx PRIVATE dcw_core)
if(DCW_HAVE_HAMLIB)
  target_compile_definitions(dcw_tx PRIVATE DCW_WITH_HAMLIB)
  target_include_directories(dcw_tx PUBLIC ${HAMLIB_INCLUDE_DIR})
  target_link_libraries(dcw_tx PUBLIC ${HAMLIB_LIBRARY})
  message(STATUS "Hamlib CAT: enabled")
else()
  message(STATUS "Hamlib CAT: disabled (libhamlib development files not found)")
endif()

add_executable(dcw-rig tools/dcw-rig.cpp)
target_link_libraries(dcw-rig PRIVATE dcw_tx dcw_core Threads::Threads)
target_compile_options(dcw-rig PRIVATE -Wall -Wextra -Wpedantic)

include(CTest)
if(BUILD_TESTING)
  add_executable(dcw-tests tests/test_decode.cpp)
  target_link_libraries(dcw-tests PRIVATE dcw_core)
  add_test(NAME decode_accuracy COMMAND dcw-tests)

  add_executable(dcw-scenario-tests tests/test_scenarios.cpp)
  target_link_libraries(dcw-scenario-tests PRIVATE dcw_core)
  add_test(NAME real_world_scenarios COMMAND dcw-scenario-tests)

  add_executable(dcw-stream-tests tests/test_stream.cpp)
  target_link_libraries(dcw-stream-tests PRIVATE dcw_core)
  add_test(NAME streaming_decode COMMAND dcw-stream-tests)

  if(SQLite3_FOUND)
    add_executable(dcw-store-tests tests/test_store.cpp src/store.cpp src/tz.cpp src/sendtext.cpp src/llm.cpp)
    target_include_directories(dcw-store-tests PRIVATE ${SQLite3_INCLUDE_DIRS})
    target_link_libraries(dcw-store-tests PRIVATE dcw_core ${SQLite3_LIBRARIES} Threads::Threads ${CMAKE_DL_LIBS})
    add_test(NAME storage COMMAND dcw-store-tests)
  endif()

  add_executable(dcw-rig-tests tests/test_rig.cpp)
  target_link_libraries(dcw-rig-tests PRIVATE dcw_tx dcw_core Threads::Threads)
  add_test(NAME rig_cat_keyer_send COMMAND dcw-rig-tests)
  set_tests_properties(rig_cat_keyer_send PROPERTIES TIMEOUT 300)

  add_executable(dcw-tune-tests tests/test_tune.cpp)
  target_link_libraries(dcw-tune-tests PRIVATE dcw_core)
  add_test(NAME tune_mapping COMMAND dcw-tune-tests)

  if(TARGET dcw-station)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
      add_test(NAME station_web_tx_lockout COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_station_web.py)
      set_tests_properties(station_web_tx_lockout PROPERTIES
        ENVIRONMENT "DCW_STATION=$<TARGET_FILE:dcw-station>"
        TIMEOUT 60)
    endif()
  endif()
endif()

if(DCW_FULL_BUILD)
  if(NOT TARGET dcw-station)
    message(FATAL_ERROR "DCW_FULL_BUILD requires SQLite so dcw-station can be built")
  endif()
  if(NOT DCW_HAVE_LLAMA)
    message(FATAL_ERROR "DCW_FULL_BUILD requires llama.cpp (set DCW_LLAMA_DIR)")
  endif()
  if(NOT DCW_HAVE_HAMLIB)
    message(FATAL_ERROR "DCW_FULL_BUILD requires Hamlib")
  endif()
  if(NOT (DCW_ALSA AND ALSA_INCLUDE_DIR AND ALSA_LIBRARY))
    message(FATAL_ERROR "DCW_FULL_BUILD requires ALSA development files")
  endif()
endif()

install(TARGETS dcw-gen dcw-decode RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(TARGET dcw-station)
  install(TARGETS dcw-station RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(TARGETS dcw-rig RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES LICENSE README.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES docs/DESIGN.md DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES packaging/config.example DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES packaging/doomsdaycw.service DESTINATION ${CMAKE_INSTALL_DOCDIR})
install(FILES packaging/man/dcw-gen.1 packaging/man/dcw-decode.1
              packaging/man/dcw-station.1 packaging/man/dcw-rig.1
        DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)
install(DIRECTORY DESTINATION ${CMAKE_INSTALL_DATADIR}/doomsdaycw/models)
