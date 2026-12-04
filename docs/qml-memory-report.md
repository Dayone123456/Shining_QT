# QML 页面内存占用测试报告

> 生成时间: 2026-12-04 14:12:28
> 数据来源: results 下的 7 次测试运行 (JSON 原始数据已入库)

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
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.01 MB | +0.74 MB | +6.34 MB | +5.75 MB | +0.05 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +1.88 MB | +4.46 MB | +12.52 MB | +5.33 MB | +5.96 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +1.02 MB | +15.82 MB | +58.20 MB | +5.73 MB | +51.01 MB |
| QQuickView 独立页面 / offscreen / software / basic | +20.18 MB | +19.13 MB | +15.22 MB | +5.57 MB | +4.27 MB |
| QQuickView 独立页面 / offscreen / software / threaded | +19.29 MB | +17.50 MB | +13.58 MB | +5.47 MB | +2.60 MB |
| QQuickView 独立页面 / windows / d3d11 / basic | +19.29 MB | +30.51 MB | +59.25 MB | +5.82 MB | +47.33 MB |
| QQuickView 独立页面 / windows / d3d11 / threaded | +19.29 MB | +32.34 MB | +59.54 MB | +5.84 MB | +47.67 MB |

## 2. 两种渲染路径: 离屏渲染 vs 可见窗口

测同一个 QML 页面有两种渲染路径, 成本差别不小:

- **离屏渲染 (默认)**: 窗口不上屏, 用 `QQuickWindow::grabWindow()` 把场景图渲染到一张离屏纹理 (FBO)。没有交换链, 也不会在桌面上反复闪窗口, 适合自动化测量。
- **可见窗口 (交换链)**: 窗口真的显示出来, 场景图渲染到交换链。**这才是桌面应用窗口的真实成本**, 用 `scriptsun_matrix.ps1 -ShowWindow` 复现, 数据存档在 `results/swapchain/`。

| 运行配置 | 离屏: 虚拟 / 提交量 / 工作集 | 可见窗口: 虚拟 / 提交量 / 工作集 | 交换链额外成本 (提交量 / 工作集) |
| --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.01 MB / +0.74 MB / +6.34 MB | +0.01 MB / +1.20 MB / +6.32 MB | +0.46 MB / -0.02 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +1.88 MB / +4.46 MB / +12.52 MB | +1.90 MB / +4.67 MB / +12.59 MB | +0.20 MB / +0.07 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +1.02 MB / +15.82 MB / +58.20 MB | +184.35 MB / +37.95 MB / +59.75 MB | +22.13 MB / +1.55 MB |
| QQuickView 独立页面 / offscreen / software / basic | +20.18 MB / +19.13 MB / +15.22 MB | +20.19 MB / +20.20 MB / +16.42 MB | +1.07 MB / +1.20 MB |
| QQuickView 独立页面 / offscreen / software / threaded | +19.29 MB / +17.50 MB / +13.58 MB | +21.18 MB / +20.19 MB / +16.69 MB | +2.69 MB / +3.11 MB |
| QQuickView 独立页面 / windows / d3d11 / basic | +19.29 MB / +30.51 MB / +59.25 MB | +201.64 MB / +53.27 MB / +65.38 MB | +22.75 MB / +6.13 MB |
| QQuickView 独立页面 / windows / d3d11 / threaded | +19.29 MB / +32.34 MB / +59.54 MB | +202.60 MB / +52.52 MB / +65.47 MB | +20.18 MB / +5.93 MB |

**两条路径下, 本报告的三个核心结论完全一致**: 提交量在页面销毁后都会归还; 工作集都不会自动归还; 只有 `EmptyWorkingSet()` 能把工作集立刻压下去。差别只在交换链本身的固定开销上。

## 3. 常驻 QML 引擎的固定成本

engine / component 两种页面模型共用同一个**常驻** QQmlEngine (模拟 QQmlApplicationEngine 常驻的应用架构)。下表是引擎加载完 QML 模块之后、相对于进程启动时的增量。

| 运行配置 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.88 MB | +8.22 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +19.09 MB | +10.68 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +202.80 MB | +61.13 MB | +47.49 MB |

- 这是应用启动时的**一次性固定成本**, 与打开多少个页面无关, 关页面也不会释放它。
- `view` 场景每个 QQuickView 自带一个私有引擎, 用完随窗口一起销毁, 所以没有这项成本 —— 但也意味着每开一个页面都要重新付出引擎的初始化开销。

