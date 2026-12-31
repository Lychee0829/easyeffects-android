cmake_minimum_required(VERSION 3.18)
project(easyeffects_android_native LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Default to an optimized build: configure without CMAKE_BUILD_TYPE previously
# left clang at -O0, which made the live effect chain far too slow on device.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(EE_BUILD_TESTS "Build host-side unit tests" ON)
if(EE_BUILD_TESTS)
    enable_testing()
endif()

add_library(ee STATIC
    src/engine.cpp
    src/registry.cpp
    src/effects/equalizer.cpp
    src/effects/filter.cpp
    src/effects/dynamics.cpp
    src/effects/limiter.cpp
    src/effects/maximizer.cpp
    src/effects/level_meter.cpp
    src/effects/tone.cpp
    src/effects/delay.cpp
    src/effects/reverb.cpp
    src/effects/spatial.cpp
    src/effects/pitch.cpp
    src/effects/cleanup.cpp
    src/effects/multiband.cpp
    src/effects/misc.cpp
)
target_include_directories(ee PUBLIC include PRIVATE src third_party/nlohmann)
target_compile_options(ee PRIVATE -Wall -Wextra -Wno-unused-parameter)

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmysofa/mysofa.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/third_party/libmysofa/mysofa.cmake)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/third_party/rnnoise/rnnoise.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/third_party/rnnoise/rnnoise.cmake)
endif()

add_executable(ee_meta tools/ee_meta.cpp)
target_link_libraries(ee_meta PRIVATE ee)

if(EE_BUILD_TESTS)
    enable_testing()
    add_executable(ee_tests tests/test_engine.cpp)
    target_link_libraries(ee_tests PRIVATE ee)
    target_include_directories(ee_tests PRIVATE third_party/nlohmann)
    add_test(NAME ee_tests COMMAND ee_tests)
    add_executable(ee_audit tests/audit.cpp)
    target_link_libraries(ee_audit PRIVATE ee)
    add_test(NAME ee_audit COMMAND ee_audit)
    add_executable(test_crystalizer tests/test_crystalizer.cpp)
    target_link_libraries(test_crystalizer PRIVATE ee)
    add_test(NAME test_crystalizer COMMAND test_crystalizer)
endif()
