cmake_minimum_required(VERSION 3.20)
project(cp1_exchange C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

# Strict C11 hides POSIX (sockets, sigaction, nanosleep). Ask for it back.
if(APPLE)
  add_compile_definitions(_DARWIN_C_SOURCE)
else()
  add_compile_definitions(_DEFAULT_SOURCE)
endif()

# Warnings are free bug reports. The final build must have none.
add_compile_options(-Wall -Wextra)

# address = ASan + UBSan (default: memory bugs and leaks)
# thread  = TSan (data races; cannot be combined with ASan, so use a second build dir)
set(CP1_SANITIZE "address" CACHE STRING "Sanitizer: address, thread or none")
set_property(CACHE CP1_SANITIZE PROPERTY STRINGS address thread none)
if(CP1_SANITIZE STREQUAL "address")
  add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=address,undefined)
elseif(CP1_SANITIZE STREQUAL "thread")
  add_compile_options(-fsanitize=thread -g)
  add_link_options(-fsanitize=thread)
endif()

find_package(Threads REQUIRED)

# The library: everything the exchange and the bot share. Add your files here.
add_library(exchange_core
  src/book.c
  src/protocol.c
  src/net.c        # also our UDP helpers (include/exchange/udp.h)
  src/queue.c
  src/money.c      # ours: integer prices and money (include/exchange/money.h)
)
target_include_directories(exchange_core PUBLIC include)
target_link_libraries(exchange_core PUBLIC Threads::Threads)

# The exchange's logic, separate from its threads so tests can drive it.
add_library(exchange_engine STATIC src/exchange/engine.c src/exchange/symbols.c)
target_include_directories(exchange_engine PUBLIC src/exchange)
target_link_libraries(exchange_engine PUBLIC exchange_core)

add_executable(exchange src/exchange/main.c)
target_link_libraries(exchange PRIVATE exchange_engine)

# The bot's core and strategies, separate from its main loop for the same reason.
add_library(bot_core STATIC src/bot/bot.c src/bot/strategies.c)
target_include_directories(bot_core PUBLIC src/bot)
target_link_libraries(bot_core PUBLIC exchange_core)

add_executable(bot src/bot/main.c)
target_link_libraries(bot PRIVATE bot_core)

# Stretch X3: fork/exec N bots and collect their P&L through pipes.
add_executable(launch src/launch/main.c)
target_link_libraries(launch PRIVATE exchange_core)

enable_testing()
set(PUBLIC_TESTS book protocol net queue)   # add your own test files to this list
foreach(t IN LISTS PUBLIC_TESTS)
  add_executable(test_${t} tests/test_${t}.c)
  target_link_libraries(test_${t} PRIVATE exchange_core)
  target_include_directories(test_${t} PRIVATE tests)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()

# ---- Our own tests (README section 9: "your own tests") ----
# They need the engine and the bot core as well as the library.
set(OUR_TESTS engine bot symbols_money udp)
foreach(t IN LISTS OUR_TESTS)
  add_executable(test_${t} tests/test_${t}.c)
  target_link_libraries(test_${t} PRIVATE exchange_engine bot_core)
  target_include_directories(test_${t} PRIVATE tests)
  add_test(NAME ${t} COMMAND test_${t})
  set_tests_properties(${t} PROPERTIES TIMEOUT 60)
endforeach()

# End-to-end: the real exchange and real bots over TCP and UDP.
add_test(NAME e2e COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/e2e.sh
         $<TARGET_FILE:exchange> $<TARGET_FILE:bot> ${CMAKE_CURRENT_SOURCE_DIR}/tests
         $<TARGET_FILE:launch>)
set_tests_properties(e2e PROPERTIES TIMEOUT 120)
