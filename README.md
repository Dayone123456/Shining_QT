# Shining_QT

QT 项目测试。

## qml_memory_test —— QML 页面内存占用测试工具

用于回答两个问题:

1. **创建一个 QML 页面要花多少内存?** (虚拟内存 / 提交量 / 工作集)
2. **页面释放之后, 内存到底还回来没有?** 如果没有自动归还, 有哪些手段能强制释放。

### 目录

| 路径 | 说明 |
| --- | --- |
| `src/` | 测试程序 (C++/Qt6 + Win32 内存探针) |
| `qml/` | 被测的 QML 页面 |
| `scripts/build.ps1` | 用 VS2026 + CMake 编译 |
| `scripts/run_matrix.ps1` | 批量跑测试矩阵 |
| `scripts/build_report.py` | 汇总 JSON 数据生成 Markdown 报告 |
| `docs/qml-memory-test.md` | 测试方法说明 |
| `docs/qml-memory-report.md` | 测试结果报告 |
| `results/` | 原始 JSON 数据 |

### 环境

- Visual Studio 2026 (MSVC v145) + CMake 3.21+
- Qt 6.5+ (本次实测: Qt 6.8.3 msvc2022_64)

### 编译

```powershell
powershell -ExecutionPolicy Bypass -File scripts`build.ps1
```

### 运行

```powershell
# 整套矩阵 + 生成报告
powershell -ExecutionPolicy Bypass -File scripts`run_matrix.ps1

# 只测一个页面
.`build`bin`qml_memory_test.exe --qml D:`path`to`YourPage.qml --kind view --json out.json
```

常用参数:

| 参数 | 说明 |
| --- | --- |
| `--kind view` | `QQuickView` 独立页面 (默认) |
| `--kind engine` | 常驻引擎 + `QQmlComponent` 页面 |
| `--kind component` | 纯 `QQuickItem` 对象树, 不建窗口 |
| `--platform` | `offscreen` / `windows` |
| `--rhi` | `software` / `d3d11` / `d3d12` / `vulkan` |
| `--render-loop` | `basic` / `threaded` |
| `--cycles` | 循环测试轮数 (默认 3) |
| `--settle-ms` | 每阶段静默时间 (默认 200) |
| `--json / --markdown` | 结果输出路径 |
