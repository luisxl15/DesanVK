# Complete example: NBA Street Homecourt on rexglue 0.13, drawn by DesanVK. Steps in docs/BUILDING.md.
cmake_minimum_required(VERSION 3.25)
project(nbastreet LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.13.0 REQUIRED CONFIG)
endif ()
rexglue_project(nbastreet OUTPUT_DIR generated/default)

if (WIN32)
  add_executable(nbastreet WIN32 src/main.cpp src/game_hooks.cpp)
else ()
  add_executable(nbastreet src/main.cpp src/game_hooks.cpp)
endif ()
rexglue_setup_target(nbastreet)

include("${CMAKE_CURRENT_SOURCE_DIR}/../../cmake/desanvk.cmake")
desanvk_add(nbastreet)
