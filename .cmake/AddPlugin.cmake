# src/plugins/CMakeLists.txt uses `musikcube_visit_plugin()` to enter each
# plugin directory. that directory checks its dependencies, then calls
# `musikcube_add_plugin()` with its target name and sources if it can build.
# it can then link the target to any libraries specific to that plugin.

# apply the SDK contract to an existing target. the host loads mc_plugin_get_api
# to obtain the plugin's function tables. test fixtures also use this helper
# so they can exercise the same entry point without joining the runtime package.
function(musikcube_apply_plugin_abi target)
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/include")
    target_compile_definitions(${target} PRIVATE MC_BUILDING_PLUGIN)

    set_target_properties(${target} PROPERTIES
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON)
    musikcube_restrict_exports(${target} mc_plugin_get_api)
endfunction()

function(windows_configure_plugin target)
    target_link_libraries(${target} PRIVATE musikcube_windows)
    windows_project_sources(${target})

    # preserve the GUI subsystem in the PE headers of these DLLs.
    set(gui_subsystem_plugins
        directsoundout gmedecoder nullout supereqdsp taglib_plugin
        wasapiout win32gdivis win32globalhotkeys)
    if(target IN_LIST gui_subsystem_plugins)
        target_link_options(${target} PRIVATE /SUBSYSTEM:WINDOWS)
    endif()
endfunction()

# create a production plugin and register it for the runtime build. SAMPLE
# includes a Windows plugin in developer builds and omits it from SDK installs.
function(musikcube_add_plugin target)
    cmake_parse_arguments(PLUGIN "SAMPLE" "" "" ${ARGN})

    # musikcore loads plugins at runtime on every platform. these target types
    # preserve the existing build outputs: plugin DLLs on Windows and shared
    # libraries on Unix. on macOS the plugin registry scans for .dylib files.
    if(WIN32)
        add_library(${target} MODULE ${PLUGIN_UNPARSED_ARGUMENTS})
        windows_configure_plugin(${target})
    else()
        add_library(${target} SHARED ${PLUGIN_UNPARSED_ARGUMENTS})
    endif()

    musikcube_apply_plugin_abi(${target})

    # $ORIGIN is the installed plugin directory. the core lives one level up,
    # and standalone builds place bundled dependencies in lib/ beside the core.
    if(MUSIKCUBE_PLUGIN_RPATH)
        set_target_properties(${target} PROPERTIES INSTALL_RPATH "${MUSIKCUBE_PLUGIN_RPATH}")
    endif()

    # building either frontend must also build its plugins. the Windows frontends
    # share the musikcube_runtime target, which stages their runnable directory.
    if(WIN32)
        add_dependencies(musikcube_runtime ${target})
        if(NOT PLUGIN_SAMPLE)
            install(TARGETS ${target} RUNTIME DESTINATION bin/plugins COMPONENT musikcorePlugins
                LIBRARY DESTINATION bin/plugins COMPONENT musikcorePlugins)
        endif()
    else()
        add_dependencies(musikcube ${target})
        add_dependencies(musikcubed ${target})
        if(TARGET musikcube-appkit)
            add_dependencies(musikcube-appkit ${target})
        endif()
    endif()

    # the Unix install rules use this list to install the enabled plugins and
    # generate the plugin manifest used by the archive build.
    set_property(GLOBAL APPEND PROPERTY MUSIKCUBE_RUNTIME_PLUGINS ${target})
    message(STATUS "[add-plugin] ${BoldGreen}added ${target}${ColorReset}")
endfunction()

function(musikcube_visit_plugin directory)
    # a directory can return early when a dependency is missing, and its name
    # can differ from the target it creates. checking whether registration added
    # an entry lets us report a skip without guessing the target name.
    get_property(before GLOBAL PROPERTY MUSIKCUBE_RUNTIME_PLUGINS)
    add_subdirectory(${directory})
    get_property(after GLOBAL PROPERTY MUSIKCUBE_RUNTIME_PLUGINS)
    if("${before}" STREQUAL "${after}")
        message(STATUS "[add-plugin] ${BoldRed}skipped ${directory}${ColorReset}")
    endif()
endfunction()
