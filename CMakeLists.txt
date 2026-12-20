cmake_minimum_required(VERSION 3.16)
project(lat CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# Header-only kütüphane: derlenecek bir şey yok, sadece include yolu.
add_library(lat INTERFACE)
target_include_directories(lat INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

foreach(ex clock_demo histogram_demo overhead_demo)
  add_executable(${ex} examples/${ex}.cpp)
  target_link_libraries(${ex} PRIVATE lat)
endforeach()

enable_testing()
add_executable(test_clock tests/test_clock.cpp)
target_link_libraries(test_clock PRIVATE lat)
add_test(NAME clock COMMAND test_clock)

# Aynı testin chrono arka ucuyla çalışan kopyası (her platformda yedek yol test edilsin).
add_executable(test_clock_chrono tests/test_clock.cpp)
target_link_libraries(test_clock_chrono PRIVATE lat)
target_compile_definitions(test_clock_chrono PRIVATE LAT_FORCE_CHRONO)
add_test(NAME clock_chrono COMMAND test_clock_chrono)

add_executable(test_histogram tests/test_histogram.cpp)
target_link_libraries(test_histogram PRIVATE lat)
add_test(NAME histogram COMMAND test_histogram)

add_executable(test_overhead tests/test_overhead.cpp)
target_link_libraries(test_overhead PRIVATE lat)
add_test(NAME overhead COMMAND test_overhead)
