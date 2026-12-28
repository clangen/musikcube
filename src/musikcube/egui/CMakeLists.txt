option(MUSIKCUBE_BUILD_EGUI "Build the egui player when Rust and Cargo are available" ON)

if(NOT MUSIKCUBE_BUILD_EGUI OR NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux|Windows)$")
    return()
endif()

# the Linux x86-64 Zig toolchain sets CMAKE_SYSTEM_NAME and supplies a native
# Rust linker. other cross builds cannot use a host player with the target core.
if(CMAKE_CROSSCOMPILING AND NOT MUSIKCUBE_ZIG_WRAPPERS)
    return()
endif()

find_program(MUSIKCUBE_RUSTC rustc NO_CACHE)
find_program(MUSIKCUBE_CARGO cargo NO_CACHE)

if(NOT MUSIKCUBE_RUSTC OR NOT MUSIKCUBE_CARGO)
    message(STATUS "[egui] skipping player because rustc or cargo was not found")
    return()
endif()

# rustup can install both commands without installing a usable toolchain.
# check them in the workspace so rustup respects the project's toolchain.
foreach(tool IN ITEMS "${MUSIKCUBE_RUSTC}" "${MUSIKCUBE_CARGO}")
    execute_process(
        COMMAND "${tool}" --version
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        RESULT_VARIABLE result
        OUTPUT_QUIET ERROR_QUIET
    )
    if(NOT result STREQUAL "0")
        message(STATUS "[egui] skipping player because ${tool} --version failed")
        return()
    endif()
endforeach()

# share the workspace cache with direct Cargo builds. Cargo calls its debug
# profile dev but writes the executable to the debug directory.
set(cargo_dir "${PROJECT_SOURCE_DIR}/build/cargo")
set(profile "$<IF:$<CONFIG:Debug>,dev,release>")
set(binary_dir "$<IF:$<CONFIG:Debug>,debug,release>")
set(runtime "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}")
set(executable "musikcube-egui${CMAKE_EXECUTABLE_SUFFIX}")

# Windows stages the DLLs and plugins together. Unix registers the individual
# plugin targets and copies the player assets separately.
if(WIN32)
    set(runtime_targets musikcube_runtime)
else()
    get_property(plugins GLOBAL PROPERTY MUSIKCUBE_RUNTIME_PLUGINS)
    set(runtime_targets musikcube_assets ${plugins})
endif()

# let Cargo track Rust dependencies on incremental builds. only copy a changed
# executable, and always link against this configuration's freshly built core.
add_custom_target(musikcube-egui ALL
    # make closes its jobserver descriptors for custom commands. let Cargo
    # schedule its own workers instead of trying to use those descriptors.
    COMMAND "${CMAKE_COMMAND}" -E env --unset=MAKEFLAGS --unset=MFLAGS
        "RUSTC=${MUSIKCUBE_RUSTC}"
        "MUSIKCORE_SDK=${PROJECT_SOURCE_DIR}"
        "MUSIKCORE_RUNTIME_DIR=${runtime}"
        "MUSIKCORE_LINK_DIR=$<TARGET_LINKER_FILE_DIR:musikcore>"
        "CARGO_PROFILE_RELEASE_STRIP=symbols"
        ${MUSIKCUBE_EGUI_CARGO_ENV}
        "${MUSIKCUBE_CARGO}" build --locked --package musikcube-egui
            --profile "${profile}" --target-dir "${cargo_dir}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        "${cargo_dir}/${binary_dir}/${executable}" "${runtime}/${executable}"
    BYPRODUCTS "${runtime}/${executable}"
    WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
    COMMENT "Building the egui player"
    VERBATIM
)

add_dependencies(musikcube-egui musikcore ${runtime_targets})
