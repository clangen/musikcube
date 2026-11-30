musikcube_add_plugin(nullout
  plugin.cpp
)

target_compile_features(nullout PRIVATE cxx_std_17)

target_link_libraries(nullout PRIVATE Threads::Threads)
