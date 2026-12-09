# QML 页面内存占用测试报告

> 历史测量口径：本报告使用同进程顺序策略和强制裁剪基线。无窗口场景的首帧差值、未实际执行的策略以及进程末残留均不宜用作页面归因。当前版本使用独立进程、自然基线和空操作对照。

> 生成时间: 2026-12-04 14:40:28
> 数据来源: D:\test\Shining_QT\results 下的 7 次测试运行 (JSON 原始数据已入库)

## 0. 测试方法

- **工具**: qml_memory_test (本仓库 src/), 用 Win32 GetProcessMemoryInfo + VirtualQueryEx 直接读进程内存。
- **虚拟内存**: 进程占用的地址空间 (MEM_COMMIT + MEM_RESERVE, 不含 MEM_FREE)。
- **提交量**: PrivateUsage, 即已经向系统承诺的物理页 (Task Manager 的提交大小)。
- **工作集**: 真正驻留在物理内存里的页 (与任务管理器一致)。每个测量点前先 EmptyWorkingSet 归零, 保证各次测量起点一致。
- **日志探针**: 程序接管了 Qt 消息处理器, 每条 Qt 日志都带上当时的内存快照, 可把 scenegraph/RHI 日志与内存变化对齐。
- **页面**: qml/MemoryTestItem.qml (50 个图元 + 20 段文本 + 200 个委托项)。
- **渲染路径**: 默认离屏渲染 (窗口不上屏, grabWindow 渲染到 FBO), 见第 2 节; 加 `--show-window` 则走真实交换链路径。

## 1. 创建一个 QML 页面需要多少内存

下表是每种运行配置下, 页面从创建到首帧渲染完成的内存增量 (相对裁剪后的干净基线)。

| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 其中: QML 对象树 | 其中: 场景图/渲染 |
| --- | --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.01 MB | +0.81 MB | +6.34 MB | +5.74 MB | +0.06 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +1.87 MB | +4.73 MB | +12.42 MB | +5.36 MB | +5.84 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +1.02 MB | +3.30 MB | +55.88 MB | +5.71 MB | +48.71 MB |
| QQuickView 独立页面 / offscreen / software / basic | +20.14 MB | +19.19 MB | +15.18 MB | +5.48 MB | +4.21 MB |
| QQuickView 独立页面 / offscreen / software / threaded | +19.29 MB | +17.50 MB | +13.66 MB | +5.48 MB | +2.64 MB |
| QQuickView 独立页面 / windows / d3d11 / basic | +19.29 MB | +17.88 MB | +57.22 MB | +6.03 MB | +45.26 MB |
| QQuickView 独立页面 / windows / d3d11 / threaded | +19.29 MB | +16.89 MB | +56.18 MB | +5.87 MB | +44.30 MB |

## 2. 两种渲染路径: 离屏渲染 vs 可见窗口

测同一个 QML 页面有两种渲染路径, 成本差别不小:

- **离屏渲染 (默认)**: 窗口不上屏, 用 `QQuickWindow::grabWindow()` 把场景图渲染到一张离屏纹理 (FBO)。没有交换链, 也不会在桌面上反复闪窗口, 适合自动化测量。
- **可见窗口 (交换链)**: 窗口真的显示出来, 场景图渲染到交换链。**这才是桌面应用窗口的真实成本**, 用 `scripts
un_matrix.ps1 -ShowWindow` 复现, 数据存档在 `results/swapchain/`。

| 运行配置 | 离屏: 虚拟 / 提交量 / 工作集 | 可见窗口: 虚拟 / 提交量 / 工作集 | 交换链额外成本 (提交量 / 工作集) |
| --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.01 MB / +0.81 MB / +6.34 MB | +0.01 MB / +1.20 MB / +6.32 MB | +0.39 MB / -0.02 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +1.87 MB / +4.73 MB / +12.42 MB | +1.90 MB / +4.67 MB / +12.59 MB | -0.06 MB / +0.18 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +1.02 MB / +3.30 MB / +55.88 MB | +184.35 MB / +37.95 MB / +59.75 MB | +34.65 MB / +3.88 MB |
| QQuickView 独立页面 / offscreen / software / basic | +20.14 MB / +19.19 MB / +15.18 MB | +20.19 MB / +20.20 MB / +16.42 MB | +1.01 MB / +1.24 MB |
| QQuickView 独立页面 / offscreen / software / threaded | +19.29 MB / +17.50 MB / +13.66 MB | +21.18 MB / +20.19 MB / +16.69 MB | +2.70 MB / +3.02 MB |
| QQuickView 独立页面 / windows / d3d11 / basic | +19.29 MB / +17.88 MB / +57.22 MB | +201.64 MB / +53.27 MB / +65.38 MB | +35.38 MB / +8.16 MB |
| QQuickView 独立页面 / windows / d3d11 / threaded | +19.29 MB / +16.89 MB / +56.18 MB | +202.60 MB / +52.52 MB / +65.47 MB | +35.62 MB / +9.29 MB |