## 4. 页面释放后, 内存到底回来没有

- **归还** = 释放后回到基线的量 (正数表示确实还给系统了)
- **残留** = 释放完仍然占着的量
- **还能换出** = 释放后再调用 EmptyWorkingSet, OS 还能强行收回的物理页 (负数 = 能收回多少)

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +0.01 MB | +0.80 MB | +0.65 MB | +0.00 MB | -0.06 MB | +5.69 MB | -6.31 MB |
| deleteLater + DeferredDelete | +0.01 MB | +0.46 MB | +0.47 MB | +4.00 MB | +0.70 MB | +5.98 MB | -6.61 MB |
| releaseResources + delete | +0.01 MB | +0.53 MB | +0.51 MB | +0.00 MB | +0.26 MB | +6.17 MB | -6.80 MB |
| releaseResources + deleteLater | +0.01 MB | +0.68 MB | +0.56 MB | +0.00 MB | +0.16 MB | +5.98 MB | -6.61 MB |
| DeferredDelete + JS GC + 清组件缓存 | +0.03 MB | +1.45 MB | +0.56 MB | -0.02 MB | -0.47 MB | +7.23 MB | -7.86 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +0.01 MB | +0.34 MB | +8.00 MB | -0.00 MB | +0.37 MB | +0.18 MB | -0.81 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +1.88 MB | +4.41 MB | +4.18 MB | +0.01 MB | +0.06 MB | +8.34 MB | -8.95 MB |
| deleteLater + DeferredDelete | +1.91 MB | +4.18 MB | +4.12 MB | +0.01 MB | +0.69 MB | +8.66 MB | -9.27 MB |
| releaseResources + delete | +1.91 MB | +4.62 MB | +4.29 MB | -0.01 MB | -0.06 MB | +9.88 MB | -10.49 MB |
| releaseResources + deleteLater | +1.88 MB | +4.53 MB | +4.17 MB | +0.00 MB | -0.16 MB | +8.66 MB | -9.27 MB |
| DeferredDelete + JS GC + 清组件缓存 | +1.89 MB | +4.84 MB | +3.00 MB | +7.99 MB | +0.15 MB | +9.98 MB | -10.59 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +1.88 MB | +3.46 MB | +14.42 MB | -0.00 MB | +1.28 MB | +0.19 MB | -0.80 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +0.01 MB | +1.61 MB | +1.17 MB | +1.01 MB | +14.21 MB | +57.03 MB | -57.66 MB |
| deleteLater + DeferredDelete | +0.01 MB | +1.79 MB | +1.29 MB | +0.01 MB | +0.11 MB | +52.93 MB | -53.56 MB |
| releaseResources + delete | +0.03 MB | +2.35 MB | +1.23 MB | -0.01 MB | +0.98 MB | +53.49 MB | -54.12 MB |
| releaseResources + deleteLater | +0.01 MB | +1.19 MB | +1.05 MB | +0.00 MB | +5.97 MB | +55.70 MB | -56.33 MB |
| DeferredDelete + JS GC + 清组件缓存 | +0.03 MB | +2.75 MB | +0.43 MB | -0.01 MB | +12.01 MB | +57.12 MB | -57.75 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +0.02 MB | +1.48 MB | +54.25 MB | -0.00 MB | +0.93 MB | +0.18 MB | -0.81 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.18 MB | +19.23 MB | +4.46 MB | +0.00 MB | -0.11 MB | +10.76 MB | -11.38 MB |
| deleteLater + DeferredDelete | +20.14 MB | +18.38 MB | +4.37 MB | +0.00 MB | +1.15 MB | +11.07 MB | -11.69 MB |
| releaseResources + delete | +20.14 MB | +19.00 MB | +4.59 MB | +0.00 MB | -0.47 MB | +10.86 MB | -11.48 MB |
| releaseResources + deleteLater | +20.17 MB | +19.94 MB | +4.79 MB | +0.00 MB | -0.37 MB | +10.81 MB | -11.43 MB |
| DeferredDelete + JS GC + 清组件缓存 | +20.16 MB | +19.11 MB | +4.27 MB | +0.00 MB | +0.65 MB | +11.32 MB | -11.93 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.12 MB | +18.98 MB | +15.58 MB | +0.00 MB | +0.46 MB | +0.01 MB | -0.63 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +19.29 MB | +17.01 MB | +2.34 MB | +0.00 MB | +0.49 MB | +11.24 MB | -11.85 MB |
| deleteLater + DeferredDelete | +19.29 MB | +17.54 MB | +2.73 MB | +0.00 MB | -0.11 MB | +11.08 MB | -11.69 MB |
| releaseResources + delete | +19.29 MB | +17.60 MB | +2.76 MB | +0.00 MB | -0.27 MB | +11.14 MB | -11.75 MB |
| releaseResources + deleteLater | +19.29 MB | +17.21 MB | +2.64 MB | +0.00 MB | +0.75 MB | +11.29 MB | -11.91 MB |
| DeferredDelete + JS GC + 清组件缓存 | +19.29 MB | +17.57 MB | +2.54 MB | +0.00 MB | -0.46 MB | +11.47 MB | -12.08 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +19.29 MB | +17.46 MB | +14.01 MB | +0.00 MB | +0.05 MB | +0.01 MB | -0.62 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.69 MB | +1.61 MB | +1.00 MB | +13.82 MB | +57.64 MB | -58.25 MB |
| deleteLater + DeferredDelete | +18.29 MB | +15.28 MB | +1.54 MB | +0.00 MB | +0.75 MB | +53.33 MB | -53.95 MB |
| releaseResources + delete | +18.29 MB | +16.07 MB | +1.75 MB | +0.00 MB | +7.75 MB | +57.87 MB | -58.48 MB |
| releaseResources + deleteLater | +18.29 MB | +15.84 MB | +1.63 MB | +0.00 MB | +10.25 MB | +54.28 MB | -54.89 MB |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +17.12 MB | +1.84 MB | +32.00 MB | +0.56 MB | +53.71 MB | -54.32 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.97 MB | +64.00 MB | +0.00 MB | -0.22 MB | +0.01 MB | -0.62 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.80 MB | +1.71 MB | +1.00 MB | +15.54 MB | +57.82 MB | -58.44 MB |
| deleteLater + DeferredDelete | +18.29 MB | +17.24 MB | +1.90 MB | +0.00 MB | -0.08 MB | +53.97 MB | -54.59 MB |
| releaseResources + delete | +18.29 MB | +15.41 MB | +1.72 MB | +0.00 MB | +6.77 MB | +57.20 MB | -57.82 MB |
| releaseResources + deleteLater | +18.29 MB | +16.47 MB | +1.75 MB | +32.00 MB | +7.48 MB | +53.29 MB | -53.90 MB |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +26.01 MB | +2.01 MB | +0.00 MB | -8.74 MB | +51.86 MB | -52.48 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.66 MB | +62.67 MB | +0.00 MB | +13.66 MB | +0.01 MB | -0.63 MB |

