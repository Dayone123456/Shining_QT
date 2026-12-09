cmake_minimum_required(VERSION 3.21)

project(qml_memory_test
    VERSION 1.1.0
    DESCRIPTION "QML 页面内存占用 (虚拟内存 / 工作内存) 测试工具 + Windows 内存定位工具链"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)
qt_standard_project_setup()

# ---------------------------------------------------------------------------
# 1. 原有的 QML 页面内存测量工具
# ---------------------------------------------------------------------------
qt_add_executable(qml_memory_test
    src/main.cpp
    src/MemoryProbe.h
    src/MemoryProbe.cpp
    src/PageScenario.h
    src/PageScenario.cpp
    src/ReportWriter.h
    src/ReportWriter.cpp
    src/StrategyWorkers.cpp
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
    target_link_libraries(qml_memory_test PRIVATE psapi dxgi)
endif()

set_target_properties(qml_memory_test PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

# ---------------------------------------------------------------------------
# 2. Windows 内存定位工具链 (纯 Win32, 不依赖 Qt, 可单独拷贝到别的机器用)
#
#    memvad         —— VAD 地址映射 / 分类 / 快照 / 差分 / 守望
#                     (等价于 Sysinternals VMMap 的"地址视角", 不需要管理员权限)
#    MemTrack.dll   —— 可注入的分配点归因器 (IAT hook + 调用栈 + 符号化)
#    memtrack_inject—— 把 MemTrack.dll 注入运行中的进程
# ---------------------------------------------------------------------------


add_executable(memvad src/tools/memvad/memvad.cpp)
target_link_libraries(memvad PRIVATE psapi)
set_target_properties(memvad PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

add_library(MemTrack SHARED
    src/tools/memtrack/memtrack.cpp
    src/tools/memtrack/memtrack_dll.cpp
)
target_include_directories(MemTrack PRIVATE src/tools/memtrack)
target_compile_definitions(MemTrack PRIVATE MEMTRACK_BUILD_DLL)
target_link_libraries(MemTrack PRIVATE psapi dbghelp)
set_target_properties(MemTrack PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

add_executable(memtrack_inject src/tools/memtrack/memtrack_inject.cpp)
set_target_properties(memtrack_inject PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

add_executable(symaddr src/tools/symaddr/symaddr.cpp)
target_link_libraries(symaddr PRIVATE dbghelp)
set_target_properties(symaddr PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

# 符号抓取/校验工具: 联网机上把 PDB 抓到本地缓存, 离线机直接用缓存
add_executable(pdbfetch src/tools/pdbfetch/pdbfetch.cpp)
target_link_libraries(pdbfetch PRIVATE winhttp dbghelp)
set_target_properties(pdbfetch PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

# 堆违规触发器: 给 Application Verifier / PageHeap 提供真实的检测目标
add_executable(heapbug src/tools/heapbug/heapbug.cpp)
set_target_properties(heapbug PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

if(MSVC)
    # 这几个独立工具用静态 CRT, 便于注入到各种宿主程序里而不依赖运行库部署。
    # 注意: Qt 相关目标必须用默认 (动态) CRT, 否则与 Qt DLL 的 CRT 状态不一致,
    # 会出现堆损坏式的随机崩溃。
    set_property(TARGET memvad MemTrack memtrack_inject pdbfetch heapbug
                 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(memvad PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(memvad PRIVATE /DEBUG)
    target_compile_options(MemTrack PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(MemTrack PRIVATE /DEBUG)
    target_compile_options(memtrack_inject PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(memtrack_inject PRIVATE /DEBUG)
    target_compile_options(pdbfetch PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(pdbfetch PRIVATE /DEBUG)
    target_compile_options(symaddr PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(symaddr PRIVATE /DEBUG)
    target_compile_options(heapbug PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(heapbug PRIVATE /DEBUG)
endif()

# ---------------------------------------------------------------------------
# 3. 多页面 QML harness —— 用来复现"多页面应用的提交量增长"
#    它给内存定位工具链提供一把尺子: 已知泄漏点时, 工具必须能指出来。
# ---------------------------------------------------------------------------
qt_add_executable(multipage_harness
    src/multipage/main.cpp
    src/multipage/MultiPageApp.h
    src/multipage/MultiPageApp.cpp
    src/MemoryProbe.h
    src/MemoryProbe.cpp
    src/tools/memtrack/memtrack.cpp
)
target_include_directories(multipage_harness PRIVATE src src/tools/memtrack)
target_link_libraries(multipage_harness PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    psapi dxgi
)
qt_add_resources(multipage_harness "multipage_resources"
    PREFIX "/"
    FILES
        src/multipage/qml/Main.qml
        src/multipage/qml/PageHome.qml
        src/multipage/qml/PageList.qml
        src/multipage/qml/PageGallery.qml
        src/multipage/qml/PageHeavy.qml
)
if(MSVC)
    # /Zi + /DEBUG: 没有 PDB 的话, 分配栈只能落到"模块+偏移", 无法指到源码行。
    # 内存归因工具链强依赖符号, 所以这些目标一律带调试信息。
    target_compile_options(multipage_harness PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(multipage_harness PRIVATE /DEBUG)
endif()
set_target_properties(multipage_harness PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

# ---------------------------------------------------------------------------
# 4. 后加载 DLL 的回归测试
#
#    late_load.dll   —— 靶子 DLL: 从 ntdll.dll 直接导入 RtlAllocateHeap,
#                      所以它只有靠自己的 IAT 槽位才能被 memtrack 捕获。
#    late_load_host.exe —— 宿主: 等握手文件 -> LoadLibrary(late_load.dll)
#                      -> 调 LateAlloc 分配一大块内存。
#
#    用途: 证明 memtrack 的 LdrRegisterDllNotification 路径真的能覆盖
#    "注入之后才加载进来的模块"。回归脚本见
#    scripts/tools/12_late_load_regression.py
# ---------------------------------------------------------------------------
add_library(late_load SHARED src/tests/late_load/late_load.cpp)
target_link_libraries(late_load PRIVATE ntdll)
set_target_properties(late_load PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "bin"
    OUTPUT_NAME "late_load"
)

add_executable(late_load_host src/tests/late_load/late_load_host.cpp)
set_target_properties(late_load_host PROPERTIES
    WIN32_EXECUTABLE FALSE
    RUNTIME_OUTPUT_DIRECTORY "bin"
)

if(MSVC)
    # 这两个目标用静态 CRT, 免得测试时还要先部署运行库。
    set_property(TARGET late_load late_load_host
                 PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(late_load PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(late_load PRIVATE /DEBUG)
    target_compile_options(late_load_host PRIVATE /utf-8 /W4 /permissive- /Zi)
    target_link_options(late_load_host PRIVATE /DEBUG)
endif()