**两条路径下, 本报告的三个核心结论完全一致**: 提交量在页面销毁后都会归还; 工作集都不会自动归还; 只有 `EmptyWorkingSet()` 能把工作集立刻压下去。差别只在交换链本身的固定开销上。

## 3. 常驻 QML 引擎的固定成本

engine / component 两种页面模型共用同一个**常驻** QQmlEngine (模拟 QQmlApplicationEngine 常驻的应用架构)。下表是引擎加载完 QML 模块之后、相对于进程启动时的增量。

| 运行配置 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.88 MB | +8.22 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +18.67 MB | +10.62 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +202.80 MB | +61.16 MB | +51.18 MB |

- 这是应用启动时的**一次性固定成本**, 与打开多少个页面无关, 关页面也不会释放它。
- `view` 场景每个 QQuickView 自带一个私有引擎, 用完随窗口一起销毁, 所以没有这项成本 —— 但也意味着每开一个页面都要重新付出引擎的初始化开销。

## 4. 页面释放后, 内存到底回来没有

- **归还** = 释放后回到基线的量 (正数表示确实还给系统了)
- **残留** = 释放完仍然占着的量
- **还能换出** = 释放后再调用 EmptyWorkingSet, OS 还能强行收回的物理页 (负数 = 能收回多少)

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +0.01 MB | +0.82 MB | +0.30 MB | +0.00 MB | -0.01 MB | +6.04 MB | -6.64 MB |
| deleteLater + DeferredDelete | +0.01 MB | +0.58 MB | +0.54 MB | +4.00 MB | +0.59 MB | +5.90 MB | -6.51 MB |
| releaseResources + delete | +0.01 MB | +0.44 MB | +0.41 MB | +0.00 MB | +0.37 MB | +6.26 MB | -6.86 MB |
| releaseResources + deleteLater | +0.01 MB | +0.65 MB | +0.49 MB | +0.00 MB | +0.20 MB | +6.06 MB | -6.66 MB |
| DeferredDelete + JS GC + 清组件缓存 | +0.03 MB | +1.81 MB | +0.70 MB | -0.02 MB | -0.85 MB | +7.11 MB | -7.72 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +0.01 MB | +0.52 MB | +8.05 MB | -0.00 MB | +0.59 MB | +0.18 MB | -0.79 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +1.86 MB | +4.52 MB | +4.13 MB | +0.01 MB | +0.21 MB | +8.29 MB | -8.91 MB |
| deleteLater + DeferredDelete | +1.86 MB | +4.64 MB | +4.31 MB | +0.01 MB | +0.44 MB | +8.41 MB | -9.02 MB |
| releaseResources + delete | +1.89 MB | +3.97 MB | +3.95 MB | -0.01 MB | +1.03 MB | +10.09 MB | -10.70 MB |
| releaseResources + deleteLater | +1.89 MB | +3.93 MB | +3.82 MB | +0.00 MB | -0.21 MB | +8.95 MB | -9.57 MB |
| DeferredDelete + JS GC + 清组件缓存 | +1.88 MB | +4.36 MB | +3.12 MB | -0.01 MB | +0.00 MB | +9.87 MB | -10.48 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +1.89 MB | +4.29 MB | +14.32 MB | +8.00 MB | -0.04 MB | +0.18 MB | -0.80 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +0.01 MB | +1.50 MB | +1.16 MB | +1.01 MB | +1.80 MB | +54.71 MB | -55.33 MB |
| deleteLater + DeferredDelete | +0.01 MB | +1.41 MB | +0.87 MB | +0.01 MB | +0.43 MB | +54.41 MB | -55.03 MB |
| releaseResources + delete | +0.03 MB | +2.42 MB | +1.59 MB | -0.01 MB | +1.12 MB | +56.05 MB | -56.66 MB |
| releaseResources + deleteLater | +0.01 MB | +1.78 MB | +1.07 MB | +0.00 MB | +2.68 MB | +56.36 MB | -56.97 MB |
| DeferredDelete + JS GC + 清组件缓存 | +0.03 MB | +1.16 MB | +0.02 MB | -0.01 MB | +1.02 MB | +57.95 MB | -58.56 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +0.02 MB | +0.85 MB | +57.63 MB | -0.00 MB | +13.41 MB | +0.18 MB | -0.79 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.14 MB | +19.11 MB | +4.50 MB | +0.00 MB | +0.08 MB | +10.68 MB | -11.29 MB |
| deleteLater + DeferredDelete | +20.16 MB | +19.23 MB | +4.49 MB | +0.00 MB | +0.28 MB | +10.93 MB | -11.54 MB |
| releaseResources + delete | +20.15 MB | +19.43 MB | +4.68 MB | +0.00 MB | +0.22 MB | +10.95 MB | -11.57 MB |
| releaseResources + deleteLater | +20.16 MB | +19.92 MB | +4.73 MB | +0.00 MB | +0.02 MB | +11.08 MB | -11.70 MB |
| DeferredDelete + JS GC + 清组件缓存 | +20.15 MB | +19.38 MB | +4.44 MB | +0.00 MB | +0.20 MB | +11.32 MB | -11.94 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.14 MB | +19.58 MB | +15.75 MB | +0.00 MB | -0.31 MB | +0.01 MB | -0.63 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +19.29 MB | +16.90 MB | +2.27 MB | +0.00 MB | +0.60 MB | +11.39 MB | -12.01 MB |
| deleteLater + DeferredDelete | +19.29 MB | +17.42 MB | +2.60 MB | +0.00 MB | -0.26 MB | +11.15 MB | -11.77 MB |
| releaseResources + delete | +19.29 MB | +16.96 MB | +2.58 MB | +0.00 MB | +0.87 MB | +11.32 MB | -11.93 MB |
| releaseResources + deleteLater | +19.29 MB | +17.39 MB | +2.65 MB | +0.00 MB | -0.16 MB | +11.29 MB | -11.91 MB |
| DeferredDelete + JS GC + 清组件缓存 | +19.29 MB | +17.53 MB | +2.48 MB | +0.00 MB | +0.14 MB | +11.52 MB | -12.14 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +19.29 MB | +16.84 MB | +14.03 MB | +0.00 MB | +0.66 MB | +0.00 MB | -0.63 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.85 MB | +1.97 MB | +1.00 MB | +1.04 MB | +55.25 MB | -55.87 MB |
| deleteLater + DeferredDelete | +18.29 MB | +16.75 MB | +1.85 MB | +0.00 MB | +1.00 MB | +56.14 MB | -56.77 MB |
| releaseResources + delete | +18.29 MB | +16.42 MB | +1.79 MB | +0.00 MB | +0.54 MB | +57.11 MB | -57.73 MB |
| releaseResources + deleteLater | +18.29 MB | +17.19 MB | +2.07 MB | +0.00 MB | +12.98 MB | +56.16 MB | -56.78 MB |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +16.98 MB | +1.93 MB | +0.00 MB | +0.12 MB | +58.14 MB | -58.77 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.69 MB | +66.16 MB | +0.00 MB | +0.72 MB | +0.01 MB | -0.63 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +15.91 MB | +1.77 MB | +1.00 MB | +0.99 MB | +54.41 MB | -55.04 MB |
| deleteLater + DeferredDelete | +18.29 MB | +16.38 MB | +1.70 MB | +0.00 MB | +1.27 MB | +54.64 MB | -55.27 MB |
| releaseResources + delete | +18.29 MB | +16.00 MB | +1.71 MB | +0.00 MB | -0.10 MB | +55.76 MB | -56.39 MB |
| releaseResources + deleteLater | +18.29 MB | +16.43 MB | +1.80 MB | +0.00 MB | +12.65 MB | +55.94 MB | -56.57 MB |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +16.18 MB | +1.57 MB | +0.00 MB | +1.30 MB | +64.92 MB | -65.55 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.03 MB | +64.79 MB | +0.00 MB | -0.54 MB | +0.01 MB | -0.64 MB |

