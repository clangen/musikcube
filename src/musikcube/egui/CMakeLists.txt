option(MUSIKCUBE_BUILD_EGUI "Build the egui player when Rust and Cargo are available" ON)

# clear the previous result even when egui has since been disabled.
set(MUSIKCUBE_EGUI_MISSING "" CACHE INTERNAL "Missing egui build tools")
unset(MUSIKCUBE_EGUI_TOOLS CACHE)

if(NOT MUSIKCUBE_BUILD_EGUI OR NOT CMAKE_SYSTEM_NAME MATCHES "^(Darwin|Linux|Windows)$")
    return()
endif()

# the Linux x86-64 Zig toolchain sets CMAKE_SYSTEM_NAME and supplies a native
# Rust linker. other cross builds cannot use a host player with the target core.
if(CMAKE_CROSSCOMPILING AND NOT MUSIKCUBE_ZIG_WRAPPERS)
    return()
endif()

set(tooling "${PROJECT_SOURCE_DIR}/build/tooling")
set(rust_env)
set(missing)

# use the complete local pair when the user opted into a private toolchain.
if(WIN32 AND IS_DIRECTORY "${tooling}/rust/bin")
    set(MUSIKCUBE_RUSTC "${tooling}/rust/bin/rustc.exe")
    set(MUSIKCUBE_CARGO "${tooling}/rust/bin/cargo.exe")
    list(APPEND rust_env "CARGO_HOME=${tooling}/cargo")
else()
    if(DEFINED ENV{CARGO_HOME})
        file(TO_CMAKE_PATH "$ENV{CARGO_HOME}" cargo_home)
    elseif(WIN32)
        file(TO_CMAKE_PATH "$ENV{USERPROFILE}/.cargo" cargo_home)
    else()
        set(cargo_home "$ENV{HOME}/.cargo")
    endif()
    set(rust_bins "${cargo_home}/bin")
    if(IS_DIRECTORY "${tooling}/rustup")
        list(APPEND rust_bins "${tooling}/cargo/bin")
    endif()
    find_program(MUSIKCUBE_RUSTC NAMES rustc PATHS ${rust_bins} NO_CACHE)
    find_program(MUSIKCUBE_CARGO NAMES cargo PATHS ${rust_bins} NO_CACHE)
    get_filename_component(cargo_bin "${MUSIKCUBE_CARGO}" DIRECTORY)
    if(cargo_bin STREQUAL "${tooling}/cargo/bin")
        list(APPEND rust_env "CARGO_HOME=${tooling}/cargo" "RUSTUP_HOME=${tooling}/rustup")
    endif()
endif()

# rustup can install both commands without installing a usable toolchain.
if(MUSIKCUBE_RUSTC AND MUSIKCUBE_CARGO)
    foreach(tool IN ITEMS "${MUSIKCUBE_RUSTC}" "${MUSIKCUBE_CARGO}")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E env ${rust_env} "${tool}" --version
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            RESULT_VARIABLE result
            OUTPUT_QUIET ERROR_QUIET
        )
        if(NOT result STREQUAL "0")
            message(STATUS "[egui] ${tool} --version failed")
            list(APPEND missing rust)
            break()
        endif()
    endforeach()
else()
    list(APPEND missing rust)
endif()

if(WIN32)
    if(EXISTS "$ENV{LIBCLANG_PATH}" AND NOT IS_DIRECTORY "$ENV{LIBCLANG_PATH}")
        set(libclang_file "$ENV{LIBCLANG_PATH}")
    else()
        find_file(libclang_file NAMES libclang.dll clang.dll HINTS ENV LIBCLANG_PATH
            PATHS "$ENV{ProgramFiles}/LLVM/bin" "${tooling}/libclang/runtimes/win-x64/native"
            NO_CACHE)
    endif()
    if(libclang_file)
        list(APPEND rust_env "LIBCLANG_PATH=${libclang_file}")
    else()
        list(APPEND missing libclang)
    endif()
endif()

if(missing)
    set(MUSIKCUBE_EGUI_MISSING "${missing}" CACHE INTERNAL "Missing egui build tools")
    list(JOIN missing ", " description)
    message(STATUS "[egui] skipping player. Missing or unusable tools: ${description}")
    return()
endif()
if(WIN32)
    set(MUSIKCUBE_EGUI_TOOLS "${MUSIKCUBE_RUSTC};${MUSIKCUBE_CARGO};${libclang_file}"
        CACHE INTERNAL "Tools used by the generated egui project")
endif()
message(STATUS "[egui] building player with ${MUSIKCUBE_RUSTC} and ${MUSIKCUBE_CARGO}")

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
        ${rust_env}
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
