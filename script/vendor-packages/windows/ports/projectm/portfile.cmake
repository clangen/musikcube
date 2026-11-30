vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO projectM-visualizer/projectm
    REF "v${VERSION}"
    SHA512 8b3bb6c0503493fbef455b644e57f4f8c56a92f4217f6914baacb19222412a45a5b45531e22609c81f479c46776164103450e3873f121dc859dc023a8139ae4d
    PATCHES
        projectm-4.1.8-0002-render-target-resize-program-cache-shader-state.patch
        projectm-4.1.8-0003-hlslparser-classic-locale.patch
        projectm-4.1.8-0005-cache-translated-preset-shaders.patch
        projectm-4.1.8-custom-shapes.patch
        projectm-4.1.8-animate-outgoing-snapshot.patch
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DENABLE_SYSTEM_PROJECTM_EVAL=ON
        -DENABLE_SYSTEM_GLM=ON
        -DENABLE_PLAYLIST=OFF
        -DENABLE_SDL_UI=OFF
        -DBUILD_TESTING=OFF
        -DBUILD_DOCS=OFF
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME projectM4 CONFIG_PATH lib/cmake/projectM4)
vcpkg_fixup_pkgconfig()
file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include" "${CURRENT_PACKAGES_DIR}/debug/share")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.txt")
