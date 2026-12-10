cmake_minimum_required(VERSION 3.16)

project(TropiBill VERSION 0.4.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TB_BUILD_TESTS "Build the test suite" ON)
option(TB_BUILD_TOOLS "Build tbilld and tbill" ON)
option(TB_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
option(TB_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

find_package(Threads REQUIRED)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc /bigobj)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0601 NOMINMAX)
  if(TB_WARNINGS_AS_ERRORS)
    add_compile_options(/WX)
  endif()
else()
  add_compile_options(-Wall -Wextra -Wpedantic -Wno-unused-parameter)
  if(TB_WARNINGS_AS_ERRORS)
    add_compile_options(-Werror)
  endif()
  if(TB_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
  endif()
endif()

add_library(tb_core STATIC
  src/core/config.cpp
  src/core/http.cpp
  src/core/json.cpp
  src/core/log.cpp
  src/core/strings.cpp)
target_include_directories(tb_core PUBLIC src)
target_link_libraries(tb_core PUBLIC Threads::Threads)
if(WIN32)
  target_link_libraries(tb_core PUBLIC ws2_32)
endif()

add_library(tb_domain STATIC
  src/money/money.cpp
  src/money/fx.cpp
  src/time/date.cpp
  src/time/timezone.cpp
  src/catalog/plan.cpp
  src/billing/types.cpp
  src/billing/calc.cpp
  src/ledger/ledger.cpp
  src/payments/payments.cpp
  src/engine/engine.cpp)
target_link_libraries(tb_domain PUBLIC tb_core)

add_library(tb_api STATIC src/api/api.cpp)
target_link_libraries(tb_api PUBLIC tb_domain)

if(TB_BUILD_TOOLS)
  add_executable(tbilld tools/tbilld/main.cpp)
  target_link_libraries(tbilld PRIVATE tb_api)
  add_executable(tbill tools/tbill/main.cpp)
  target_link_libraries(tbill PRIVATE tb_core)
  install(TARGETS tbilld tbill RUNTIME DESTINATION bin)
endif()

if(TB_BUILD_TESTS)
  enable_testing()
  set(TB_TEST_SOURCES
    tests/main.cpp
    tests/test_core.cpp
    tests/test_money.cpp
    tests/test_time.cpp
    tests/test_catalog.cpp
    tests/test_billing.cpp
    tests/test_ledger.cpp
    tests/test_payments.cpp
    tests/test_engine.cpp
    tests/test_api.cpp)
  add_executable(tb_tests ${TB_TEST_SOURCES})
  target_link_libraries(tb_tests PRIVATE tb_api)
  target_include_directories(tb_tests PRIVATE tests)
  foreach(suite core money time catalog billing ledger payments engine api)
    add_test(NAME ${suite} COMMAND tb_tests --suite ${suite})
  endforeach()
endif()