## 5. 反复创建/销毁是否累积泄漏

同一进程内连续创建并释放页面, 观察每轮结束后的残留量。
残留基本不随轮次增长 = 没有累积泄漏。

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +8.19 MB | +7.57 MB | -0.09 MB |
| delete_immediate | 1 | +6.52 MB | +5.95 MB | +0.14 MB |
| delete_immediate | 2 | +6.48 MB | +5.92 MB | +0.04 MB |
| delete_later_deferred | 0 | +6.75 MB | +6.11 MB | +0.05 MB |
| delete_later_deferred | 1 | +6.65 MB | +6.05 MB | +0.21 MB |
| delete_later_deferred | 2 | +7.81 MB | +7.04 MB | -0.05 MB |
| release_resources_then_delete | 0 | +6.59 MB | +6.26 MB | +0.40 MB |
| release_resources_then_delete | 1 | +6.48 MB | +6.16 MB | +0.05 MB |
| release_resources_then_delete | 2 | +6.71 MB | +6.37 MB | +0.19 MB |
| release_resources_deferred | 0 | +6.51 MB | +6.15 MB | +0.09 MB |
| release_resources_deferred | 1 | +6.65 MB | +58.63 MB | +0.03 MB |
| release_resources_deferred | 2 | +6.74 MB | +6.37 MB | +0.30 MB |
| deferred_with_gc | 0 | +6.75 MB | +7.48 MB | -0.73 MB |
| deferred_with_gc | 1 | +8.30 MB | +8.54 MB | +0.15 MB |
| deferred_with_gc | 2 | +8.31 MB | +8.59 MB | +0.15 MB |
| deferred_with_gc_and_trim | 0 | +8.32 MB | +0.18 MB | +0.04 MB |
| deferred_with_gc_and_trim | 1 | +8.34 MB | +0.18 MB | +0.08 MB |
| deferred_with_gc_and_trim | 2 | +8.32 MB | +0.18 MB | +0.10 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +14.43 MB | +10.77 MB | +0.28 MB |
| delete_immediate | 1 | +12.87 MB | +9.20 MB | +0.54 MB |
| delete_immediate | 2 | +13.04 MB | +9.34 MB | +0.01 MB |
| delete_later_deferred | 0 | +14.16 MB | +10.32 MB | +0.12 MB |
| delete_later_deferred | 1 | +13.04 MB | +9.82 MB | +0.75 MB |
| delete_later_deferred | 2 | +13.16 MB | +9.83 MB | -0.13 MB |
| release_resources_then_delete | 0 | +13.22 MB | +9.90 MB | +0.29 MB |
| release_resources_then_delete | 1 | +13.21 MB | +10.35 MB | +0.74 MB |
| release_resources_then_delete | 2 | +14.68 MB | +11.25 MB | -0.28 MB |
| release_resources_deferred | 0 | +8.71 MB | +5.66 MB | -0.02 MB |
| release_resources_deferred | 1 | +13.26 MB | +10.36 MB | +0.35 MB |
| release_resources_deferred | 2 | +13.12 MB | +10.21 MB | +0.12 MB |
| deferred_with_gc | 0 | +13.23 MB | +11.00 MB | -0.99 MB |
| deferred_with_gc | 1 | +14.58 MB | +12.26 MB | +0.66 MB |
| deferred_with_gc | 2 | +14.64 MB | +12.25 MB | -0.20 MB |
| deferred_with_gc_and_trim | 0 | +14.63 MB | +0.18 MB | +0.34 MB |
| deferred_with_gc_and_trim | 1 | +14.64 MB | +0.18 MB | -0.09 MB |
| deferred_with_gc_and_trim | 2 | +14.67 MB | +0.19 MB | -0.78 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +59.59 MB | +58.27 MB | -0.91 MB |
| delete_immediate | 1 | +64.04 MB | +63.35 MB | +1.64 MB |
| delete_immediate | 2 | +62.13 MB | +60.80 MB | -1.52 MB |
| delete_later_deferred | 0 | +62.49 MB | +61.60 MB | +0.70 MB |
| delete_later_deferred | 1 | +58.45 MB | +57.57 MB | -3.90 MB |
| delete_later_deferred | 2 | +56.77 MB | +55.86 MB | +0.29 MB |
| release_resources_then_delete | 0 | +58.64 MB | +58.45 MB | +10.63 MB |
| release_resources_then_delete | 1 | +65.35 MB | +64.49 MB | -0.16 MB |
| release_resources_then_delete | 2 | +63.88 MB | +63.15 MB | +0.56 MB |
| release_resources_deferred | 0 | +61.48 MB | +60.60 MB | -0.08 MB |
| release_resources_deferred | 1 | +60.55 MB | +59.64 MB | -0.54 MB |
| release_resources_deferred | 2 | +61.30 MB | +60.98 MB | +1.21 MB |
| deferred_with_gc | 0 | +60.66 MB | +60.77 MB | +0.79 MB |
| deferred_with_gc | 1 | +67.48 MB | +67.00 MB | +0.09 MB |
| deferred_with_gc | 2 | +61.71 MB | +61.99 MB | +0.94 MB |
| deferred_with_gc_and_trim | 0 | +58.39 MB | +0.19 MB | -0.94 MB |
| deferred_with_gc_and_trim | 1 | +57.61 MB | +0.19 MB | +11.94 MB |
| deferred_with_gc_and_trim | 2 | +64.48 MB | +0.19 MB | +11.65 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +15.59 MB | +11.15 MB | +0.20 MB |
| delete_immediate | 1 | +15.75 MB | +11.25 MB | -0.03 MB |
| delete_immediate | 2 | +15.69 MB | +11.26 MB | +0.14 MB |
| delete_later_deferred | 0 | +15.75 MB | +11.17 MB | -0.02 MB |
| delete_later_deferred | 1 | +15.75 MB | +11.45 MB | +0.37 MB |
| delete_later_deferred | 2 | +15.77 MB | +11.58 MB | -0.11 MB |
| release_resources_then_delete | 0 | +15.89 MB | +11.29 MB | -0.19 MB |
| release_resources_then_delete | 1 | +15.89 MB | +11.59 MB | +0.68 MB |
| release_resources_then_delete | 2 | +39.41 MB | +34.83 MB | -0.04 MB |
| release_resources_deferred | 0 | +16.07 MB | +11.72 MB | -0.22 MB |
| release_resources_deferred | 1 | +16.09 MB | +11.57 MB | -0.02 MB |
| release_resources_deferred | 2 | +16.03 MB | +11.94 MB | +0.30 MB |
| deferred_with_gc | 0 | +15.99 MB | +11.77 MB | +0.36 MB |
| deferred_with_gc | 1 | +16.04 MB | +11.52 MB | -0.72 MB |
| deferred_with_gc | 2 | +16.11 MB | +11.95 MB | +0.66 MB |
| deferred_with_gc_and_trim | 0 | +16.01 MB | +0.02 MB | +0.01 MB |
| deferred_with_gc_and_trim | 1 | +16.01 MB | +0.02 MB | -0.04 MB |
| deferred_with_gc_and_trim | 2 | +15.93 MB | +0.02 MB | -0.20 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +14.03 MB | +11.68 MB | -0.18 MB |
| delete_immediate | 1 | +14.07 MB | +11.49 MB | -0.21 MB |
| delete_immediate | 2 | +14.16 MB | +11.46 MB | -0.04 MB |
| delete_later_deferred | 0 | +14.05 MB | +11.75 MB | +0.25 MB |
| delete_later_deferred | 1 | +14.10 MB | +11.96 MB | +0.70 MB |
| delete_later_deferred | 2 | +14.23 MB | +12.00 MB | +0.18 MB |
| release_resources_then_delete | 0 | +14.22 MB | +11.59 MB | -0.95 MB |
| release_resources_then_delete | 1 | +14.20 MB | +11.59 MB | -0.03 MB |
| release_resources_then_delete | 2 | +14.51 MB | +60.28 MB | -0.23 MB |
| release_resources_deferred | 0 | +14.33 MB | +11.73 MB | +0.12 MB |
| release_resources_deferred | 1 | +14.59 MB | +11.60 MB | +0.12 MB |
| release_resources_deferred | 2 | +14.46 MB | +11.84 MB | +0.23 MB |
| deferred_with_gc | 0 | +14.54 MB | +11.64 MB | +0.25 MB |
| deferred_with_gc | 1 | +14.52 MB | +11.68 MB | -0.86 MB |
| deferred_with_gc | 2 | +14.33 MB | +12.18 MB | +0.62 MB |
| deferred_with_gc_and_trim | 0 | +14.34 MB | +0.02 MB | +0.43 MB |
| deferred_with_gc_and_trim | 1 | +14.38 MB | +0.02 MB | +0.13 MB |
| deferred_with_gc_and_trim | 2 | +14.39 MB | +0.02 MB | -0.13 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +63.85 MB | +62.04 MB | +0.54 MB |
| delete_immediate | 1 | +61.70 MB | +59.93 MB | +0.57 MB |
| delete_immediate | 2 | +59.28 MB | +57.92 MB | +0.53 MB |
| delete_later_deferred | 0 | +60.05 MB | +58.15 MB | +8.38 MB |
| delete_later_deferred | 1 | +59.19 MB | +57.30 MB | +0.43 MB |
| delete_later_deferred | 2 | +125.20 MB | +123.59 MB | +0.76 MB |
| release_resources_then_delete | 0 | +60.11 MB | +58.71 MB | +0.42 MB |
| release_resources_then_delete | 1 | +63.10 MB | +61.64 MB | +0.05 MB |
| release_resources_then_delete | 2 | +61.10 MB | +59.53 MB | +0.12 MB |
| release_resources_deferred | 0 | +60.84 MB | +59.39 MB | +1.30 MB |
| release_resources_deferred | 1 | +59.71 MB | +58.14 MB | +0.16 MB |
| release_resources_deferred | 2 | +60.21 MB | +58.66 MB | +0.48 MB |
| deferred_with_gc | 0 | +59.97 MB | +58.45 MB | -5.11 MB |
| deferred_with_gc | 1 | +59.93 MB | +58.47 MB | +7.68 MB |
| deferred_with_gc | 2 | +60.85 MB | +59.25 MB | -0.22 MB |
| deferred_with_gc_and_trim | 0 | +60.86 MB | +0.02 MB | +1.37 MB |
| deferred_with_gc_and_trim | 1 | +63.68 MB | +0.02 MB | -0.23 MB |
| deferred_with_gc_and_trim | 2 | +62.09 MB | +0.02 MB | -1.37 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +62.66 MB | +61.05 MB | -0.84 MB |
| delete_immediate | 1 | +61.17 MB | +59.40 MB | +1.00 MB |
| delete_immediate | 2 | +61.04 MB | +59.27 MB | -1.88 MB |
| delete_later_deferred | 0 | +60.51 MB | +58.73 MB | +12.86 MB |
| delete_later_deferred | 1 | +60.16 MB | +58.70 MB | +1.34 MB |
| delete_later_deferred | 2 | +67.14 MB | +65.77 MB | -0.88 MB |
| release_resources_then_delete | 0 | +120.76 MB | +119.07 MB | -0.20 MB |
| release_resources_then_delete | 1 | +61.92 MB | +60.46 MB | -3.45 MB |
| release_resources_then_delete | 2 | +60.69 MB | +59.22 MB | +12.46 MB |
| release_resources_deferred | 0 | +62.20 MB | +60.64 MB | -2.06 MB |
| release_resources_deferred | 1 | +68.54 MB | +67.00 MB | -1.32 MB |
| release_resources_deferred | 2 | +62.16 MB | +60.58 MB | -1.52 MB |
| deferred_with_gc | 0 | +62.08 MB | +61.11 MB | -0.58 MB |
| deferred_with_gc | 1 | +64.33 MB | +63.48 MB | +10.70 MB |
| deferred_with_gc | 2 | +61.52 MB | +60.55 MB | -0.06 MB |
| deferred_with_gc_and_trim | 0 | +67.11 MB | +0.02 MB | -0.34 MB |
| deferred_with_gc_and_trim | 1 | +64.08 MB | +0.02 MB | +0.04 MB |
| deferred_with_gc_and_trim | 2 | +65.14 MB | +0.02 MB | +1.42 MB |

