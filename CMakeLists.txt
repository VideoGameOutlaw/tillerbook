cmake_minimum_required(VERSION 3.20)
project(tillerbook LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(TILLERBOOK_SANITIZE "Build with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)
set(TILLERBOOK_BUG "0" CACHE STRING "Planted bug number for scripts/planted-bugs.sh (0 = none)")

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -ffp-contract=off)
if(TILLERBOOK_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=all)
  add_link_options(-fsanitize=address,undefined)
endif()

add_library(tillerbook
  src/engine.cpp src/engine_match.cpp src/engine_state.cpp src/reference.cpp src/types.cpp
  src/feed.cpp src/proto.cpp src/fix.cpp src/sim.cpp src/difftest.cpp src/session.cpp)
target_include_directories(tillerbook PUBLIC include)
target_compile_definitions(tillerbook PRIVATE TILLERBOOK_BUG=${TILLERBOOK_BUG})

add_executable(tillerbook-cli tools/tillerbook.cpp tools/bench.cpp tools/bench_deep.cpp)
set_target_properties(tillerbook-cli PROPERTIES OUTPUT_NAME tillerbook)
target_link_libraries(tillerbook-cli PRIVATE tillerbook)

enable_testing()
foreach(t engine auction fix feed replay alloc diff)
  add_executable(test_${t} tests/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE tillerbook)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()
