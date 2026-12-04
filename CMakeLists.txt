cmake_minimum_required(VERSION 3.21)

project(qt_dll_test
    VERSION 1.0.0
    DESCRIPTION "Qt UI DLL 动态加载 / 卸载 生命周期测试"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)
qt_standard_project_setup()

# ---- 公共插件接口 (仅头文件, 宿主与插件共享同一份契约) ----
add_library(ui_plugin_api INTERFACE)
target_include_directories(ui_plugin_api INTERFACE
    "${CMAKE_CURRENT_SOURCE_DIR}/src/common")
target_compile_features(ui_plugin_api INTERFACE cxx_std_17)

# 公共输出目录
set(UI_TEST_HOST_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin")
set(UI_TEST_PLUGIN_OUTPUT_DIR "${CMAKE_BINARY_DIR}/bin/plugins")
