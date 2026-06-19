add_executable(euCliProducer euCliProducer.cxx)
target_link_libraries(euCliProducer PRIVATE eudaq_core Threads::Threads)

add_executable(euCliCollector euCliDataCollector.cxx)
target_link_libraries(euCliCollector PRIVATE eudaq_core Threads::Threads)

install(TARGETS euCliProducer euCliCollector
  RUNTIME DESTINATION bin)

