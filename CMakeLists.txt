cmake_minimum_required(VERSION 3.16)
project(lat VERSION 0.1.0 LANGUAGES CXX)

find_package(Threads REQUIRED)
include(CheckIncludeFileCXX)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(LAT_IS_TOP_LEVEL ON)
  if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
  endif()
else()
  set(LAT_IS_TOP_LEVEL OFF)
endif()

check_include_file_cxx(dlfcn.h LAT_HAS_DLFCN_H)
check_include_file_cxx(symLib.h LAT_HAS_SYMLIB_H)
if(LAT_HAS_DLFCN_H OR LAT_HAS_SYMLIB_H)
  set(LAT_INSTRUMENT_DEFAULT ON)
else()
  set(LAT_INSTRUMENT_DEFAULT OFF)
endif()

option(LAT_BUILD_INSTRUMENT "Build Mod B (-finstrument-functions) runtime library" ${LAT_INSTRUMENT_DEFAULT})
option(LAT_BUILD_TRACE "Build bounded trace recording sessions" ${LAT_BUILD_INSTRUMENT})
option(LAT_REALTIME_SAFE "Require pre-registered trace threads and bypass legacy hooks" OFF)
if(LAT_REALTIME_SAFE)
  set(LAT_BUILD_TRACE ON)
endif()
option(LAT_BUILD_EXAMPLES "Build lat example binaries" ${LAT_IS_TOP_LEVEL})
option(LAT_BUILD_TESTS "Build lat unit tests" ${LAT_IS_TOP_LEVEL})
option(LAT_INSTALL "Generate install target for lat" ${LAT_IS_TOP_LEVEL})