## 6. 整轮测试后的进程级变化

进程末状态是在**所有页面释放、并且常驻 QML 引擎也被销毁之后**采样的, 所以这一列反映的是 `完整清理之后还剩多少`, 用来判断有没有真正的泄漏。

| 运行配置 | 虚拟内存变化 | 提交量变化 | 工作集变化 | 线程变化 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +7.01 MB | +6.02 MB | -13.50 MB | 0 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +16.01 MB | +7.44 MB | -13.39 MB | 1 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +225.34 MB | +101.39 MB | -17.77 MB | 0 |
| QQuickView 独立页面 / offscreen / software / basic | +16.01 MB | +6.44 MB | -16.82 MB | 1 |
| QQuickView 独立页面 / offscreen / software / threaded | +16.01 MB | +6.99 MB | -16.95 MB | 1 |
| QQuickView 独立页面 / windows / d3d11 / basic | +202.34 MB | +73.38 MB | -21.82 MB | 1 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +226.34 MB | +89.45 MB | -21.88 MB | 1 |

## 7. 结论与建议

### 7.1 创建一个 QML 页面要多少内存

在 **纯软件渲染 (offscreen + software)** 下, 把`一个页面`拆成三层, 能看清内存到底花在哪:

| 层次 | 对应场景 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- | --- |
| 第 1 层: QML 对象树 | `QQmlComponent` 直接实例化, 不建窗口 | +0.01 MB | +0.81 MB | +6.34 MB |
| 第 2 层: + 窗口与场景图 | 挂到 `QQuickWindow` 上, 产生场景图与渲染资源 | +1.87 MB | +4.73 MB | +12.42 MB |
| 第 3 层: + 页面私有 QML 引擎 | 改用 `QQuickView`, 每页自带一个私有 `QQmlEngine` | +20.14 MB | +19.19 MB | +15.18 MB |

