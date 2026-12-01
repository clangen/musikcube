# use paths relative to the loaded binary on platforms whose loader expands $ORIGIN.
if(CMAKE_SHARED_LIBRARY_RPATH_ORIGIN_TOKEN STREQUAL "$ORIGIN")
  set(CMAKE_INSTALL_RPATH "$ORIGIN;$ORIGIN/lib/")
  set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)

  # plugins live beside their private libraries and one directory below the core.
  set(MUSIKCUBE_PLUGIN_RPATH "$ORIGIN;$ORIGIN/..;$ORIGIN/../lib")
endif()
