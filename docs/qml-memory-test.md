# QML 页面内存占用测试工具

本目录记录 `qml_memory_test` 的测试方法与结论依据。目标:

1. 量化 **一个 QML 页面在创建时** 申请了多少 **虚拟内存**、占用了多少 **工作内存**;
2. 验证 **页面释放之后** 这些内存是否真的还给了系统;
3. 如果不能自动归还, 找出 **可用的释放手段**, 并给出可复现的对比数据。

## 1. 为什么要区分四种内存指标

Windows 上"内存占用"至少指四件不同的事, 混在一起看会得出错误结论:

| 指标 | API | 含义 | 典型误解 |
| --- | --- | --- | --- |
| 虚拟内存 (Virtual Size) | `VirtualQueryEx` 汇总 | 进程占用的地址空间 (MEM_COMMIT + MEM_RESERVE) | 越大说明"占的虚拟地址多", 与物理内存占用无关 |
| 提交量 (Commit Size) | `GetProcessMemoryInfo` → `PrivateUsage` | 已经向系统承诺的物理页, 超限会触发页面文件/内存不足 | 提交量才是"申请了多少钱" |
| 工作集 (Working Set) | `GetProcessMemoryInfo` → `WorkingSetSize` | 当前真正驻留在物理内存里的页 | 包含缓存, 刚分配又没碰过的页不在里面 |
| 私有工作集 (Private WS) | `PrivateWorkingSet` | 只算进程私有页的驻留 | 任务管理器"内存(专用工作集)" |

其中 **工作集** 最容易被误读: 刚 `malloc` 出来的内存并没有立刻进入工作集, 而被释放的内存
也常常滞留在工作集里。所以本工具在每次采样前调用 `EmptyWorkingSet`, 强制把冷页换出,
再统计工作集 —— 这样得到的才是"真实占用", 而不是"操作系统缓存了多少"。

## 2. 测量流程

每个采样点的顺序是固定的:

1. 记录基线 (`base`);
2. 创建页面容器 (窗口/引擎) → 记录 `afterCtor`;
3. 加载并实例化 QML → 记录 `afterCreate`;
4. 渲染首帧 (等待 `QQuickWindow::frameSwapped`) → 记录 `afterRender`;
5. 按指定手段释放页面 → 静默期 (默认 200 ms, 期间持续 `processEvents`) → 记录 `afterRelease`;
6. 再补一次强制裁剪采样 `afterReleaseTrimmed`, 用来看"还有多少物理页能被 OS 立刻收回";
7. 计算:
   - **创建成本** = `afterRender - base`;
   - **归还** = `afterRender - afterRelease` (正数 = 真的还给系统了);
   - **残留** = `afterRelease - base` (释放完仍然占着).

## 3. 页面模型

| `--kind` | 含义 | 引擎生命周期 |
| --- | --- | --- |
| `view` | `QQuickView` 加载一个 QML 文件 | 引擎是 QQuickView 私有的, 随页面一起销毁 |
| `engine` | 常驻 `QQmlEngine` + `QQmlComponent` + `QQuickWindow` | 引擎由**场景级**创建一次并被所有页面复用, 测完才销毁 —— 最接近真实 App |
| `component` | `QQmlComponent` 直接实例化 `QQuickItem`, 不建窗口 | 同样是场景级常驻引擎; 只有 QML 对象树, 没有场景图 |

> **为什么引擎必须由场景级持有**: 每个 `QQmlEngine` 实例都会持有一份 QML 模块的类型缓存
> (本机实测约 20~30 MB 提交量)。如果每建一页就 `new` 一个引擎而从不销毁, 进程提交量会
> 随页面数线性增长 —— 那是**测试脚手架自己漏的引擎**, 不是被测页面的泄漏。
> 把引擎提到场景级之后, "创建页面的成本" 里不再混入引擎的固定成本, 进程级增量才能真实反映泄漏。

## 4. 释放手段矩阵

