cmake_minimum_required(VERSION 3.12)

set (CMAKE_CXX_STANDARD 17)
option(AFLAT_NATIVE_BUILD "Build with -march=native for the current host CPU" ON)
set (GCC_COMPILER_FLAGS -O3 -fpermissive)
if(AFLAT_NATIVE_BUILD)
    list(APPEND GCC_COMPILER_FLAGS -march=native)
else()
    list(APPEND GCC_COMPILER_FLAGS -march=x86-64 -mtune=generic)
endif()
set (CMAKE_RUNTIME_OUTPUT_DIRECTORY ../bin)
project(aflat VERSION 0.10.0)

file(GLOB_RECURSE aflat_SRC
    src/*.cpp
) 

# add boost
find_package(Boost 1.71.0 REQUIRED)
include_directories(${Boost_INCLUDE_DIRS})

add_compile_options(${GCC_COMPILER_FLAGS})
# threading
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
set_source_files_properties(src/Registry.cpp PROPERTIES COMPILE_DEFINITIONS "AFLAT_VERSION=\"${PROJECT_VERSION}\"")
add_executable(aflat ${aflat_SRC})
target_link_libraries(aflat PRIVATE Threads::Threads PkgConfig::CURL)
# target_link_options(aflat PRIVATE -flto)

target_include_directories(aflat PRIVATE src/)

# Testing -->
file(GLOB_RECURSE testing_Modules
    test/*.cpp
    src/CodeGenerator/*.cpp
    src/*.cpp
)

# Do not remove main.cpp when building tests so helper functions are available
# The main function is excluded via the AFLAT_TEST define.

message (STATUS ${testing_Modules})
add_executable(a.test ${testing_Modules})
target_include_directories(a.test PRIVATE src/)
# test/catch.hpp supplies Catch2 v2; test/test.cpp supplies its implementation
# and main. Linking a separate Catch2 library mixes incompatible versions.
target_link_libraries(a.test PRIVATE Threads::Threads PkgConfig::CURL)
target_compile_definitions(a.test PRIVATE AFLAT_TEST)
# target_link_options(test PRIVATE -flto)
