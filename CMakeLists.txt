cmake_minimum_required(VERSION 3.21)

project(qml_memory_test
    VERSION 1.0.0
    DESCRIPTION "QML 页面内存占用 (虚拟内存 / 工作内存) 测试工具"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick)
qt_standard_project_setup()

qt_add_executable(qml_memory_test
    src/main.cpp
    src/MemoryProbe.h
    src/MemoryProbe.cpp
    src/PageScenario.h
    src/PageScenario.cpp
    src/ReportWriter.h
    src/ReportWriter.cpp
)

qt_add_resources(qml_memory_test "qml_resources"
    PREFIX "/"
    FILES
        qml/MemoryTestContent.qml
        qml/MemoryTestItem.qml
        qml/MemoryTestWindow.qml
)

target_include_directories(qml_memory_test PRIVATE src)

target_link_libraries(qml_memory_test PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
)

if(MSVC)
    target_compile_options(qml_memory_test PRIVATE /utf-8 /W4 /permissive-)
    target_link_libraries(qml_memory_test PRIVATE psapi)
endif()

# 控制台程序, 需要 stdout 输出测量结果
set_target_properties(qml_memory_test PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)
