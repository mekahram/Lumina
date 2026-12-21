include(CheckCXXCompilerFlag)
check_cxx_compiler_flag(-finstrument-functions-after-inlining LAT_HAS_AFTER_INLINING)

# Keep the source-tree and installed helpers identical. Read the header path
# from the target so callers in a parent directory also work on CMake 3.16.
function(lat_enable_instrumentation target)
  if(LAT_HAS_AFTER_INLINING)
    target_compile_options(${target} PRIVATE -finstrument-functions-after-inlining)
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    get_target_property(_lat_headers lat::instrument LAT_HEADER_DIR)
    target_compile_options(${target} PRIVATE -finstrument-functions
      "-finstrument-functions-exclude-file-list=/usr/include,/usr/lib,${_lat_headers}")
  else()
    target_compile_options(${target} PRIVATE -finstrument-functions)
  endif()
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "VxWorks")
    set_target_properties(${target} PROPERTIES ENABLE_EXPORTS ON)
  endif()
  target_link_libraries(${target} PRIVATE lat::instrument)
endfunction()
