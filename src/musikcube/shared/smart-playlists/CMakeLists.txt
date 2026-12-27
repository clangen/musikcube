add_library(smart-rules STATIC smart-rules.cpp)
target_compile_features(smart-rules PUBLIC cxx_std_17)
target_include_directories(smart-rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(smart-rules PUBLIC musikcore::musikcore)

if(BUILD_TESTING OR MUSIKCUBE_WTL_TESTS)
    add_executable(smart-rules-test "${root}/tests/unit/musikcube/shared/rules.cpp")
    target_link_libraries(smart-rules-test PRIVATE smart-rules)

    # the root build keeps tests out of the default application build.
    if(TARGET musikcube_unit_tests)
        set_target_properties(smart-rules-test PROPERTIES
            EXCLUDE_FROM_ALL YES
            EXCLUDE_FROM_DEFAULT_BUILD YES
        )
        add_dependencies(musikcube_unit_tests smart-rules-test)
    endif()

    add_test(NAME smart-playlists.rules COMMAND smart-rules-test)
    set_tests_properties(smart-playlists.rules PROPERTIES LABELS "unit;musikcube")
endif()
