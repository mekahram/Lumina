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
  cmake_parse_arguments(PARSE_ARGV 1 LAT "" "EXCLUDE_STDLIB" "EXCLUDE_FILES")
  if(LAT_UNPARSED_ARGUMENTS OR LAT_KEYWORDS_MISSING_VALUES)
    message(FATAL_ERROR "lat_enable_instrumentation(${target}): expected EXCLUDE_STDLIB ON|OFF or EXCLUDE_FILES path...")
  endif()
  if(NOT DEFINED LAT_EXCLUDE_STDLIB)
    set(LAT_EXCLUDE_STDLIB "${LAT_INSTRUMENT_EXCLUDE_STDLIB}")
  elseif(NOT LAT_EXCLUDE_STDLIB MATCHES "^(ON|OFF)$")
    message(FATAL_ERROR "EXCLUDE_STDLIB must be ON or OFF")
  endif()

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
    # One opt-in per final image. No per-call symbol lookups in the hooks.
    get_target_property(filter lat::instrument LAT_STDLIB_FILTER)
    if(kind STREQUAL "STATIC_LIBRARY")
      # A constructor alone would not pull an archive member into the executable.
      target_sources(${target} INTERFACE "${filter}")
    else()
      target_sources(${target} PRIVATE "${filter}")
    endif()
    message(STATUS "lat: ${target} filters std:: at report time; compiler hooks are still active")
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
