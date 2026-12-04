# Shining_QT

Qt 项目测试仓库。按实验主题分分支, 每个分支一个独立可运行的工程。

| 分支 | 内容 |
| --- | --- |
| `main` | 仓库骨架 |
| `qt_memory_test` | QML 页面内存占用 (虚拟内存 / 工作内存) 测试工具, 见 `docs/qml-memory-report.md` |
| **`qt_dll_test`** | **Qt UI DLL 动态加载 / 卸载 生命周期测试 (当前分支)** |

---

# qt_dll_test: 两个 UI DLL 的动态加载与卸载

验证两个 UI 插件 DLL 能被动态加载, 并且**真正卸载**(模块确实从进程里消失),
过程中不崩溃、不泄漏。

- 设计说明与效果保证: **[`docs/dll-lifecycle.md`](docs/dll-lifecycle.md)**
- 实测报告: **[`results/dll-load-unload.md`](results/dll-load-unload.md)** / `results/dll-load-unload.json`

## 工程结构

```
src/common/plugin_interface.h   插件 ABI 契约 (宿主与插件唯一的接口)
src/plugin_a/                   UI 插件 A: QWidget + 定时器 + 跨模块信号 + qrc 资源
src/plugin_b/                   UI 插件 B: 在 A 的基础上多一个后台 QThread
src/host/                       测试宿主: 加载器 / 卸载守卫 / 模块探测 / 场景
src/host/bad_order_demo.cpp     对照实验: 故意做错卸载顺序, 预期崩溃
scripts/build.ps1               VS2026 + CMake + Ninja 构建 (工具链自动发现)
scripts/run_tests.ps1           一键跑 ctest + 完整测试并出报告
```

## 编译

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

工具链自动发现, 默认使用:

- 编译器: VS2026 (MSVC 14.52.37025)
- Windows SDK: 10.0.26100.0 (缺失时回退 nuget 版 microsoft.windows.sdk.cpp)
- CMake 4.4.4 + Ninja, 生成器 Ninja
- Qt 6.8.3 (msvc2022_64)

## 运行测试

```powershell
powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1
```

或者手动:

```powershell
$env:PATH = "D:\Qt\6.8.3\msvc2022_64\bin;" + $env:PATH
$env:QT_QPA_PLATFORM = "offscreen"
.\build\bin\dll_test_host.exe --iterations 20 --report-dir results
.\build\bin\dll_test_host.exe --list          # 列出所有场景
```

## 产物位置

```
build\bin\dll_test_host.exe            测试宿主 (主程序)
build\bin\bad_order_demo.exe          错误卸载顺序对照实验 (预期崩溃)
build\bin\plugins\ui_plugin_a.dll    UI 插件 A
build\bin\plugins\ui_plugin_b.dll    UI 插件 B
build\bin\*.dll                       MSVC 运行库 (由 build.ps1 从 VS redist 复制)
```

`build\` 目录被仓库所有分支共用, 切分支时可能残留上一轮的可执行文件;
执行 `build.ps1 -Fresh` 可以全新配置重编, 残留的孤儿产物需自行清理。

## 交互式演示 (GUI)

自动化测试之外, 还有一个可以亲手点的演示窗口:

§§§powershell
.\build\bin\dll_test_host.exe --gui
§§§

窗口里三个按钮, 依次点就能看到完整效果:

| 按钮 | 现象 |
| --- | --- |
| ① 加载两个插件 | 两个插件的界面被嵌进宿主窗口, 各自独立计时, 状态栏显示"模块在进程内=是" |
| ② 卸载两个插件 | 插件界面消失, 状态栏变成"未加载", 横幅显示 **A=已消失, B=已消失** |
| ③ 违规卸载试试 | 守卫拒绝卸载并给出原因"插件仍有 1 个 UI 未销毁", 界面照常计时, DLL 完好 |

其它参数:

- §--gui-auto§ : 自动播放"加载 → 违规卸载 → 真正卸载 → 再加载"演示脚本
- §--gui-seconds N§ : N 秒后自动关闭 (默认等手动关)
- §--platform windows§ : 显式指定平台 (§--gui§ 默认就是 windows)

演示截图见 §results/demo/§。

## 测试覆盖

| 场景 | 验证什么 |
| --- | --- |
| `load_use_unload` | 两插件同时加载 → 建 UI → 跑事件循环 → 销毁 → 卸载, 模块真正消失, 模块数回基线 |
| `guard_refuses_unsafe_unload` | 还有活 UI 时卸载被拒绝并给出原因 |
| `repeat_cycle_no_leak` | 反复 20 轮加载/卸载, 活对象数为 0, 私有内存不增长 |
| `single_qt_instance` | 宿主与两个插件共用同一份 Qt6Core / Qt6Widgets |
| `thread_cleanup_before_unload` | 后台线程必须先停再卸载 |
| `cross_module_signal` | 跨模块信号通路, 卸载后不再有回调 |
| `double_unload_safe` | 重复卸载安全失败并返回原因 |
| `bad_order_demo_crashes` | 对照实验: 错误卸载顺序以 `0xC0000005` 崩溃 |

实测: **8 个场景 / 33 个检查项全部通过**, ctest 8/8 通过。

## 核心结论

卸载能不能安全, 不取决于"记得按顺序写代码", 而取决于:

1. **销毁权归插件** —— `delete` 永远在 DLL 内部发生, 宿主不跨模块 delete;
2. **顺序写进代码** —— `PluginLoader::unload()` 里三道守卫 (活 UI / 宿主句柄 / 后台线程),
   任一不满足就拒绝卸载并给出中文原因;
3. **效果可观测** —— 卸载后用 `GetModuleHandleExW` 确认模块真的消失、
   `EnumProcessModulesEx` 确认模块数回基线、`PrivateUsage` 确认内存不涨;
4. **风险被实证** —— 对照实验程序证明顺序错了确实会访问冲突, 守卫不是防御性冗余。