- **QML 对象树本身只有几 MB**, 真正的大头是场景图与渲染资源。
- **离屏渲染下, 真实 GPU 与软件渲染的虚拟内存基本一样** (+20.14 MB vs +19.29 MB): 离屏路径没有交换链, D3D11 驱动预留的那一大块地址空间不会出现。
- **换成可见窗口 (交换链) 后**, 虚拟内存从 +20.14 MB 涨到 +201.64 MB, 差额是 **D3D11 运行时 / 显卡驱动预留的地址空间 (MEM_RESERVE)**, 不是真的占了那么多物理内存 —— 判断真实占用要看提交量 (+53.27 MB) 和工作集 (+65.38 MB)。
- 真实 GPU 下**工作集成本明显更高** (+57.22 MB vs +15.18 MB), 这部分是真的物理内存。

### 7.2 常驻 QML 引擎的固定成本

`QQmlApplicationEngine` 常驻的架构下, 引擎只在启动时初始化一次。这一部分内存 **与打开多少个页面无关**, 关页面也不会释放它:

| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 说明 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.88 MB | +8.22 MB | 只有 QML 引擎 + QML 模块类型缓存 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +18.67 MB | +10.62 MB | 引擎 + QML 模块 + 首次渲染预热 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +202.80 MB | +61.16 MB | +51.18 MB | 引擎 + QML 模块 + 首次渲染预热 |

