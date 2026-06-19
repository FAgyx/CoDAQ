find_package(Qt5 REQUIRED COMPONENTS Widgets)

set(GUI_SOURCES
  src/euRun.cxx
  src/euRun.cc
  src/CalvisionConfTab.cc
  src/CalvisionDeviceTab.cc
  src/CalvisionDrsTab.cc
  src/CalvisionFersTab.cc
  src/CalvisionLogTab.cc
  src/CalvisionMonitorTab.cc
  src/LogCollectorModel.cc
  src/RunControlModel.cc
  src/scanHelper.cc)

qt5_wrap_ui(GUI_UI_SOURCES ui/euRun.ui)
qt5_wrap_cpp(GUI_MOC_SOURCES
  include/euRun.hh
  include/CalvisionLogTab.hh
  include/CalvisionMonitorTab.hh
  include/LogCollectorModel.hh
  include/RunControlModel.hh)

add_executable(euRun
  ${GUI_SOURCES}
  ${GUI_UI_SOURCES}
  ${GUI_MOC_SOURCES})
target_include_directories(euRun
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(euRun PRIVATE eudaq_core Qt5::Widgets)

install(TARGETS euRun RUNTIME DESTINATION bin)

