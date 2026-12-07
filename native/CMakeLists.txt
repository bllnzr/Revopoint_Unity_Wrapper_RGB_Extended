cmake_minimum_required(VERSION 3.16)
project(RevopointDepthPlugin LANGUAGES CXX)

add_library(RevopointDepthPlugin SHARED
    RevopointDepthPlugin.cpp
)

target_compile_features(RevopointDepthPlugin PRIVATE cxx_std_17)

# Point include path at your SDK headers root (the folder that contains /hpp)
target_include_directories(RevopointDepthPlugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk_include
)


# Link against the import library (3DCamera.lib)
# You must provide this file. Put it in ./sdk_lib/
target_link_libraries(RevopointDepthPlugin PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/sdk_lib/3DCamera.lib
)

# Copy the vendor DLL next to the plugin at build time (optional)
add_custom_command(TARGET RevopointDepthPlugin POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        ${CMAKE_CURRENT_SOURCE_DIR}/sdk_bin/3DCamera.dll
        $<TARGET_FILE_DIR:RevopointDepthPlugin>
)
