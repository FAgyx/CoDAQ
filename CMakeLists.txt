cmake_minimum_required(VERSION 3.20)

project(coDAQ VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "coDAQ currently supports Linux only")
endif()

add_compile_definitions(
  EUDAQ_PLATFORM=PF_LINUX
  EUDAQ_FUNC=__PRETTY_FUNCTION__)

set(CMAKE_BUILD_RPATH "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_INSTALL_RPATH "$ORIGIN/../lib")
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)

find_package(Threads REQUIRED)

configure_file(
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/Config.hh.in"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/eudaq/Config.hh"
  @ONLY)

add_subdirectory(core)
add_subdirectory(apps)
add_subdirectory(gui)
add_subdirectory(devices/calvision)

install(DIRECTORY config/ DESTINATION share/codaq/config)

