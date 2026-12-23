cmake_minimum_required(VERSION 3.16)
project(VectorDB LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Header-only deps in deps/
include_directories(${CMAKE_SOURCE_DIR}/deps)

add_executable(server server.cpp)

# Windows socket library
if(WIN32)
    target_link_libraries(server ws2_32 advapi32)
    target_compile_definitions(server PRIVATE _WIN32_WINNT=0x0601 WIN32_LEAN_AND_MEAN)
endif()

# Optimized build by default
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
    target_compile_options(server PRIVATE /EHsc /O2 /W3)
else()
    target_compile_options(server PRIVATE -O2 -Wall)
endif()