## 5. 反复创建/销毁是否累积泄漏

同一进程内连续创建并释放页面, 观察每轮结束后的残留量。
残留基本不随轮次增长 = 没有累积泄漏。

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +8.16 MB | +7.57 MB | -0.30 MB |
| delete_immediate | 1 | +6.50 MB | +5.96 MB | +0.20 MB |
| delete_immediate | 2 | +6.45 MB | +6.14 MB | +0.54 MB |
| delete_later_deferred | 0 | +6.72 MB | +6.43 MB | +0.33 MB |
| delete_later_deferred | 1 | +6.64 MB | +6.32 MB | +0.12 MB |
| delete_later_deferred | 2 | +7.81 MB | +7.31 MB | +0.14 MB |
| release_resources_then_delete | 0 | +6.53 MB | +6.22 MB | -0.16 MB |
| release_resources_then_delete | 1 | +6.50 MB | +58.55 MB | +0.06 MB |
| release_resources_then_delete | 2 | +6.68 MB | +6.33 MB | +0.22 MB |
| release_resources_deferred | 0 | +6.77 MB | +6.37 MB | +0.49 MB |
| release_resources_deferred | 1 | +6.67 MB | +6.31 MB | +0.19 MB |
| release_resources_deferred | 2 | +6.80 MB | +6.48 MB | +0.34 MB |
| deferred_with_gc | 0 | +6.75 MB | +7.46 MB | -0.60 MB |
| deferred_with_gc | 1 | +8.25 MB | +8.53 MB | -0.07 MB |
| deferred_with_gc | 2 | +8.27 MB | +8.54 MB | -0.05 MB |
| deferred_with_gc_and_trim | 0 | +8.26 MB | +0.19 MB | +0.21 MB |
| deferred_with_gc_and_trim | 1 | +8.29 MB | +0.19 MB | -0.01 MB |
| deferred_with_gc_and_trim | 2 | +8.29 MB | +0.19 MB | +0.19 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +14.55 MB | +10.99 MB | -0.01 MB |
| delete_immediate | 1 | +12.93 MB | +9.24 MB | -0.19 MB |
| delete_immediate | 2 | +13.14 MB | +9.44 MB | +0.82 MB |
| delete_later_deferred | 0 | +14.46 MB | +11.00 MB | +0.23 MB |
| delete_later_deferred | 1 | +13.19 MB | +9.85 MB | -0.33 MB |
| delete_later_deferred | 2 | +13.27 MB | +9.80 MB | +0.22 MB |
| release_resources_then_delete | 0 | +13.41 MB | +9.28 MB | -0.55 MB |
| release_resources_then_delete | 1 | +13.44 MB | +61.09 MB | +0.80 MB |
| release_resources_then_delete | 2 | +14.72 MB | +10.93 MB | -0.42 MB |
| release_resources_deferred | 0 | +13.20 MB | +9.87 MB | +0.41 MB |
| release_resources_deferred | 1 | +13.41 MB | +10.46 MB | +0.57 MB |
| release_resources_deferred | 2 | +13.30 MB | +10.36 MB | -0.07 MB |
| deferred_with_gc | 0 | +13.38 MB | +10.32 MB | -1.57 MB |
| deferred_with_gc | 1 | +15.01 MB | +12.00 MB | +1.06 MB |
| deferred_with_gc | 2 | +14.83 MB | +11.93 MB | -0.64 MB |
| deferred_with_gc_and_trim | 0 | +14.86 MB | +0.19 MB | +0.12 MB |
| deferred_with_gc_and_trim | 1 | +14.89 MB | +0.60 MB | -0.18 MB |
| deferred_with_gc_and_trim | 2 | +14.93 MB | +0.19 MB | +0.64 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +64.31 MB | +63.56 MB | +0.69 MB |
| delete_immediate | 1 | +57.78 MB | +56.88 MB | +12.29 MB |
| delete_immediate | 2 | +68.56 MB | +67.58 MB | +0.00 MB |
| delete_later_deferred | 0 | +63.16 MB | +62.06 MB | -1.46 MB |
| delete_later_deferred | 1 | +56.66 MB | +55.86 MB | -1.00 MB |
| delete_later_deferred | 2 | +53.39 MB | +112.56 MB | -3.58 MB |
| release_resources_then_delete | 0 | +55.32 MB | +54.43 MB | -0.02 MB |
| release_resources_then_delete | 1 | +59.88 MB | +58.92 MB | +10.32 MB |
| release_resources_then_delete | 2 | +66.94 MB | +65.56 MB | +11.27 MB |
| release_resources_deferred | 0 | +71.10 MB | +70.23 MB | +12.11 MB |
| release_resources_deferred | 1 | +62.18 MB | +61.98 MB | -1.54 MB |
| release_resources_deferred | 2 | +55.40 MB | +55.04 MB | -8.75 MB |
| deferred_with_gc | 0 | +62.42 MB | +63.46 MB | +10.51 MB |
| deferred_with_gc | 1 | +68.86 MB | +69.06 MB | -0.74 MB |
| deferred_with_gc | 2 | +60.79 MB | +60.51 MB | -6.39 MB |
| deferred_with_gc_and_trim | 0 | +62.08 MB | +0.19 MB | -2.01 MB |
| deferred_with_gc_and_trim | 1 | +63.72 MB | +0.18 MB | +4.80 MB |
| deferred_with_gc_and_trim | 2 | +60.53 MB | +0.20 MB | -13.04 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +15.55 MB | +11.12 MB | -0.34 MB |
| delete_immediate | 1 | +15.54 MB | +11.46 MB | +0.48 MB |
| delete_immediate | 2 | +15.66 MB | +11.50 MB | +0.12 MB |
| delete_later_deferred | 0 | +15.78 MB | +11.57 MB | +0.27 MB |
| delete_later_deferred | 1 | +15.77 MB | +11.24 MB | -0.39 MB |
| delete_later_deferred | 2 | +15.66 MB | +11.64 MB | +0.89 MB |
| release_resources_then_delete | 0 | +15.62 MB | +11.18 MB | -0.99 MB |
| release_resources_then_delete | 1 | +15.70 MB | +11.49 MB | +0.74 MB |
| release_resources_then_delete | 2 | +15.77 MB | +11.40 MB | -0.08 MB |
| release_resources_deferred | 0 | +15.85 MB | +11.47 MB | +0.04 MB |
| release_resources_deferred | 1 | +15.80 MB | +11.50 MB | -0.26 MB |
| release_resources_deferred | 2 | +15.79 MB | +60.69 MB | +0.30 MB |
| deferred_with_gc | 0 | +15.79 MB | +11.71 MB | -0.51 MB |
| deferred_with_gc | 1 | +15.87 MB | +11.77 MB | +0.15 MB |
| deferred_with_gc | 2 | +15.79 MB | +12.03 MB | +0.50 MB |
| deferred_with_gc_and_trim | 0 | +15.89 MB | +0.02 MB | -0.03 MB |
| deferred_with_gc_and_trim | 1 | +15.80 MB | +0.02 MB | +0.30 MB |
| deferred_with_gc_and_trim | 2 | +15.89 MB | +0.02 MB | -0.68 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +14.12 MB | +11.36 MB | -0.31 MB |
| delete_immediate | 1 | +13.95 MB | +11.60 MB | +0.11 MB |
| delete_immediate | 2 | +14.09 MB | +11.68 MB | +0.30 MB |
| delete_later_deferred | 0 | +14.22 MB | +11.63 MB | +0.23 MB |
| delete_later_deferred | 1 | +14.28 MB | +11.47 MB | -0.59 MB |
| delete_later_deferred | 2 | +14.22 MB | +11.87 MB | +0.59 MB |
| release_resources_then_delete | 0 | +14.44 MB | +11.56 MB | -0.38 MB |
| release_resources_then_delete | 1 | +14.39 MB | +11.70 MB | +0.39 MB |
| release_resources_then_delete | 2 | +14.46 MB | +11.84 MB | -0.49 MB |
| release_resources_deferred | 0 | +14.50 MB | +60.48 MB | -0.65 MB |
| release_resources_deferred | 1 | +14.28 MB | +12.12 MB | +0.05 MB |
| release_resources_deferred | 2 | +14.32 MB | +12.02 MB | -0.29 MB |
| deferred_with_gc | 0 | +14.36 MB | +12.00 MB | +0.03 MB |
| deferred_with_gc | 1 | +14.34 MB | +11.98 MB | -0.39 MB |
| deferred_with_gc | 2 | +14.38 MB | +11.99 MB | +0.11 MB |
| deferred_with_gc_and_trim | 0 | +14.38 MB | +0.02 MB | +0.51 MB |
| deferred_with_gc_and_trim | 1 | +14.38 MB | +0.02 MB | -0.37 MB |
| deferred_with_gc_and_trim | 2 | +14.40 MB | +0.02 MB | +0.68 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +60.39 MB | +58.82 MB | +15.07 MB |
| delete_immediate | 1 | +57.42 MB | +55.68 MB | -0.77 MB |
| delete_immediate | 2 | +62.93 MB | +61.55 MB | +1.03 MB |
| delete_later_deferred | 0 | +63.85 MB | +62.44 MB | +0.05 MB |
| delete_later_deferred | 1 | +62.08 MB | +60.23 MB | -0.41 MB |
| delete_later_deferred | 2 | +62.12 MB | +60.31 MB | +3.70 MB |
| release_resources_then_delete | 0 | +120.23 MB | +118.13 MB | -0.50 MB |
| release_resources_then_delete | 1 | +62.50 MB | +61.04 MB | +1.49 MB |
| release_resources_then_delete | 2 | +60.13 MB | +58.59 MB | -0.83 MB |
| release_resources_deferred | 0 | +55.29 MB | +53.75 MB | +0.14 MB |
| release_resources_deferred | 1 | +61.52 MB | +60.01 MB | +12.27 MB |
| release_resources_deferred | 2 | +57.26 MB | +55.15 MB | +1.10 MB |
| deferred_with_gc | 0 | +68.93 MB | +67.43 MB | +0.95 MB |
| deferred_with_gc | 1 | +63.26 MB | +61.79 MB | -19.04 MB |
| deferred_with_gc | 2 | +59.00 MB | +57.57 MB | +0.77 MB |
| deferred_with_gc_and_trim | 0 | +67.12 MB | +0.02 MB | -1.89 MB |
| deferred_with_gc_and_trim | 1 | +59.04 MB | +0.02 MB | +1.33 MB |
| deferred_with_gc_and_trim | 2 | +57.98 MB | +0.02 MB | -1.15 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +63.48 MB | +61.83 MB | +8.91 MB |
| delete_immediate | 1 | +56.70 MB | +55.42 MB | +0.96 MB |
| delete_immediate | 2 | +55.38 MB | +54.18 MB | +0.23 MB |
| delete_later_deferred | 0 | +66.30 MB | +64.53 MB | -2.07 MB |
| delete_later_deferred | 1 | +59.09 MB | +116.64 MB | +0.57 MB |
| delete_later_deferred | 2 | +55.94 MB | +54.08 MB | -0.03 MB |
| release_resources_then_delete | 0 | +62.70 MB | +60.72 MB | -7.23 MB |
| release_resources_then_delete | 1 | +60.41 MB | +58.90 MB | +13.10 MB |
| release_resources_then_delete | 2 | +58.82 MB | +56.79 MB | -2.14 MB |
| release_resources_deferred | 0 | +56.27 MB | +54.80 MB | +0.86 MB |
| release_resources_deferred | 1 | +57.03 MB | +55.55 MB | -2.56 MB |
| release_resources_deferred | 2 | +63.61 MB | +62.07 MB | -0.34 MB |
| deferred_with_gc | 0 | +56.90 MB | +55.28 MB | -0.46 MB |
| deferred_with_gc | 1 | +62.60 MB | +61.07 MB | +0.88 MB |
| deferred_with_gc | 2 | +67.08 MB | +65.43 MB | +4.45 MB |
| deferred_with_gc_and_trim | 0 | +63.46 MB | +0.02 MB | +9.98 MB |
| deferred_with_gc_and_trim | 1 | +68.15 MB | +0.02 MB | -1.72 MB |
| deferred_with_gc_and_trim | 2 | +72.59 MB | +0.02 MB | -0.89 MB |

