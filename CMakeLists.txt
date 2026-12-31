#cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr .
#cmake -DCMAKE_BUILD_TYPE=Debug -DCMAKE_INSTALL_PREFIX=/usr .
#cmake -DGENERATE_LINUX_PACKAGES=ON -DPACKAGE_ARCHITECTURE=i386|amd64|armhf -DDEB_PLATFORM=ubuntu -DDEB_DISTRO=eoan -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_BUILD_TYPE=Release .
#cmake -DCMAKE_BUILD_TYPE=Release -DBUILD_STANDALONE=true .

cmake_minimum_required(VERSION 3.21)

include(.cmake/StaticMsvcRuntime.cmake)

project(musikcube)

include(.cmake/ConfigureCxx.cmake)
include(.cmake/StageVendorSources.cmake)
include_directories(
  "${json_SOURCE_DIR}"
  "${sqlite_SOURCE_DIR}"
  "${utfcpp_SOURCE_DIR}/source"
  "${websocketpp_SOURCE_DIR}")

set (musikcube_VERSION_MAJOR 4)
set (musikcube_VERSION_MINOR 0)
set (musikcube_VERSION_PATCH 0)
set (musikcube_VERSION "${musikcube_VERSION_MAJOR}.${musikcube_VERSION_MINOR}.${musikcube_VERSION_PATCH}")

include(.cmake/ConfigureSanitizers.cmake)

include(.cmake/RestrictExports.cmake)
include(.cmake/AddPlugin.cmake)

find_package(Threads REQUIRED)

include(.cmake/MusikcoreApiImpl.cmake)
include(.cmake/VerifyCoreBoundary.cmake)

include(CTest)

option(GENERATE_LINUX_PACKAGES "Generate CPack configuration for Debian and RPM packages" OFF)
option(MUSIKCORE_ABI_ONLY "Build the standalone experimental C API and its contract tests" OFF)

find_program(MUSIKCUBE_CCACHE ccache)
if (MUSIKCUBE_CCACHE)
  set(CMAKE_C_COMPILER_LAUNCHER "${MUSIKCUBE_CCACHE}")
  set(CMAKE_CXX_COMPILER_LAUNCHER "${MUSIKCUBE_CCACHE}")
  if(CMAKE_GENERATOR MATCHES "Ninja|Makefiles")
    message(STATUS "[ccache] Enabled for C and C++: ${MUSIKCUBE_CCACHE}")
  endif()
endif()

if(IOS)
  include(.cmake/BuildIOS.cmake)
  return()
endif()

if(MUSIKCORE_ABI_ONLY)
  add_subdirectory(tests/support/abi0)
else()
  add_subdirectory(tests/support/abi0 EXCLUDE_FROM_ALL)
endif()

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()

if(MUSIKCORE_ABI_ONLY)
  musikcube_finalize_sanitizers("${CMAKE_CURRENT_SOURCE_DIR}")
  musikcore_verify_core_boundary("${CMAKE_CURRENT_SOURCE_DIR}")
  return()
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/.cmake")

include(RuntimeOutput)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${MUSIKCUBE_RUNTIME_OUTPUT_DIRECTORY}")

if(WIN32)
  include(BuildWindows)
  include(WindowsRuntime)
else()
  include(BuildUnix)
endif()

if(APPLE OR WIN32)
  option(MUSIKCUBE_BUILD_NATIVE_APP "Build the native desktop player alongside the terminal player" ON)
  if(APPLE AND MUSIKCUBE_BUILD_NATIVE_APP)
    enable_language(OBJC OBJCXX)
  endif()
endif()

add_subdirectory(src/musikcore)
add_subdirectory(src/musikcube)

if(UNIX)
  add_subdirectory(src/musikcubed)
  add_dependencies(musikcube musikcubed)
  target_compile_definitions(musikcube PRIVATE MUSIKCUBE_HAS_DAEMON)
  musikcube_restrict_exports(musikcube)
  musikcube_restrict_exports(musikcubed)
endif()

# refresh the revision on incremental builds, even if no source file changed.
set(revision_dir "${PROJECT_BINARY_DIR}/build/generated")
add_custom_target(musikcube_revision
  COMMAND "${CMAKE_COMMAND}" "-DOUTPUT=${revision_dir}/musikcube-revision.h"
    -P "${PROJECT_SOURCE_DIR}/.cmake/BuildRevision.cmake"
  BYPRODUCTS "${revision_dir}/musikcube-revision.h"
  VERBATIM)
foreach(frontend musikcube musikcube-cmd musikcubed)
  if(TARGET ${frontend})
    add_dependencies(${frontend} musikcube_revision)
    target_include_directories(${frontend} PRIVATE "${revision_dir}")
  endif()
endforeach()

add_subdirectory(src/plugins)
if(UNIX)
  include(ConfigureRpath)
endif()
add_subdirectory(tests/support EXCLUDE_FROM_ALL)

if(WIN32)
  # Visual Studio lists test fixtures referenced by the explicit suite targets.
  foreach(test_directory IN ITEMS tests/support tests/support/abi0)
    get_property(test_targets DIRECTORY "${test_directory}" PROPERTY BUILDSYSTEM_TARGETS)
    set_target_properties(${test_targets} PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)
  endforeach()
  musikcube_install_windows_runtime()
else()
  include(InstallUnix)
endif()

add_subdirectory(src/musikcube/egui)

if(WIN32)
  # incremental app builds exclude tests and only request configured players.
  add_custom_target(musikcube-apps)
  foreach(player musikcube musikcube-cmd musikcube-winapi musikcube-egui)
    if(TARGET ${player})
      add_dependencies(musikcube-apps ${player})
    endif()
  endforeach()
endif()

if(TARGET musikcubed)
  foreach(frontend musikcube-appkit musikcube-egui)
    if(TARGET ${frontend})
      add_dependencies(${frontend} musikcubed)
    endif()
  endforeach()
endif()

if(GENERATE_LINUX_PACKAGES)
  include(GenerateLinuxPackages)
endif()

musikcube_finalize_sanitizers("${CMAKE_CURRENT_SOURCE_DIR}")
musikcore_verify_core_boundary("${CMAKE_CURRENT_SOURCE_DIR}")
