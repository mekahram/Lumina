cmake_minimum_required(VERSION 3.16)

# Build inside Lumina or as an independent consumer of an installed package.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(lumina_mode_b_example LANGUAGES CXX)
  find_package(lat CONFIG REQUIRED COMPONENTS instrument trace)
endif()

# Only the packet pipeline gets compiler hooks. Keep coordination and I/O outside.
add_library(mode_b_pipeline STATIC pipeline.cpp)
target_compile_options(mode_b_pipeline PRIVATE -fno-omit-frame-pointer)
if(CMAKE_SYSTEM_NAME STREQUAL "VxWorks")
  # Retain raw PCs on targets without an online symbol table.
  lat_enable_instrumentation(mode_b_pipeline EXCLUDE_STDLIB ON)
else()
  lat_enable_instrumentation(mode_b_pipeline EXCLUDE_STDLIB ON
    INCLUDE_NAMESPACES feed EXCLUDE_NAMESPACES feed::detail)
endif()

target_link_libraries(mode_b_pipeline PUBLIC lat::trace)
add_executable(mode_b_demo main.cpp)
target_link_libraries(mode_b_demo PRIVATE mode_b_pipeline)