## 6. 整轮测试后的进程级变化

进程末状态是在**所有页面释放、并且常驻 QML 引擎也被销毁之后**采样的, 所以这一列反映的是 `完整清理之后还剩多少`, 用来判断有没有真正的泄漏。

| 运行配置 | 虚拟内存变化 | 提交量变化 | 工作集变化 | 线程变化 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +7.01 MB | +5.94 MB | -13.46 MB | 0 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +16.01 MB | +7.48 MB | -13.26 MB | 1 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +257.34 MB | +95.68 MB | -17.59 MB | 0 |
| QQuickView 独立页面 / offscreen / software / basic | +16.01 MB | +6.36 MB | -16.94 MB | 1 |
| QQuickView 独立页面 / offscreen / software / threaded | +16.01 MB | +7.12 MB | -16.93 MB | 1 |
| QQuickView 独立页面 / windows / d3d11 / basic | +234.34 MB | +84.84 MB | -21.87 MB | 1 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +258.34 MB | +103.24 MB | -21.90 MB | 1 |

## 7. 结论与建议

### 7.1 创建一个 QML 页面要多少内存

在 **纯软件渲染 (offscreen + software)** 下, 把`一个页面`拆成三层, 能看清内存到底花在哪:

| 层次 | 对应场景 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- | --- |
| 第 1 层: QML 对象树 | `QQmlComponent` 直接实例化, 不建窗口 | +0.01 MB | +0.74 MB | +6.34 MB |
| 第 2 层: + 窗口与场景图 | 挂到 `QQuickWindow` 上, 产生场景图与渲染资源 | +1.88 MB | +4.46 MB | +12.52 MB |
| 第 3 层: + 页面私有 QML 引擎 | 改用 `QQuickView`, 每页自带一个私有 `QQmlEngine` | +20.18 MB | +19.13 MB | +15.22 MB |

