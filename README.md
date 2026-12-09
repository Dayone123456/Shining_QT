# Shining_QT

QT 项目测试。

## qml_memory_test —— QML 页面内存占用测试工具

用于回答两个问题:

1. **创建一个 QML 页面要花多少内存?** (虚拟内存 / 提交量 / 工作集)
2. **页面释放之后, 内存到底还回来没有?** 如果没有自动归还, 有哪些手段能强制释放。

### 历史测量结果（强制裁剪基线）

以下数值来自旧版同进程矩阵。工作集增量包含被裁剪页面的重新驻留。当前版本的策略比较应使用独立进程重新测量。

实测环境: Qt 6.8.3 + MSVC (VS2026) + Windows, 被测页面 270 个 QML 元素 (50 图元 + 20 文本 + 200 委托项)。
默认走**离屏渲染** (窗口不上屏, 测量时不会在桌面上反复闪); 加 `--show-window` 才走真实交换链路径。

| 问题 | 结论 |
| --- | --- |
| 创建一个页面要多少**虚拟内存**? | 软件渲染约 `+20 MB`; 真实 GPU (D3D11) 离屏 `+19 MB` / 可见窗口 `+202 MB` —— 多的那部分是驱动预留的地址空间 (MEM_RESERVE), 提交量只有 `+31~53 MB` |
| 要多少**工作内存**? | 软件渲染约 `+15 MB`; 真实 GPU 约 `+59~65 MB`。其中 QML 对象树只有 `+5~6 MB`, 大头是场景图与渲染资源 |
| 释放后**虚拟内存 / 提交量**会还给系统吗? | **会**, 残留 < 1 MB (软件渲染), 基本全部归还 |
| 释放后**工作集**会还给系统吗? | **不会**, 仍留约 11 MB (软件渲染) / 58 MB (D3D11) 在工作集里 —— 那只是被 OS 缓存的空闲页, 不是泄漏 |
| 有手段立刻把工作集压下去吗? | 有: `EmptyWorkingSet()` / `SetProcessWorkingSetSize(-1, -1)`, 残留可降到接近 0, 代价是下次访问要重新读盘 |
| 旧数据能区分释放策略的效果吗? | 部分策略当时走了同一条销毁路径。应以修复后的适用策略和空操作对照重新比较 |

完整数据与推导见 [docs/qml-memory-report.md](docs/qml-memory-report.md), 方法论见 [docs/qml-memory-test.md](docs/qml-memory-test.md)。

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
| `results/` | 原始 JSON 数据 (离屏渲染, 默认) |
| `results/swapchain/` | 同一组配置的可见窗口 (交换链) 对照数据 |

### 环境

- Visual Studio 2026 (MSVC v145) + CMake 3.21+
- Qt 6.5+ (本次实测: Qt 6.8.3 msvc2022_64)

### 编译

```powershell
powershell -ExecutionPolicy Bypass -File scripts\build.ps1
```

### 运行

```powershell
# 整套矩阵 + 生成报告
powershell -ExecutionPolicy Bypass -File scripts\run_matrix.ps1

# 只测一个页面
.\build\bin\qml_memory_test.exe --qml D:\path\to\YourPage.qml --kind view --json out.json
```

每种释放策略在独立进程中预热并重复测量，默认使用自然工作集基线。另一个进程在相同预热后执行空操作，用于估计采样与进程漂移。比较循环趋势时，可查看每轮释放后的绝对私有提交量。内存差值覆盖进程，页面的分配归属需结合调用栈判断。

要生成第 2 节的交换链对照，在仓库根目录运行以下三条命令。第二次采集会显示窗口，输出到第一次采集目录的 `swapchain` 子目录。两批应使用相同的工作集基线、预热轮数、循环轮数和静默时间；缺少匹配配置时，该行显示“无对照数据”。

```powershell
powershell -ExecutionPolicy Bypass -File scripts\run_matrix.ps1 -OutDir build\measurement -ReportPath build\measurement\summary.md
powershell -ExecutionPolicy Bypass -File scripts\run_matrix.ps1 -ShowWindow -OutDir build\measurement\swapchain -ReportPath build\measurement\swapchain\summary.md
python scripts/build_report.py --results build/measurement --out build/measurement/summary.md
```

汇总 JSON 的 `processes` 保存各策略的进程起止值，`control` 保存对照；顶层进程起止值对应 `meta.processScope` 指定的策略。离屏截图存活时另取 `readback` 快照。峰值字段记录进程生命周期高水位，末次诊断裁剪在自然结束快照之后执行。

常用参数:

| 参数 | 说明 |
| --- | --- |
| `--kind view` | `QQuickView` 独立页面 (默认) |
| `--kind engine` | 常驻引擎 + `QQmlComponent` 页面 |
| `--kind component` | 纯 `QQuickItem` 对象树, 不建窗口 |
| `--platform` | `offscreen` / `windows` |
| `--rhi` | `software` / `d3d11` / `d3d12` / `vulkan` |
| `--render-loop` | `basic` / `threaded` |
| `--strategy <key>` | 只测一种策略，例如 `delete_later_deferred` |
| `--trim-baseline` | 每轮创建前裁剪工作集，用于测量重新驻留成本 |
| `--control` | 单独运行预热后的空操作对照 |
| `--regions` | 比对释放前后的地址区域；默认只累计区域统计 |
| `--gpu-memory` | 分段汇总各硬件适配器节点 0 的成功读数；JSON 保存每段成功数和可查询适配器数，整段缺失时为 null |
| `--worker-timeout-sec` | 每个独立测量进程的超时秒数，默认 300；长时间循环可调大 |
| `--cycles` | 循环测试轮数 (默认 3) |
| `--settle-ms` | 每阶段静默时间 (默认 200) |
| `--json / --markdown` | 结果输出路径 |
| `--show-window` | 让测量窗口真正显示在桌面上 (默认离屏渲染, 不闪窗口) |
