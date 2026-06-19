file(GLOB CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cc")

add_library(eudaq_core SHARED ${CORE_SOURCES})
target_compile_definitions(eudaq_core PRIVATE EUDAQ_CORE_EXPORTS)
target_include_directories(eudaq_core
  PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/generated>
    $<INSTALL_INTERFACE:include>
  PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include/eudaq)
target_link_libraries(eudaq_core
  PRIVATE
    Threads::Threads
    ${CMAKE_DL_LIBS})

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_link_libraries(eudaq_core PRIVATE stdc++fs)
endif()

set_target_properties(eudaq_core PROPERTIES
  VERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}
  SOVERSION ${PROJECT_VERSION_MAJOR})

install(TARGETS eudaq_core
  RUNTIME DESTINATION bin
  LIBRARY DESTINATION lib
  ARCHIVE DESTINATION lib)
install(DIRECTORY include/eudaq DESTINATION include)
install(FILES "${CMAKE_BINARY_DIR}/generated/eudaq/Config.hh"
  DESTINATION include/eudaq)
