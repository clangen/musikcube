# C SDK plugins expose mc_plugin_get_api. the host reaches individual
# factories through that function, so their symbols can stay private.
function(musikcube_configure_c_plugin target)
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(${target} PRIVATE MC_BUILDING_PLUGIN)
    set_target_properties(${target} PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    musikcube_restrict_exports(${target} mc_plugin_get_api)
endfunction()

function(musikcube_add_c_plugin target)
    add_library(${target} SHARED ${ARGN})
    musikcube_configure_c_plugin(${target})
endfunction()

function(add_plugin plugin_dir plugin_name)
    add_subdirectory(${plugin_dir})
    if(TARGET ${plugin_name})
        # plugins resolve the core beside the executable and vendor libraries under lib/.
        if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
            set_target_properties(${plugin_name} PROPERTIES INSTALL_RPATH "$ORIGIN:$ORIGIN/..:$ORIGIN/../lib")
        endif()
        set_property(GLOBAL APPEND PROPERTY MUSIKCUBE_RUNTIME_PLUGINS ${plugin_name})
        message(STATUS "[add-plugin] ${BoldGreen}added ${plugin_name}${ColorReset}")
        add_dependencies(musikcube ${plugin_name})
        add_dependencies(musikcubed ${plugin_name})
    else()
        message(STATUS "[add-plugin] ${BoldRed}skipped ${plugin_name}${ColorReset}")
    endif()
endfunction()
