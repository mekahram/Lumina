include(CheckCXXCompilerFlag)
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
    message(STATUS "lat: ${target} filters symbols at report time; compiler hooks are still active")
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