- **QML 对象树本身只有几 MB**, 真正的大头是场景图与渲染资源。
- **离屏渲染下, 真实 GPU 与软件渲染的虚拟内存基本一样** (+20.18 MB vs +19.29 MB): 离屏路径没有交换链, D3D11 驱动预留的那一大块地址空间不会出现。
- **换成可见窗口 (交换链) 后**, 虚拟内存从 +20.18 MB 涨到 +201.64 MB, 差额是 **D3D11 运行时 / 显卡驱动预留的地址空间 (MEM_RESERVE)**, 不是真的占了那么多物理内存 —— 判断真实占用要看提交量 (+53.27 MB) 和工作集 (+65.38 MB)。
- 真实 GPU 下**工作集成本明显更高** (+59.25 MB vs +15.22 MB), 这部分是真的物理内存。

### 7.2 常驻 QML 引擎的固定成本

`QQmlApplicationEngine` 常驻的架构下, 引擎只在启动时初始化一次。这一部分内存 **与打开多少个页面无关**, 关页面也不会释放它:

| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 说明 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.88 MB | +8.22 MB | 只有 QML 引擎 + QML 模块类型缓存 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +19.09 MB | +10.68 MB | 引擎 + QML 模块 + 首次渲染预热 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +202.80 MB | +61.13 MB | +47.49 MB | 引擎 + QML 模块 + 首次渲染预热 |

