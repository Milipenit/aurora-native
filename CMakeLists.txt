cmake_minimum_required(VERSION 3.18)
project(aurora CXX)
set(CMAKE_CXX_STANDARD 17)

add_library(aurora SHARED aurora.cpp)
target_link_libraries(aurora log dl EGL GLESv3)