# Header-only kütüphane: derlenecek bir şey yok, sadece include yolu ve C++17 gereksinimi.
add_library(lat INTERFACE)
add_library(lat::lat ALIAS lat)
target_compile_features(lat INTERFACE cxx_std_17)
target_include_directories(lat INTERFACE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
target_link_libraries(lat INTERFACE Threads::Threads)

if(CMAKE_SYSTEM_NAME STREQUAL "VxWorks")
  include(CheckCXXSourceCompiles)
  function(_lat_check_vx_reservation)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    set(CMAKE_REQUIRED_INCLUDES "${CMAKE_CURRENT_SOURCE_DIR}/include")
    check_cxx_source_compiles([=[
      #define LAT_VXWORKS_CPU_RESERVATION 1
      #include <lat/cpu_reservation.hpp>
      #ifndef LAT_VXWORKS_HAS_CPU_INDEX
      #error Requires VxWorks SMP kernel headers
      #endif
      int main() { return lat::reserve_cpu(1) ? 0 : 1; }
    ]=] LAT_HAS_VX_RESERVATION)
  endfunction()
  _lat_check_vx_reservation()
  if(LAT_HAS_VX_RESERVATION)
    target_compile_definitions(lat INTERFACE LAT_VXWORKS_CPU_RESERVATION=1)
  endif()
endif()

if(LAT_BUILD_TRACE)
  add_library(lat_trace STATIC src/trace.cpp src/trace_export.cpp)
  add_library(lat::trace ALIAS lat_trace)
  set_target_properties(lat_trace PROPERTIES EXPORT_NAME trace POSITION_INDEPENDENT_CODE ON)
  target_link_libraries(lat_trace PUBLIC lat)
  target_compile_definitions(lat_trace INTERFACE LAT_TRACE_SCOPES)
  if(LAT_REALTIME_SAFE)
    target_compile_definitions(lat_trace PUBLIC LAT_REALTIME_SAFE)
  endif()
endif()

# --- Mod B: -finstrument-functions kancaları (opsiyonel) --------------------
# Bu kütüphanenin KENDİSİ enstrümante edilmeden derlenir.
if(LAT_BUILD_INSTRUMENT)
  set(LAT_INSTRUMENT_MAX_THREADS "0" CACHE STRING "Classic Mode B worker slots (0 = unlimited)")
  if(NOT LAT_INSTRUMENT_MAX_THREADS MATCHES "^(0|[1-9][0-9]*)$")
    message(FATAL_ERROR "LAT_INSTRUMENT_MAX_THREADS must be a nonnegative integer")
  endif()
  add_library(lat_instrument STATIC src/instrument.cpp src/symbols.cpp)
  target_compile_definitions(lat_instrument PRIVATE LAT_INSTRUMENT_MAX_THREADS=${LAT_INSTRUMENT_MAX_THREADS})
  add_library(lat::instrument ALIAS lat_instrument)
  set_target_properties(lat_instrument PROPERTIES
    EXPORT_NAME instrument
    POSITION_INDEPENDENT_CODE ON
    LAT_HEADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include/lat"
    LAT_REPORT_FILTER "${CMAKE_CURRENT_SOURCE_DIR}/cmake/latReportFilter.cpp.in"
  )
  target_link_libraries(lat_instrument PUBLIC lat)
  if(NOT CMAKE_SYSTEM_NAME STREQUAL "VxWorks" AND CMAKE_DL_LIBS)
    target_link_libraries(lat_instrument PUBLIC ${CMAKE_DL_LIBS})
  endif()

  if(LAT_BUILD_TRACE)
    target_link_libraries(lat_instrument PRIVATE lat_trace)
    target_compile_definitions(lat_instrument PRIVATE LAT_HAS_TRACE)
  endif()
  include(cmake/latInstrumentation.cmake)
  if(NOT LAT_CAN_INSTRUMENT_AFTER_INLINING)
    target_compile_definitions(lat_instrument PRIVATE LAT_INLINE_HOOKS)
  endif()
endif()

# --- Kurulum ve find_package(lat CONFIG REQUIRED) paketi ---------------------
if(LAT_INSTALL)
  set(LAT_INSTALL_CMAKEDIR "${CMAKE_INSTALL_LIBDIR}/cmake/lat")
  set(LAT_INSTALL_TOOLSDIR "${CMAKE_INSTALL_DATADIR}/lat/tools")

  set(_lat_install_targets lat)
  if(LAT_BUILD_TRACE)
    list(APPEND _lat_install_targets lat_trace)
  endif()
  if(LAT_BUILD_INSTRUMENT)
    list(APPEND _lat_install_targets lat_instrument)
  endif()

  install(TARGETS ${_lat_install_targets}
    EXPORT latTargets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  )
  install(DIRECTORY include/lat
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
  )
  install(FILES
    tools/plot_profile.py
    tools/resolve_symbols.py
    tools/source_correlation.py
    tools/html_report.py
    tools/flamegraph.py
    tools/trace_report.py
    tools/check_regression.py
    tools/serve_profile.py
    tools/sample_profile.py
    tools/trace.html
    tools/timeline.html
    tools/source_view.js
    DESTINATION ${LAT_INSTALL_TOOLSDIR}
  )
  install(EXPORT latTargets
    FILE latTargets.cmake
    NAMESPACE lat::
    DESTINATION ${LAT_INSTALL_CMAKEDIR}
  )
  configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/latConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/latConfig.cmake
    INSTALL_DESTINATION ${LAT_INSTALL_CMAKEDIR}
    PATH_VARS CMAKE_INSTALL_INCLUDEDIR LAT_INSTALL_TOOLSDIR
  )
  write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/latConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMajorVersion
  )
  install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/latConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/latConfigVersion.cmake
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/latInstrumentation.cmake
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/latReportFilter.cpp.in
    DESTINATION ${LAT_INSTALL_CMAKEDIR}
  )
endif()

