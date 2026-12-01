cmake_minimum_required(VERSION 3.20)
project(cp1_exchange VERSION 0.2.0 LANGUAGES C)

# Build exactly as the handout says (section 6):
#   cmake -S . -B build -G Ninja                              # ASan + UBSan (default)
#   cmake -S . -B build-tsan -G Ninja -DCP1_SANITIZE=thread   # ThreadSanitizer
# On macOS the conda clang cannot link sanitizers; configure with
#   CC=/usr/bin/clang cmake ...   (or use the presets in CMakePresets.json)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()

# Every warning is an error.
set(CP1_WARNINGS -Wall -Wextra -Werror)

# address (default): ASan + UBSan.  thread: TSan.  none: no sanitizer.
set(CP1_SANITIZE "address" CACHE STRING "Sanitizer: address, thread or none")
if(CP1_SANITIZE STREQUAL "address")
    set(CP1_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
elseif(CP1_SANITIZE STREQUAL "thread")
    set(CP1_SAN_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
elseif(CP1_SANITIZE STREQUAL "none")
    set(CP1_SAN_FLAGS "")
else()
    message(FATAL_ERROR "CP1_SANITIZE must be address, thread or none")
endif()

add_compile_options(${CP1_WARNINGS} ${CP1_SAN_FLAGS})
add_link_options(${CP1_SAN_FLAGS})

# Strict C17 hides POSIX functions (getopt, nanosleep, sigaction, ...) on
# Linux unless asked for. macOS also needs _DARWIN_C_SOURCE for SO_NOSIGPIPE.
add_compile_definitions(_POSIX_C_SOURCE=200809L)
if(APPLE)
    add_compile_definitions(_DARWIN_C_SOURCE)
else()
    add_compile_definitions(_DEFAULT_SOURCE) # getopt_long, strtok_r on glibc
endif()

find_package(Threads REQUIRED)

# --- C1 library: the four contract modules plus shared helpers ----------
add_library(cp1 STATIC src/book.c src/protocol.c src/net.c src/queue.c src/money.c)
target_include_directories(cp1 PUBLIC include)
target_link_libraries(cp1 PUBLIC Threads::Threads)

# --- exchange: engine and config as a library so tests can use them -----
add_library(exchange_core STATIC src/exchange/engine.c src/exchange/symbols.c)
target_include_directories(exchange_core PUBLIC src/exchange)
target_link_libraries(exchange_core PUBLIC cp1)

add_executable(exchange src/exchange/main.c)
target_link_libraries(exchange PRIVATE exchange_core)

# --- bot: core (accounting, market data) + strategies -------------------
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/bot/bot.c)
    add_library(bot_core STATIC src/bot/bot.c src/bot/strategies.c)
    target_include_directories(bot_core PUBLIC src/bot)
    target_link_libraries(bot_core PUBLIC cp1)
    add_executable(bot src/bot/main.c)
    target_link_libraries(bot PRIVATE bot_core)
endif()

# --- tests: every tests/test_<name>.c ------------------------------------
enable_testing()
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c)
foreach(src ${TEST_SOURCES})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE exchange_core)
    if(TARGET bot_core)
        target_link_libraries(${name} PRIVATE bot_core)
    endif()
    target_include_directories(${name} PRIVATE tests)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60)
endforeach()

if(TARGET bot)
    add_test(NAME e2e COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh
             $<TARGET_FILE:exchange> $<TARGET_FILE:bot> ${CMAKE_CURRENT_SOURCE_DIR}/tests)
    set_tests_properties(e2e PROPERTIES TIMEOUT 120)
endif()
