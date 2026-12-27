cmake_minimum_required(VERSION 3.24)
project(VirtualGarages VERSION 1.0.0 LANGUAGES CXX)

# VISE SDK headers (sdk/include of a VISE source checkout at tag v0.8.0, ABI 1.8).
# A plugin built against a newer ABI is refused by an older VISE.
set(VISE_SDK_INCLUDE_DIR "" CACHE PATH "Path to VISE's sdk/include (tag v0.8.0)")
if(NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise.hpp" OR NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise_game.hpp")
    message(FATAL_ERROR "VISE SDK headers not found. Configure with "
                        "-DVISE_SDK_INCLUDE_DIR=<VISE checkout>/sdk/include")
endif()

# The mod: six buyable virtual garages.
add_library(virtual_garages MODULE src/plugin.cpp src/rules.cpp)
target_include_directories(virtual_garages PRIVATE "${VISE_SDK_INCLUDE_DIR}")
target_compile_features(virtual_garages PRIVATE cxx_std_20)
set_target_properties(virtual_garages PROPERTIES
    OUTPUT_NAME "virtual-garages"
    CXX_EXTENSIONS OFF
    PREFIX ""
    SUFFIX ".asi"
    MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
if(MSVC)
    target_compile_options(virtual_garages PRIVATE /W4 /WX /permissive- /utf-8 /EHsc /Brepro)
    # No PDB path or build machine details in the released .asi.
    target_link_options(virtual_garages PRIVATE /DEBUG:NONE /Brepro)
endif()

# Offline tests (not shipped): the pure rules, and the built mod against a fake host and a fake game.
add_executable(rules_test tests/rules_test.cpp src/rules.cpp)
target_include_directories(rules_test PRIVATE src)
target_compile_features(rules_test PRIVATE cxx_std_20)
add_executable(mod_harness tests/mod_harness.cpp src/rules.cpp)
target_include_directories(mod_harness PRIVATE src "${VISE_SDK_INCLUDE_DIR}")
target_compile_features(mod_harness PRIVATE cxx_std_20)
add_dependencies(mod_harness virtual_garages)
if(MSVC)
    target_compile_options(rules_test PRIVATE /W4 /utf-8 /EHsc)
    target_compile_options(mod_harness PRIVATE /W4 /utf-8 /EHsc)
endif()
