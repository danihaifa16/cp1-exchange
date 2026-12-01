cmake_minimum_required(VERSION 3.20)
project(cp1_exchange VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Warnings: every warning is an error, like in the course template.
# ---------------------------------------------------------------------------
set(CP1_WARNINGS -Wall -Wextra -Werror)

# ---------------------------------------------------------------------------
# Sanitizers. Pick one per build directory:
#   -DSANITIZE=address   AddressSanitizer (+ UndefinedBehaviorSanitizer):
#                        out-of-bounds, use-after-free, leaks, UB
#   -DSANITIZE=thread    ThreadSanitizer: data races between threads
# ASan and TSan cannot be combined in one binary, hence two builds.
# The presets in CMakePresets.json set this for you.
# ---------------------------------------------------------------------------
set(SANITIZE "" CACHE STRING "Sanitizer to enable: address, thread, or empty")

if(SANITIZE STREQUAL "address")
    set(CP1_SAN_FLAGS -fsanitize=address,undefined -fno-omit-frame-pointer)
elseif(SANITIZE STREQUAL "thread")
    set(CP1_SAN_FLAGS -fsanitize=thread -fno-omit-frame-pointer)
elseif(NOT SANITIZE STREQUAL "")
    message(FATAL_ERROR "SANITIZE must be 'address', 'thread' or empty")
endif()

add_compile_options(${CP1_WARNINGS} ${CP1_SAN_FLAGS})

# Strict C17 hides POSIX functions (getopt, nanosleep, sigaction, ...) on
# Linux unless we ask for them. macOS also needs _DARWIN_C_SOURCE so that
# options like SO_NOSIGPIPE stay visible.
add_compile_definitions(_POSIX_C_SOURCE=200809L)
if(APPLE)
    add_compile_definitions(_DARWIN_C_SOURCE)
endif()
add_link_options(${CP1_SAN_FLAGS})

find_package(Threads REQUIRED)

# ---------------------------------------------------------------------------
# The core library: all reusable logic, no main().
# Modules are added here one by one as they are written.
# ---------------------------------------------------------------------------
set(CORE_SOURCES)
foreach(mod protocol queue book net engine)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/${mod}.c)
        list(APPEND CORE_SOURCES src/${mod}.c)
    endif()
endforeach()

if(CORE_SOURCES)
    add_library(core STATIC ${CORE_SOURCES})
    target_include_directories(core PUBLIC include)
    target_link_libraries(core PUBLIC Threads::Threads)
endif()

# ---------------------------------------------------------------------------
# Programs.
# ---------------------------------------------------------------------------
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/exchange_main.c)
    add_executable(exchange src/exchange_main.c)
    target_link_libraries(exchange PRIVATE core)
endif()

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/src/bot_main.c)
    add_executable(bot src/bot_main.c)
    target_link_libraries(bot PRIVATE core)
endif()

# ---------------------------------------------------------------------------
# Tests: every tests/test_<name>.c becomes an executable and a ctest test.
# ---------------------------------------------------------------------------
enable_testing()
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_*.c)
foreach(src ${TEST_SOURCES})
    get_filename_component(name ${src} NAME_WE)
    add_executable(${name} ${src})
    target_link_libraries(${name} PRIVATE core)
    target_include_directories(${name} PRIVATE tests)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES TIMEOUT 60)
endforeach()

# End-to-end test: real exchange + two real bots over TCP.
if(TARGET exchange AND TARGET bot)
    add_test(NAME e2e_two_bots
             COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh
                     $<TARGET_FILE:exchange> $<TARGET_FILE:bot>)
    set_tests_properties(e2e_two_bots PROPERTIES TIMEOUT 60)
endif()