# --- Örnekler -------------------------------------------------------------
if(LAT_BUILD_EXAMPLES)
  foreach(ex clock_demo histogram_demo overhead_demo bench_demo co_demo batch_demo timeseries_demo timepoint_demo)
    add_executable(${ex} examples/${ex}.cpp)
    target_link_libraries(${ex} PRIVATE lat)
  endforeach()

  if(LAT_BUILD_TRACE)
    add_executable(trace_demo examples/trace_demo.cpp)
    target_link_libraries(trace_demo PRIVATE lat::trace)
  endif()

  # Aynı kod, iki mod:
  add_executable(profile_demo_scope examples/profile_demo.cpp)
  target_link_libraries(profile_demo_scope PRIVATE lat)

  if(LAT_BUILD_INSTRUMENT)
    if(LAT_BUILD_TRACE)
      add_subdirectory(examples/mode_b)
      set_target_properties(mode_b_demo PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
    endif()
    add_executable(profile_demo_instr examples/profile_demo.cpp)
    target_compile_definitions(profile_demo_instr PRIVATE LAT_DISABLE)
    lat_enable_instrumentation(profile_demo_instr)
  endif()
endif()

# --- Testler --------------------------------------------------------------
if(LAT_BUILD_TESTS)
  enable_testing()

  find_package(Doxygen QUIET)
  if(DOXYGEN_FOUND)
    set(DOXYGEN_GENERATE_LATEX NO)
    set(DOXYGEN_EXTRACT_ALL YES)
    set(DOXYGEN_EXCLUDE_PATTERNS "*/detail/*")
    set(DOXYGEN_EXCLUDE_SYMBOLS "lat::detail" "lat::profiler::detail")
    set(DOXYGEN_QUIET YES)
    doxygen_add_docs(lat_api_docs "${CMAKE_CURRENT_SOURCE_DIR}/include/lat")
  endif()

  # Compile each installed public header as the only include in its own TU.
  file(GLOB _lat_public_headers CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}/include"
       "${CMAKE_CURRENT_SOURCE_DIR}/include/lat/*.hpp")
  add_library(lat_check_headers OBJECT EXCLUDE_FROM_ALL)
  target_link_libraries(lat_check_headers PRIVATE lat)
  foreach(header IN LISTS _lat_public_headers)
    get_filename_component(stem "${header}" NAME_WE)
    set(probe "${CMAKE_CURRENT_BINARY_DIR}/header-tests/${stem}.cpp")
    file(GENERATE OUTPUT "${probe}" CONTENT "#include <${header}>\n")
    target_sources(lat_check_headers PRIVATE "${probe}")
  endforeach()

  if(NOT CMAKE_SYSTEM_NAME STREQUAL "VxWorks")
    add_executable(test_cpu_reservation tests/test_cpu_reservation.cpp)
    target_link_libraries(test_cpu_reservation PRIVATE lat)
    add_test(NAME cpu_reservation COMMAND test_cpu_reservation)
  endif()
  # Limit syscall substitution to these test executables. No privileged
  # cgroup or perf access is needed on shared Linux runners.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang)$")
    foreach(t linux_reservation linux_counters)
      add_executable(test_${t} tests/test_${t}.cpp)
      target_link_libraries(test_${t} PRIVATE lat)
      add_test(NAME ${t} COMMAND test_${t})
    endforeach()
    target_link_options(test_linux_reservation PRIVATE "LINKER:--wrap=fstatfs" "LINKER:--wrap=write")
    target_link_options(test_linux_counters PRIVATE "LINKER:--wrap=syscall" "LINKER:--wrap=ioctl")
  endif()
  foreach(t clock cpu histogram overhead scope nested export bench rate timeseries timepoint)
    add_executable(test_${t} tests/test_${t}.cpp)
    target_link_libraries(test_${t} PRIVATE lat)
    add_test(NAME ${t} COMMAND test_${t})
  endforeach()

  foreach(t clock timepoint)
    add_executable(test_${t}_chrono tests/test_${t}.cpp)
    target_link_libraries(test_${t}_chrono PRIVATE lat)
    target_compile_definitions(test_${t}_chrono PRIVATE LAT_FORCE_CHRONO)
    add_test(NAME ${t}_chrono COMMAND test_${t}_chrono)
  endforeach()

  if(TARGET mode_b_demo)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mode-b-output")
    add_test(NAME mode_b_demo COMMAND mode_b_demo)
    set_tests_properties(mode_b_demo PROPERTIES
      WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/mode-b-output"
      FIXTURES_SETUP mode_b_capture)
  endif()
  if(LAT_BUILD_TRACE)
    add_executable(test_metrics tests/test_metrics.cpp)
    target_link_libraries(test_metrics PRIVATE lat::trace)
    add_test(NAME metrics COMMAND test_metrics)
    add_executable(test_release tests/test_release.cpp)
    target_link_libraries(test_release PRIVATE lat::trace)
    add_test(NAME release_timing COMMAND test_release)
    add_executable(test_trace tests/test_trace.cpp)
    target_link_libraries(test_trace PRIVATE lat::trace)
    add_test(NAME trace COMMAND test_trace)
    add_executable(test_trace_limits tests/test_trace_limits.cpp)
    target_link_libraries(test_trace_limits PRIVATE lat::trace)
    add_test(NAME trace_limits COMMAND test_trace_limits)
    add_executable(test_trace_recovery tests/test_trace_recovery.cpp)
    target_link_libraries(test_trace_recovery PRIVATE lat::trace)
    add_test(NAME trace_recovery COMMAND test_trace_recovery)
    if(LAT_BUILD_INSTRUMENT)
      add_executable(test_trace_hooks tests/test_trace_hooks.cpp)
      lat_enable_instrumentation(test_trace_hooks EXCLUDE_STDLIB ON EXCLUDE_NAMESPACES hidden)
      add_test(NAME trace_hooks COMMAND test_trace_hooks)
    endif()
  endif()

  # Mod B (-finstrument-functions) testi.
  if(LAT_BUILD_INSTRUMENT AND NOT LAT_REALTIME_SAFE)
    add_executable(test_instrument_recovery tests/test_instrument_recovery.cpp)
    target_link_libraries(test_instrument_recovery PRIVATE lat::instrument)
    add_test(NAME instrument_recovery COMMAND test_instrument_recovery)
    if(TARGET test_linux_reservation AND LAT_HAS_DLFCN_H)
      add_executable(test_linux_symbols tests/test_linux_symbols.cpp)
      target_link_libraries(test_linux_symbols PRIVATE lat::instrument)
      target_link_options(test_linux_symbols PRIVATE "LINKER:--wrap=dladdr")
      add_test(NAME linux_symbols COMMAND test_linux_symbols)
    endif()
    add_executable(test_calibration tests/test_calibration.cpp)
    target_link_libraries(test_calibration PRIVATE lat::instrument)
    add_test(NAME calibration_isolation COMMAND test_calibration)
    add_executable(test_instrument_filters tests/test_instrument_filters.cpp tests/consumer/work.cpp)
    target_compile_options(test_instrument_filters PRIVATE -O0)
    lat_enable_instrumentation(test_instrument_filters EXCLUDE_STDLIB ON
      INCLUDE_NAMESPACES engine trading EXCLUDE_NAMESPACES engine::detail fmt)
    add_test(NAME instrument_filters COMMAND test_instrument_filters)
    add_executable(test_instrument tests/test_instrument.cpp)
    target_link_libraries(test_instrument PRIVATE lat)
    lat_enable_instrumentation(test_instrument)
    if(LAT_INSTRUMENT_MAX_THREADS STREQUAL "1")
      target_compile_definitions(test_instrument PRIVATE LAT_TEST_SINGLE_SLOT)
    endif()
    add_test(NAME instrument COMMAND test_instrument)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
      set_tests_properties(instrument PROPERTIES ENVIRONMENT "LAT_PIN_CPU=current")
    endif()

    set(_lat_wrapper_dir "")
    if(CMAKE_CXX_COMPILER_ID MATCHES "^(AppleClang|Clang)$" AND LAT_INSTRUMENT_CLANG_STDLIB_WRAPPERS
       AND NOT LAT_CAN_EXCLUDE_INSTRUMENT_FILES)
      _lat_clang_stdlib_wrappers(_lat_wrapper_dir)
    endif()
    if(_lat_wrapper_dir)
      foreach(mode IN ITEMS ON OFF)
        add_library(vector_probe_${mode} STATIC tests/vector_probe.cpp)
        target_compile_options(vector_probe_${mode} PRIVATE -O0)
        lat_enable_instrumentation(vector_probe_${mode} EXCLUDE_STDLIB ${mode})
        # Link the instrumented object directly to our hook counter, bypassing
        # both the report filter and the regular instrumentation runtime.
        add_executable(test_hooks_${mode} tests/test_hooks.cpp $<TARGET_OBJECTS:vector_probe_${mode}>)
        target_link_libraries(test_hooks_${mode} PRIVATE lat)
        add_test(NAME clang_stdlib_${mode} COMMAND test_hooks_${mode} ${mode})
      endforeach()
    endif()
  endif()

  # Görselleştirme / HTML rapor betiği testi (Python varsa, matplotlib gerektirmez).
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_FOUND)
    if(TARGET timepoint_demo)
      add_test(NAME timepoint_reports COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_timepoint_reports.py" "$<TARGET_FILE:timepoint_demo>")
    endif()
    if(TARGET mode_b_demo)
      add_test(NAME mode_b_capture COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_mode_b_demo.py"
        "${CMAKE_CURRENT_BINARY_DIR}/mode-b-output")
      set_tests_properties(mode_b_capture PROPERTIES FIXTURES_REQUIRED mode_b_capture)
      add_test(NAME mode_b_reports COMMAND Python3::Interpreter
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/mode_b/run.py"
        --app "$<TARGET_FILE:mode_b_demo>" --runs 2 --out "${CMAKE_CURRENT_BINARY_DIR}/mode-b-reports")
    endif()
    add_test(NAME trace_reports COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_reports.py)
    add_test(NAME plot_tools COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_plot.py)
    add_test(NAME source_correlation COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_source_correlation.py)
    add_test(NAME resolve_symbols COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_resolve_symbols.py)
  endif()
endif()