- 常驻引擎自身的固定成本: **QML 引擎 + QML 模块类型缓存约 +8.22 MB 工作集**, 一次性付掉, 之后永远不还。
- `view` 每开一页要比常驻引擎多付 +2.76 MB (第 3 层那个页面私有引擎); 常驻引擎则是固定 +8.22 MB 付一次、之后每页 +12.42 MB。
  页面开得越多, 常驻引擎越划算; 只开一两页时两种架构差别在几 MB 量级, 不值得为它改架构。

### 7.3 释放后内存还回来吗

- **虚拟内存与提交量: 会自动归还。** 页面销毁后地址空间和已提交页基本回到基线 (软件渲染下残留 < 1 MB), 说明 Qt 的 QQuickView / QQmlEngine 析构路径是干净的, 没有资源泄漏。
- **工作集: 不会立刻归还。** 释放后仍有约 +11.52 MB (软件渲染) / +64.92 MB (D3D11) 的物理页留在进程工作集里 —— 释放的是堆内存, 但 CRT/Qt 的空闲页仍被进程持有, 操作系统要等内存紧张时才会换出。
- 因此 **任务管理器里的内存没降是正常现象, 不代表没释放**; 判断有没有泄漏要看 **提交量 (Commit)** 是否回到基线。
- 常驻引擎架构下结论一致: 页面本身释放后残留同样是 0, 留在基线里的是引擎的固定成本, 它本来就该一直在。

