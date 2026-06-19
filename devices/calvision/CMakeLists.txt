set(CODAQ_LOCAL_PREFIX "$ENV{HOME}/local_install")

find_path(CAEN_INCLUDE_DIR CAENDigitizer.h
  HINTS "${CAEN_PREFIX}/include"
  PATHS
    "${CODAQ_LOCAL_PREFIX}/include"
    /usr/include
    /usr/local/include)

find_library(CAEN_DIGI_LIBRARY NAMES CAENDigitizer
  HINTS "${CAEN_PREFIX}/lib" "${CAEN_PREFIX}/lib64"
  PATHS
    "${CODAQ_LOCAL_PREFIX}/lib"
    /usr/lib
    /usr/lib64
    /usr/lib/x86_64-linux-gnu
    /usr/local/lib)
find_library(CAEN_COMM_LIBRARY NAMES CAENComm
  HINTS "${CAEN_PREFIX}/lib" "${CAEN_PREFIX}/lib64"
  PATHS
    "${CODAQ_LOCAL_PREFIX}/lib"
    /usr/lib
    /usr/lib64
    /usr/lib/x86_64-linux-gnu
    /usr/local/lib)
find_library(CAEN_VME_LIBRARY NAMES CAENVME
  HINTS "${CAEN_PREFIX}/lib" "${CAEN_PREFIX}/lib64"
  PATHS
    "${CODAQ_LOCAL_PREFIX}/lib"
    /usr/lib
    /usr/lib64
    /usr/lib/x86_64-linux-gnu
    /usr/local/lib)
find_path(LIBUSB_INCLUDE_DIR libusb.h
  PATHS /usr/include/libusb-1.0 /usr/local/include/libusb-1.0)
find_library(LIBUSB_LIBRARY NAMES usb-1.0 libusb-1.0
  PATHS /usr/lib /usr/lib64 /lib64 /usr/local/lib)

if(NOT CAEN_INCLUDE_DIR OR
   NOT CAEN_DIGI_LIBRARY OR
   NOT CAEN_COMM_LIBRARY OR
   NOT CAEN_VME_LIBRARY)
  message(FATAL_ERROR
    "Missing CAEN headers/libraries. Install them under ~/local_install or "
    "configure with -DCAEN_PREFIX=/path/to/caen.")
endif()
if(NOT LIBUSB_INCLUDE_DIR OR NOT LIBUSB_LIBRARY)
  message(FATAL_ERROR "Missing libusb-1.0 development files")
endif()

set(FERS_VENDOR_DIR "${PROJECT_SOURCE_DIR}/vendor/caen-fers")
set(DRS_VENDOR_DIR "${PROJECT_SOURCE_DIR}/vendor/caen-wavedump")
set(COMPAT_DIR "${PROJECT_SOURCE_DIR}/vendor/compat")

set(VENDOR_SOURCES
  "${FERS_VENDOR_DIR}/src/FERS_LLeth.c"
  "${FERS_VENDOR_DIR}/src/FERS_LLtdl.c"
  "${FERS_VENDOR_DIR}/src/FERS_LLusb.cpp"
  "${FERS_VENDOR_DIR}/src/FERS_MultiPlatform.c"
  "${FERS_VENDOR_DIR}/src/FERS_adapters.c"
  "${FERS_VENDOR_DIR}/src/FERS_configure.c"
  "${FERS_VENDOR_DIR}/src/FERS_configure_5202.c"
  "${FERS_VENDOR_DIR}/src/FERS_configure_5203.c"
  "${FERS_VENDOR_DIR}/src/FERS_configure_5204.c"
  "${FERS_VENDOR_DIR}/src/FERS_paramparser.c"
  "${FERS_VENDOR_DIR}/src/FERS_readout.c"
  "${FERS_VENDOR_DIR}/src/FERSlib.c"
  "${DRS_VENDOR_DIR}/src/WDconfig.c"
  "${DRS_VENDOR_DIR}/src/WDplot.c"
  "${DRS_VENDOR_DIR}/src/WaveDump.c"
  "${DRS_VENDOR_DIR}/src/X742CorrectionRoutines.c"
  "${DRS_VENDOR_DIR}/src/fft.c"
  "${DRS_VENDOR_DIR}/src/flash.c"
  "${DRS_VENDOR_DIR}/src/keyb.c"
  "${DRS_VENDOR_DIR}/src/spi.c")

add_library(codaq_vendor STATIC ${VENDOR_SOURCES})
target_compile_definitions(codaq_vendor PRIVATE LINUX)
target_include_directories(codaq_vendor
  PUBLIC
    "${FERS_VENDOR_DIR}/include"
    "${DRS_VENDOR_DIR}/include"
    "${COMPAT_DIR}/include"
    "${LIBUSB_INCLUDE_DIR}"
    "${CAEN_INCLUDE_DIR}")
target_link_libraries(codaq_vendor PRIVATE ${LIBUSB_LIBRARY})

set(CALVISION_SOURCES
  src/DRSProducer.cc
  src/DRS_EUDAQ.cc
  src/FERSProducer.cc
  src/FERS_EUDAQ.cc
  src/FERS_EUDAQ_shm.cc
  src/FERSDataCollector.cc)

add_library(eudaq_module_calvision SHARED ${CALVISION_SOURCES})
target_include_directories(eudaq_module_calvision
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${FERS_VENDOR_DIR}/include"
    "${DRS_VENDOR_DIR}/include"
    "${COMPAT_DIR}/include"
    "${CAEN_INCLUDE_DIR}")
target_link_libraries(eudaq_module_calvision
  PRIVATE
    eudaq_core
    codaq_vendor
    ${CAEN_DIGI_LIBRARY}
    ${CAEN_COMM_LIBRARY}
    ${CAEN_VME_LIBRARY})

install(TARGETS eudaq_module_calvision
  LIBRARY DESTINATION lib)

