include(CheckCXXCompilerFlag)
include(CheckCXXSourceCompiles)
# The probe has no profiling runtime. Linking an executable would reject
# supported flags on platforms without __cyg_profile_func_* in libc.
function(_lat_check_instrumentation_flags)
  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  check_cxx_compiler_flag(-finstrument-functions-after-inlining LAT_CAN_INSTRUMENT_AFTER_INLINING)
  check_cxx_compiler_flag("-finstrument-functions-exclude-file-list=lat_probe.hpp"
                          LAT_CAN_EXCLUDE_INSTRUMENT_FILES)
endfunction()
_lat_check_instrumentation_flags()

# Preserve the original GCC default. An explicit per-target setting wins.
option(LAT_INSTRUMENT_EXCLUDE_STDLIB "Exclude standard library frames in Mode B"
       ${LAT_CAN_EXCLUDE_INSTRUMENT_FILES})
set(LAT_INSTRUMENT_EXCLUDE_FILES "" CACHE STRING
    "Additional file name substrings to exclude from Mode B (semicolon-separated)")

option(LAT_INSTRUMENT_CLANG_STDLIB_WRAPPERS
       "Suppress Clang instrumentation while parsing standard C++ headers" ON)

function(_lat_clang_stdlib_wrappers out)
  # Reuse one set per build directory. Only opted-in targets get this path.
  get_property(wrappers DIRECTORY PROPERTY LAT_CLANG_STDLIB_DIR)
  set(${out} "${wrappers}" PARENT_SCOPE)
  if(wrappers)
    return()
  endif()

  set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
  set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -Werror=unknown-pragmas")
  check_cxx_source_compiles([=[
    #pragma clang attribute push(__attribute__((no_instrument_function)), apply_to = function)
    void lat_probe() {}
    #pragma clang attribute pop
  ]=] LAT_CAN_WRAP_CLANG_STDLIB)
  if(NOT LAT_CAN_WRAP_CLANG_STDLIB)
    return()
  endif()

  # Only forward headers installed in this toolchain. Inventing missing headers
  # (e.g. <format> on old SDKs) would change the result of __has_include.
  foreach(dir IN LISTS CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
    if(NOT EXISTS "${dir}/vector" OR NOT EXISTS "${dir}/type_traits" OR NOT EXISTS "${dir}/algorithm")
      continue()
    endif()
    file(GLOB headers LIST_DIRECTORIES false RELATIVE "${dir}" "${dir}/[a-z]*")
    list(FILTER headers INCLUDE REGEX "^[a-z][a-z0-9_]*$")
    # A changed SDK must not leave obsolete wrappers on the include path.
    string(SHA256 key "${dir};${headers}")
    string(SUBSTRING "${key}" 0 12 key)
    set(wrappers "${CMAKE_CURRENT_BINARY_DIR}/lat-stdlib-${key}")
    foreach(header IN LISTS headers)
      # No include guard: <cassert>, for instance, can be included repeatedly.
      file(GENERATE OUTPUT "${wrappers}/${header}" CONTENT
"#pragma clang system_header
#pragma clang attribute push(__attribute__((no_instrument_function)), apply_to = function)
#include_next <${header}>
#pragma clang attribute pop
")
    endforeach()
    set_property(DIRECTORY PROPERTY LAT_CLANG_STDLIB_DIR "${wrappers}")
    set(${out} "${wrappers}" PARENT_SCOPE)
    return()
  endforeach()
endfunction()

function(lat_enable_instrumentation target)
  cmake_parse_arguments(PARSE_ARGV 1 LAT "" "EXCLUDE_STDLIB"
    "EXCLUDE_FILES;EXCLUDE_NAMESPACES;INCLUDE_NAMESPACES")
  if(LAT_UNPARSED_ARGUMENTS OR LAT_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "lat_enable_instrumentation(${target}): invalid arguments or missing values: ${LAT_UNPARSED_ARGUMENTS} ${LAT_KEYWORDS_MISSING_VALUES}")
  endif()
  if(NOT DEFINED LAT_EXCLUDE_STDLIB)
    set(LAT_EXCLUDE_STDLIB "${LAT_INSTRUMENT_EXCLUDE_STDLIB}")
  elseif(NOT LAT_EXCLUDE_STDLIB MATCHES "^(ON|OFF)$")
    message(FATAL_ERROR "EXCLUDE_STDLIB must be ON or OFF")
  endif()

  foreach(ns IN LISTS LAT_INCLUDE_NAMESPACES LAT_EXCLUDE_NAMESPACES)
    if(NOT "${ns}" MATCHES "^[a-zA-Z_][a-zA-Z0-9_]*(::[a-zA-Z_][a-zA-Z0-9_]*)*$")
      message(FATAL_ERROR "lat: expected a namespace such as engine or engine::detail, got '${ns}'")
    endif()
  endforeach()
  list(JOIN LAT_INCLUDE_NAMESPACES "," includes)
  list(JOIN LAT_EXCLUDE_NAMESPACES "," excludes)
  set(hide_stdlib false)
  get_target_property(kind ${target} TYPE)
  set(files ${LAT_INSTRUMENT_EXCLUDE_FILES} ${LAT_EXCLUDE_FILES})
  if(LAT_CAN_EXCLUDE_INSTRUMENT_FILES)
    get_target_property(headers lat::instrument LAT_HEADER_DIR)
    list(APPEND files "${headers}")
    if(LAT_EXCLUDE_STDLIB)
      # Match both <prefix>/include/c++/<version> and multiarch c++ headers.
      # Do not accidentally suppress unrelated dependencies in /usr/include.
      list(APPEND files "/c++/")
    endif()
    list(REMOVE_DUPLICATES files)
    foreach(path IN LISTS files)
      if(path MATCHES ",")
        message(FATAL_ERROR "lat: file exclusions cannot contain commas: ${path}")
      endif()
    endforeach()
    list(JOIN files "," patterns)
    target_compile_options(${target} PRIVATE "-finstrument-functions-exclude-file-list=${patterns}")
  elseif(NOT "${files}" STREQUAL "")
    message(FATAL_ERROR "lat: ${CMAKE_CXX_COMPILER_ID} cannot use EXCLUDE_FILES. Compile these files in a separate target without lat_enable_instrumentation().")
  elseif(LAT_EXCLUDE_STDLIB)
    if(LAT_INSTRUMENT_CLANG_STDLIB_WRAPPERS AND CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|Clang)$")
      _lat_clang_stdlib_wrappers(wrappers)
      if(wrappers)
        target_include_directories(${target} SYSTEM BEFORE PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${wrappers}>")
        message(STATUS "lat: ${target} suppresses Clang hooks in standard C++ headers")
      else()
        message(STATUS "lat: ${target} cannot wrap standard headers, using report filtering only")
      endif()
    endif()
    # Implicit special members and precompiled headers can still carry hooks.
    set(hide_stdlib true)
  endif()

  if(hide_stdlib OR NOT "${includes}${excludes}" STREQUAL "")
    # Resolve symbols once per report, never in the per-call hooks.
    get_target_property(template lat::instrument LAT_REPORT_FILTER)
    set(filter "${CMAKE_CURRENT_BINARY_DIR}/lat-report-${target}.cpp")
    configure_file("${template}" "${filter}" @ONLY)
    if(kind STREQUAL "STATIC_LIBRARY")
      # A constructor alone would not pull an archive member into the executable.
      target_sources(${target} INTERFACE "${filter}")
    else()
      target_sources(${target} PRIVATE "${filter}")
    endif()
    message(STATUS "lat: ${target} filters remaining matching symbols at report time")
  endif()

  if(LAT_CAN_INSTRUMENT_AFTER_INLINING)
    target_compile_options(${target} PRIVATE -finstrument-functions-after-inlining)
  else()
    target_compile_options(${target} PRIVATE -finstrument-functions)
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND kind STREQUAL "STATIC_LIBRARY")
    # dladdr needs the final executable to export the library's symbols.
    target_link_options(${target} INTERFACE "LINKER:--export-dynamic")
  elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "VxWorks")
    set_target_properties(${target} PROPERTIES ENABLE_EXPORTS ON)
  endif()
  target_link_libraries(${target} PRIVATE lat::instrument)
endfunction()
