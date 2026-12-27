add_subdirectory(tui)

if(MUSIKCUBE_BUILD_NATIVE_APP)
    add_library(musikcore::musikcore ALIAS musikcore)

    if(APPLE)
        add_subdirectory(appkit "${CMAKE_BINARY_DIR}/build/native-appkit")
    elseif(WIN32)
        add_subdirectory(winapi)
    endif()
endif()
