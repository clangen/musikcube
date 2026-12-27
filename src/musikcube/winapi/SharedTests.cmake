# these checks also run in the controls-only build, without musikcore.
function(wtl_test name)
    add_test(NAME ${name} COMMAND ${ARGN})
    set_tests_properties(${name} PROPERTIES LABELS "unit;winapi")
endfunction()

set(control_tests
    display-scale
    tab-strip
    list-position
    activity-log
    child-layout
    linear-layout
    buffered-paint
    frame
    labels
    dock-guide
    list-view
    list-view-model
    splitter
    animation
    menu
)

foreach(test IN LISTS control_tests)
    add_executable(wtl-${test}-test
        "${unit_tests}/shared/${test}.cpp"
        shared/controls.manifest
    )
    target_link_libraries(wtl-${test}-test PRIVATE wtl-shared)
    wtl_test(wtl-${test} wtl-${test}-test)
endforeach()

add_executable(wtl-shared-dock-test "${unit_tests}/shared/dock-tree.cpp")
target_link_libraries(wtl-shared-dock-test PRIVATE wtl-shared)
wtl_test(wtl-shared-dock-tree wtl-shared-dock-test)

# use the same clang-format executable locally and on CI.
stage_source(clang_format archive
    https://files.pythonhosted.org/packages/86/07/e5a31c0865e1e10d591c4e511e0db79873c0cf48bb62c3934543295b6f5a/clang_format-22.1.3-py2.py3-none-win_amd64.whl
    426453233bea583775542da9b859de6e088bf32b4f393527fc5b05bbc7d33ae3
)

set(clang_format "${clang_format_SOURCE_DIR}/clang_format/data/bin/clang-format.exe")
execute_process(COMMAND "${clang_format}" --version COMMAND_ERROR_IS_FATAL ANY)

file(GLOB_RECURSE format_sources CONFIGURE_DEPENDS
    shared/*.cpp
    shared/*.h
    "${unit_tests}/shared/*.cpp"
    demo/*.cpp
    demo/*.h
)

if(NOT MUSIKCUBE_WTL_SHARED_ONLY)
    file(GLOB_RECURSE app_sources CONFIGURE_DEPENDS
        app/*.cpp
        app/*.h
        "${unit_tests}/app/*.cpp"
        "${root}/tests/integration/app/winapi/*.cpp"
    )
    list(APPEND format_sources ${app_sources})
endif()

wtl_test(wtl-format "${clang_format}" --dry-run --Werror ${format_sources})
