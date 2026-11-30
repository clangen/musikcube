if (APPLE)
  find_library(APP_KIT_LIBRARY AppKit)
  find_library(CARBON_LIBRARY Carbon)
  mark_as_advanced(APP_KIT_LIBRARY CARBON_LIBRARY)

  musikcube_add_plugin(macosmediakeys
    plugin.mm
    NSObject+SPInvocationGrabbing.m
    SPMediaKeyTap.m
  )

  target_compile_features(macosmediakeys PRIVATE cxx_std_20)
  target_link_libraries(macosmediakeys musikcore ${APP_KIT_LIBRARY} ${CARBON_LIBRARY})
endif()