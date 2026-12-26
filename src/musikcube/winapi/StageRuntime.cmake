# standalone builds need the SDK runtime. leave the terminal build's DLLs and plugins intact.
if(NOT EXISTS "${OUTPUT}/musikcube.exe" OR NOT EXISTS "${OUTPUT}/musikcore.dll")
    file(COPY "${SDK}/bin/" DESTINATION "${OUTPUT}")
endif()
