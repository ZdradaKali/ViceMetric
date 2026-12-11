cmake_minimum_required(VERSION 3.16)
project(ViceMetric VERSION 0.3.0 LANGUAGES CXX)

# ViceHook plugin (.asi = x64 DLL). Builds with MSVC (Visual Studio 2019+)
# or MinGW-w64. No dependencies: ViceHook.dll is resolved at load time.

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "ViceMetric must be built for x64")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(ViceMetric SHARED
  src/main.cpp
  src/inline_hook.cpp
)

set_target_properties(ViceMetric PROPERTIES
  PREFIX ""
  SUFFIX ".asi"
  OUTPUT_NAME "ViceMetric"
)

target_compile_definitions(ViceMetric PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)

if(MSVC)
  target_compile_options(ViceMetric PRIVATE /W4 /utf-8 /GS)
  set_property(TARGET ViceMetric PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
  target_compile_options(ViceMetric PRIVATE -Wall -Wextra -O2)
  target_link_options(ViceMetric PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Copy ViceMetric.ini next to the .asi
add_custom_command(TARGET ViceMetric POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_CURRENT_SOURCE_DIR}/ViceMetric.ini $<TARGET_FILE_DIR:ViceMetric>/ViceMetric.ini)
