# Descent Quest: OpenGL ES 1 emulation on OpenGL ES 3 (see dqgl.cpp).
cmake_minimum_required(VERSION 3.22)
project(dqgl CXX)
set(CMAKE_CXX_STANDARD 17)
add_library(dqgl STATIC dqgl.cpp)
set_target_properties(dqgl PROPERTIES POSITION_INDEPENDENT_CODE ON)
install(TARGETS dqgl ARCHIVE DESTINATION lib)
