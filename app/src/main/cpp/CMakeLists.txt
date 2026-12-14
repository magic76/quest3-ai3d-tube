cmake_minimum_required(VERSION 3.22.1)
project(ai3dtube_xr LANGUAGES CXX)

find_package(OpenXR REQUIRED CONFIG)

add_library(ai3dtube_xr SHARED
    native_bridge.cpp
)

target_compile_definitions(ai3dtube_xr PRIVATE
    XR_USE_PLATFORM_ANDROID=1
    XR_USE_GRAPHICS_API_OPENGL_ES=1
)

target_link_libraries(ai3dtube_xr
    OpenXR::openxr_loader
    GLESv3
    EGL
    android
    log
)
