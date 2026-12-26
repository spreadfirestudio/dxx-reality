# Descent Quest: OpenXR support for D1X-Rebirth (see dqvr.cpp), particles
# (dqfx.cpp), and sounds heard from where they are (dqaudio.cpp: Steam Audio's
# header, DQ_STEAMAUDIO_INCLUDE; its library is loaded at run time).
cmake_minimum_required(VERSION 3.22)
project(dqvr CXX)
set(CMAKE_CXX_STANDARD 17)
add_library(dqvr STATIC dqvr.cpp dqfx.cpp dqaudio.cpp)
target_include_directories(dqvr PRIVATE ${DQ_OPENXR_INCLUDE} ${DQ_SDL2_INCLUDE} ${DQ_STEAMAUDIO_INCLUDE})
# The build's number (GitHub Actions' run number; 0 for a local build), for
# the session log, so a run can be matched to its build.
if(NOT DEFINED DQ_BUILD_NUMBER)
	set(DQ_BUILD_NUMBER 0)
endif()
target_compile_definitions(dqvr PRIVATE DQ_BUILD_NUMBER=${DQ_BUILD_NUMBER})
if(DQ_OCULUS_GO)
	target_compile_definitions(dqvr PRIVATE DQ_OCULUS_GO=1)
else()
	target_compile_definitions(dqvr PRIVATE DQ_OCULUS_GO=0)
endif()
# A release's version ("1.0"; build 113): the title screen shows
# "DXX-Reality v1.0" instead of the test build's number.
if(DEFINED DQ_RELEASE_VERSION AND NOT DQ_RELEASE_VERSION STREQUAL "")
	target_compile_definitions(dqvr PRIVATE DQ_RELEASE_VERSION="${DQ_RELEASE_VERSION}")
endif()
set_target_properties(dqvr PROPERTIES POSITION_INDEPENDENT_CODE ON)
install(TARGETS dqvr ARCHIVE DESTINATION lib)
