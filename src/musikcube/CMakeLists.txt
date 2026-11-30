include(Sources.cmake)

if(WIN32)
  include(WindowsFrontend.cmake)
else()
  include(UnixFrontend.cmake)
endif()
