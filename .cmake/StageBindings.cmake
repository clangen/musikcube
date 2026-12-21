include("${CMAKE_CURRENT_LIST_DIR}/StageVendorSources.cmake")
file(READ "${CMAKE_CURRENT_LIST_DIR}/../.github/actions/test-bindings/revision" revision)
string(STRIP "${revision}" revision)
stage_source(bindings git https://github.com/clangen/musikcore-bindings.git "${revision}")
