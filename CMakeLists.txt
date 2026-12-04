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

# ---- 测试宿主 ----
qt_add_executable(dll_test_host
    src/host/main.cpp
    src/host/options.h
    src/host/options.cpp
    src/host/gui_window.h
    src/host/gui_window.cpp
    src/host/module_probe.h
    src/host/module_probe.cpp
    src/host/plugin_loader.h
    src/host/plugin_loader.cpp
    src/host/test_report.h
    src/host/test_report.cpp
    src/host/scenarios.h
    src/host/scenarios.cpp
)
target_link_libraries(dll_test_host PRIVATE
    ui_plugin_api
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
target_include_directories(dll_test_host PRIVATE src/host)
target_compile_definitions(dll_test_host PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
if(MSVC)
    target_link_libraries(dll_test_host PRIVATE psapi)
    target_compile_options(dll_test_host PRIVATE /utf-8 /W4)
endif()
set_target_properties(dll_test_host PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${UI_TEST_HOST_OUTPUT_DIR}"
)

# ---- 错误顺序对照实验 (预期崩溃, 用来证明卸载守卫不是多余的) ----
qt_add_executable(bad_order_demo
    src/host/bad_order_demo.cpp
)
target_link_libraries(bad_order_demo PRIVATE
    ui_plugin_api
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
target_compile_definitions(bad_order_demo PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
if(MSVC)
    target_compile_options(bad_order_demo PRIVATE /utf-8 /W4)
endif()
set_target_properties(bad_order_demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${UI_TEST_HOST_OUTPUT_DIR}"
)

# ---- CTest ----
enable_testing()
foreach(scenario
    load_use_unload
    guard_refuses_unsafe_unload
    repeat_cycle_no_leak
    single_qt_instance
    thread_cleanup_before_unload
    cross_module_signal
    double_unload_safe
    bad_order_demo_crashes)
    add_test(NAME ${scenario}
        COMMAND dll_test_host --scenario ${scenario} --iterations 10)
    set_tests_properties(${scenario} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

# ---- UI 插件 A ----
qt_add_library(ui_plugin_a SHARED
    src/plugin_a/plugin_a.cpp
    src/plugin_a/plugin_a_window.h
    src/plugin_a/plugin_a_window.cpp
)
qt_add_resources(ui_plugin_a "plugin_a_resources"
    PREFIX "/plugin_a"
    FILES
        src/plugin_a/plugin_a_meta.txt
)
target_link_libraries(ui_plugin_a PRIVATE
    ui_plugin_api
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
target_compile_definitions(ui_plugin_a PRIVATE
    UI_PLUGIN_BUILD
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_include_directories(ui_plugin_a PRIVATE src/plugin_a)
set_target_properties(ui_plugin_a PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${UI_TEST_PLUGIN_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${UI_TEST_PLUGIN_OUTPUT_DIR}"
)

# ---- UI 插件 B ----
qt_add_library(ui_plugin_b SHARED
    src/plugin_b/plugin_b.cpp
    src/plugin_b/plugin_b_window.h
    src/plugin_b/plugin_b_window.cpp
)
target_link_libraries(ui_plugin_b PRIVATE
    ui_plugin_api
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
target_compile_definitions(ui_plugin_b PRIVATE
    UI_PLUGIN_BUILD
    NOMINMAX
    WIN32_LEAN_AND_MEAN
)
target_include_directories(ui_plugin_b PRIVATE src/plugin_b)
set_target_properties(ui_plugin_b PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${UI_TEST_PLUGIN_OUTPUT_DIR}"
    LIBRARY_OUTPUT_DIRECTORY "${UI_TEST_PLUGIN_OUTPUT_DIR}"
)