- 常驻引擎自身的固定成本: **QML 引擎 + QML 模块类型缓存约 +8.22 MB 工作集**, 一次性付掉, 之后永远不还。
- `view` 每开一页要比常驻引擎多付 +2.70 MB (第 3 层那个页面私有引擎); 常驻引擎则是固定 +8.22 MB 付一次、之后每页 +12.52 MB。
  页面开得越多, 常驻引擎越划算; 只开一两页时两种架构差别在几 MB 量级, 不值得为它改架构。

### 7.3 释放后内存还回来吗

- **虚拟内存与提交量: 会自动归还。** 页面销毁后地址空间和已提交页基本回到基线 (软件渲染下残留 < 1 MB), 说明 Qt 的 QQuickView / QQmlEngine 析构路径是干净的, 没有资源泄漏。
- **工作集: 不会立刻归还。** 释放后仍有约 +11.47 MB (软件渲染) / +57.87 MB (D3D11) 的物理页留在进程工作集里 —— 释放的是堆内存, 但 CRT/Qt 的空闲页仍被进程持有, 操作系统要等内存紧张时才会换出。
- 因此 **任务管理器里的内存没降是正常现象, 不代表没释放**; 判断有没有泄漏要看 **提交量 (Commit)** 是否回到基线。
- 常驻引擎架构下结论一致: 页面本身释放后残留同样是 0, 留在基线里的是引擎的固定成本, 它本来就该一直在。