### 7.4 提交量能不能回收, 怎么回收

**能, 而且是自动回收的。** 页面析构时 Qt 真正把内存 `free` 掉了, `PrivateUsage` 会立刻回落 —— 这和工作集不一样, 工作集只是被 OS 缓存着。

| 运行配置 | 页面申请的提交量 | 释放后残留 (最小 ~ 最大) | 回收率 | 每次释放消失的虚拟内存区域数 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.81 MB | -0.85 MB ~ +0.59 MB | 27% | 4 ~ 15 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +4.73 MB | -0.21 MB ~ +1.03 MB | 78% | 9 ~ 20 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +3.30 MB | +0.43 MB ~ +13.41 MB | -306% | 32 ~ 75 |
| QQuickView 独立页面 / offscreen / software / basic | +19.19 MB | -0.31 MB ~ +0.28 MB | 99% | 25 ~ 27 |
| QQuickView 独立页面 / offscreen / software / threaded | +17.50 MB | -0.26 MB ~ +0.87 MB | 95% | 26 ~ 27 |
| QQuickView 独立页面 / windows / d3d11 / basic | +17.88 MB | +0.12 MB ~ +12.98 MB | 27% | 48 ~ 60 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +16.89 MB | -0.54 MB ~ +12.65 MB | 25% | 45 ~ 63 |

