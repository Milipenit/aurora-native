cmake_minimum_required(VERSION 3.18)
project(aurora CXX)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
set(DOBBY_GENERATE_SHARED OFF CACHE BOOL "" FORCE)
FetchContent_Declare(dobby GIT_REPOSITORY https://github.com/jmpews/Dobby.git GIT_TAG master)
FetchContent_MakeAvailable(dobby)

add_library(aurora SHARED aurora.cpp)
target_include_directories(aurora PRIVATE ${dobby_SOURCE_DIR}/include)
target_link_libraries(aurora dobby log EGL)