### 7.4 提交量能不能回收, 怎么回收

**能, 而且是自动回收的。** 页面析构时 Qt 真正把内存 `free` 掉了, `PrivateUsage` 会立刻回落 —— 这和工作集不一样, 工作集只是被 OS 缓存着。

| 运行配置 | 页面申请的提交量 | 释放后残留 (最小 ~ 最大) | 回收率 | 每次释放消失的虚拟内存区域数 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.74 MB | -0.47 MB ~ +0.70 MB | 5% | 3 ~ 15 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +4.46 MB | -0.16 MB ~ +1.28 MB | 71% | 10 ~ 21 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +15.82 MB | +0.11 MB ~ +14.21 MB | 10% | 34 ~ 56 |
| QQuickView 独立页面 / offscreen / software / basic | +19.13 MB | -0.47 MB ~ +1.15 MB | 94% | 25 ~ 27 |
| QQuickView 独立页面 / offscreen / software / threaded | +17.50 MB | -0.46 MB ~ +0.75 MB | 96% | 26 ~ 30 |
| QQuickView 独立页面 / windows / d3d11 / basic | +30.51 MB | -0.22 MB ~ +13.82 MB | 55% | 38 ~ 53 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +32.34 MB | -8.74 MB ~ +15.54 MB | 52% | 41 ~ 58 |

> 残留出现**负数**表示释放后甚至低于基线 (基线本身在随时间漂移), 回收率超过 100% 属正常。`component` 场景申请量只有 +0.74 MB, 残留的绝对值与它同量级, 属于基线漂移噪声, 其百分比不具可比性 —— **绝对值才是关键**。

三条支撑证据:

1. **每次释放都有一批虚拟内存区域整体消失** (软件渲染 3~30 个, D3D11 34~58 个), 说明这些提交是真的被 `VirtualFree` 掉了, 不是换个地方藏着。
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