| 手段 | 做法 |
| --- | --- |
| `delete_immediate` | 直接 `delete` 页面对象 |
| `delete_later_deferred` | `deleteLater()` + `sendPostedEvents(DeferredDelete)` |
| `release_resources_then_delete` | 先 `QQuickWindow::releaseResources()` 归还渲染资源, 再 `delete` |
| `release_resources_deferred` | 先 `releaseResources()`, 再走 `deleteLater` 流程 |
| `deferred_with_gc` | 销毁后 `QJSEngine::collectGarbage()` + `QQmlEngine::trimComponentCache()` |
| `deferred_with_gc_and_trim` | 上一步 + `EmptyWorkingSet` (强制把物理页换出) |

> `releaseResources()` 只在 **窗口还没销毁** 时才有意义, 它释放的是场景图/GPU 侧的资源;
> 窗口销毁后这些资源本来就会被析构, 所以它的真正价值是"窗口要留着但内容要放掉"的场景。

## 5. 日志探针

程序接管了 Qt 的消息处理器 (`qInstallMessageHandler`), 每一条 Qt 日志都会带上当时的内存快照:

```text
[measure][INFO] ws=42.10 MB commit=58.32 MB virt=1.82 GB | Basic repeating animation engine is unsupported
```

这样可以把 `qt.scenegraph.*` / `qt.rhi.*` 的输出和内存曲线对齐, 定位"到底是哪一步吃掉了内存"。
测试进程同时打开 `qt.scenegraph.general=true;qt.rhi.*=true`。

## 6. 复现

```powershell
# 编译 (VS2026 + CMake)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1

# 跑整套矩阵并生成报告
powershell -ExecutionPolicy Bypass -File scripts\run_matrix.ps1

# 单独测自己的 QML 页面
.\build\bin\qml_memory_test.exe --qml D:\path\to\YourPage.qml --kind view --json out.json
```

原始数据 (JSON) 存在 `results/`, 汇总报告在 [qml-memory-report.md](qml-memory-report.md)。

## 7. 渲染路径: 为什么页面会一直闪, 以及怎么关掉

测量程序每换一个测量点就**新建一个页面 → 渲染 → 销毁**, 一轮下来是
1 次预热 + 6 种释放手段 + 6×3 次循环 = **25 个真实窗口**。
如果窗口显示在桌面上, 跑矩阵时就会看到窗口反复弹出/消失 —— 这不是渲染抖动
(实测每窗口只渲染 1~2 帧), 而是"每测一次就得重建一次页面"这个方法本身的要求。

程序默认走**离屏渲染**: 窗口始终 @@BT@@QWindow::Hidden@@BT@@, 用
@@BT@@QQuickWindow::grabWindow()@@BT@@ 把场景图渲染到一张离屏纹理 (FBO)。
场景图、纹理图集、顶点缓冲、shader 全部照常分配, 只是没有交换链、窗口也不上屏。

| 开关 | 渲染路径 | 用途 |
| --- | --- | --- |
| (默认) | 离屏, 渲染到 FBO | 自动化测量, 不抢屏 |
| @@BT@@--show-window@@BT@@ | 真实窗口 + 交换链 | 看桌面应用窗口的真实成本 |

@@BT@@scripts\run_matrix.ps1 -ShowWindow@@BT@@ 会跑出交换链路径的数据
(存档在 @@BT@@results/swapchain/@@BT@@)。两条路径的结论完全一致,
差别只是交换链那一笔固定开销。

> 注意: 把窗口挪到屏幕外 (setPosition 到负坐标) **不可行** —— Windows 会认为它
> 没有被暴露, 场景图直接不渲染, 首帧永远等不到。

## 8. 进程级泄漏判定

整轮测试跑完后, 程序会先销毁所有页面**和常驻 QML 引擎**, 再采一次进程末状态。
把进程末状态减去进程初状态:

- 差值很小 (本机在 ±2 MB 量级) → 没有累积泄漏;
- 差值随页面数线性增长 → 有泄漏, 再用 `topGrowingRegions` / `countDisappearedRegions`
  定位到具体内存区域 (堆 / 镜像 / 映射文件)。

注意: `view` 场景每次都会新建并销毁一个 `QQuickView` (含它私有的引擎),
所以它的进程级增量天然比 `engine` 场景大; 这属于正常现象, 不是泄漏。