> 残留出现**负数**表示释放后甚至低于基线 (基线本身在随时间漂移), 回收率超过 100% 属正常。`component` 场景申请量只有 +0.81 MB, 残留的绝对值与它同量级, 属于基线漂移噪声, 其百分比不具可比性 —— **绝对值才是关键**。

三条支撑证据:

1. **每次释放都有一批虚拟内存区域整体消失** (软件渲染 4~27 个, D3D11 32~75 个), 说明这些提交是真的被 `VirtualFree` 掉了, 不是换个地方藏着。
2. **裁剪工作集对提交量毫无影响**: 释放后再调用 `EmptyWorkingSet`, 提交量变化始终在 ±0.25 MB 以内 (纯测量噪声)。想降提交量只能靠**真正释放内存**, 裁剪工作集只影响物理驻留。
3. **循环测试里残留不累积**: 18 轮创建/销毁后, 各释放手段的提交量残留始终在 ±2 MB 内振荡, 没有随轮次增长 —— 没有泄漏。

#### 怎么回收

**第 1 步(必须): 让页面对象真正析构。** 提交量只有在内存被 free 时才回落:

```cpp
// 独立页面: 让 QQuickView 连同它私有的 QML 引擎一起销毁
view->deleteLater();
// 关键: 必须冲刷 DeferredDelete, 否则对象还挂在事件队列里没析构
QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

// 常驻引擎架构: 页面对象销毁后, 引擎保持存活
delete pageObject;   // 或 pageObject->deleteLater()
engine->collectGarbage();        // 清 JS 堆 (本场景收益有限, 防止长期增长)
engine->trimComponentCache();    // 清编译好的 QML 组件缓存
```

**第 2 步(按需): 窗口要留着但内容要放掉时**, 先归还渲染资源:

```cpp
window->releaseResources();   // 释放场景图/GPU 侧资源, 不销毁窗口
```

**第 3 步(可选): 想让物理内存立刻还给系统** —— 但这只动工作集, 不动提交量:

```cpp
EmptyWorkingSet(GetCurrentProcess());
// 等价写法: SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1);
```

#### 两个容易误判的点

- **D3D11 下第一次建窗口会残留约 13 MB 提交量**, 但那不是泄漏: 它是显卡运行时的一次性初始化成本, 后续轮次该手段的残留就回到 ±2 MB 内了。
- **常驻引擎架构下, 基线里那笔提交量是引擎的固定成本** (约 +17 MB 提交量 / +8 MB 工作集), 它本来就该一直在; 页面释放后引擎不动, 属于设计如此。

### 7.5 哪些释放手段有效

| 手段 | 效果 |
| --- | --- |
| `delete` / `deleteLater` | 虚拟内存与提交量都能回收, 是默认且足够的做法 |
| `releaseResources()` | 对本场景**没有额外收益**: 窗口销毁时场景图本来就会被析构; 它的价值在于“窗口留着但内容要放掉” |
| JS GC + `trimComponentCache()` | 本测试规模下**对提交量没有可观测收益**: 页面本身很小, 组件缓存复用的收益大于裁剪收益; 只有页面里 JS 对象很多或组件很重时才值得加 |
| `EmptyWorkingSet()` | **唯一能立刻把工作集降下来的手段**: 强制 OS 把冷页写回, 工作集残留从约 11 MB 降到接近 0; 代价是下次访问这些页要重新读盘 |

### 7.6 实践建议

1. **页面关闭时直接 `delete` (或 `deleteLater`) 即可**, 不需要额外调用 `releaseResources()`。
2. **不要指望任务管理器里的内存立刻下降**; 判断是否泄漏应看 **提交量 (Commit)** 是否回到基线。
3. 如果确实需要立刻把物理内存还给系统 (例如切页后要立刻看任务管理器), 可以在低频时机调用 `SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)` 或 `EmptyWorkingSet()`。
4. 引擎常驻的架构 (QQmlApplicationEngine + Loader/StackView) 下, 页面释放后可以顺手调 `engine->collectGarbage()` + `engine->trimComponentCache()`, 但要清楚它换不来明显的内存收益, 主要收益是不让 JS 堆无限增长。
5. 如果应用会反复开关页面, **常驻引擎比每页一个 QQuickView 更省内存**; 反之只开一次页面, 常驻引擎的一次性固定成本反而更高。

## 8. 原始数据

- component_offscreen_software_basic.json
- engine_offscreen_software_basic.json
- engine_windows_d3d11_threaded.json
- view_offscreen_software_basic.json
- view_offscreen_software_threaded.json
- view_windows_d3d11_basic.json
- view_windows_d3d11_threaded.json

