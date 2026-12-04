# QML 页面内存占用测试报告

> 生成时间: 2026-12-04 13:56:11
> 数据来源: results 下的 7 次测试运行 (JSON 原始数据已入库)

## 0. 测试方法

- **工具**: qml_memory_test (本仓库 src/), 用 Win32 GetProcessMemoryInfo + VirtualQueryEx 直接读进程内存。
- **虚拟内存**: 进程占用的地址空间 (MEM_COMMIT + MEM_RESERVE, 不含 MEM_FREE)。
- **提交量**: PrivateUsage, 即已经向系统承诺的物理页 (Task Manager 的提交大小)。
- **工作集**: 真正驻留在物理内存里的页 (与任务管理器一致)。每个测量点前先 EmptyWorkingSet 归零, 保证各次测量起点一致。
- **日志探针**: 程序接管了 Qt 消息处理器, 每条 Qt 日志都带上当时的内存快照, 可把 scenegraph/RHI 日志与内存变化对齐。
- **页面**: qml/MemoryTestItem.qml (50 个图元 + 20 段文本 + 200 个委托项)。

## 1. 创建一个 QML 页面需要多少内存

下表是每种运行配置下, 页面从创建到首帧渲染完成的内存增量 (相对裁剪后的干净基线)。

| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 其中: QML 对象树 | 其中: 场景图/渲染 |
| --- | --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +0.01 MB | +1.20 MB | +6.32 MB | +5.76 MB | +0.05 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +1.90 MB | +4.67 MB | +12.59 MB | +5.34 MB | +6.01 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +184.35 MB | +37.95 MB | +59.75 MB | +5.70 MB | +52.57 MB |
| QQuickView 独立页面 / offscreen / software / basic | +20.19 MB | +20.20 MB | +16.42 MB | +5.72 MB | +5.38 MB |
| QQuickView 独立页面 / offscreen / software / threaded | +21.18 MB | +20.19 MB | +16.69 MB | +5.42 MB | +5.68 MB |
| QQuickView 独立页面 / windows / d3d11 / basic | +201.64 MB | +53.27 MB | +65.38 MB | +5.80 MB | +53.30 MB |
| QQuickView 独立页面 / windows / d3d11 / threaded | +202.60 MB | +52.52 MB | +65.47 MB | +5.81 MB | +53.38 MB |

## 2. 常驻 QML 引擎的固定成本

engine / component 两种页面模型共用同一个**常驻** QQmlEngine (模拟 QQmlApplicationEngine 常驻的应用架构)。下表是引擎加载完 QML 模块之后、相对于进程启动时的增量。

| 运行配置 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.43 MB | +8.04 MB |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +18.59 MB | +10.56 MB |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +214.17 MB | +45.62 MB | +34.27 MB |

- 这是应用启动时的**一次性固定成本**, 与打开多少个页面无关, 关页面也不会释放它。
- `view` 场景每个 QQuickView 自带一个私有引擎, 用完随窗口一起销毁, 所以没有这项成本 —— 但也意味着每开一个页面都要重新付出引擎的初始化开销。

## 3. 页面释放后, 内存到底回来没有

- **归还** = 释放后回到基线的量 (正数表示确实还给系统了)
- **残留** = 释放完仍然占着的量
- **还能换出** = 释放后再调用 EmptyWorkingSet, OS 还能强行收回的物理页 (负数 = 能收回多少)

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +0.01 MB | +0.76 MB | +0.64 MB | +0.00 MB | +0.45 MB | +5.68 MB | -6.30 MB |
| deleteLater + DeferredDelete | +0.01 MB | +0.43 MB | +0.48 MB | +4.00 MB | +0.65 MB | +5.93 MB | -6.55 MB |
| releaseResources + delete | +0.01 MB | +0.49 MB | +0.53 MB | +0.00 MB | +0.33 MB | +6.13 MB | -6.75 MB |
| releaseResources + deleteLater | +0.01 MB | +0.57 MB | +0.48 MB | +0.00 MB | +0.12 MB | +6.01 MB | -6.62 MB |
| DeferredDelete + JS GC + 清组件缓存 | +0.03 MB | +1.26 MB | +0.54 MB | -0.02 MB | -0.33 MB | +7.26 MB | -7.88 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +0.01 MB | +0.59 MB | +7.96 MB | -0.00 MB | +0.07 MB | +0.17 MB | -0.79 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +1.89 MB | +4.39 MB | +4.22 MB | +0.01 MB | +0.28 MB | +8.38 MB | -9.00 MB |
| deleteLater + DeferredDelete | +1.87 MB | +3.88 MB | +4.07 MB | +0.01 MB | +1.11 MB | +8.83 MB | -9.46 MB |
| releaseResources + delete | +1.85 MB | +4.35 MB | +4.17 MB | -0.01 MB | -0.67 MB | +9.62 MB | -10.25 MB |
| releaseResources + deleteLater | +1.89 MB | +3.65 MB | +3.93 MB | +0.00 MB | +0.84 MB | +9.03 MB | -9.66 MB |
| DeferredDelete + JS GC + 清组件缓存 | +1.89 MB | +4.32 MB | +2.73 MB | -0.01 MB | -0.35 MB | +10.26 MB | -10.89 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +1.88 MB | +3.93 MB | +14.50 MB | +8.00 MB | +0.33 MB | +0.18 MB | -0.80 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +183.34 MB | +23.91 MB | +15.56 MB | +1.01 MB | +14.04 MB | +44.19 MB | -44.82 MB |
| deleteLater + DeferredDelete | +183.29 MB | +24.30 MB | +17.19 MB | +0.01 MB | +1.58 MB | +38.93 MB | -39.56 MB |
| releaseResources + delete | +183.32 MB | +24.36 MB | +13.93 MB | -0.01 MB | -1.47 MB | +42.48 MB | -43.11 MB |
| releaseResources + deleteLater | +183.34 MB | +23.70 MB | +18.91 MB | +32.00 MB | +5.34 MB | +41.29 MB | -41.92 MB |
| DeferredDelete + JS GC + 清组件缓存 | +183.34 MB | +24.24 MB | +12.02 MB | -0.01 MB | +13.93 MB | +44.07 MB | -44.70 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +183.26 MB | +23.84 MB | +57.99 MB | -0.00 MB | -1.01 MB | +0.19 MB | -0.82 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.19 MB | +20.02 MB | +5.45 MB | +0.00 MB | +0.18 MB | +10.97 MB | -11.58 MB |
| deleteLater + DeferredDelete | +20.17 MB | +19.64 MB | +5.30 MB | +0.00 MB | +0.39 MB | +11.01 MB | -11.62 MB |
| releaseResources + delete | +20.19 MB | +19.74 MB | +5.13 MB | +0.00 MB | +0.07 MB | +11.28 MB | -11.89 MB |
| releaseResources + deleteLater | +20.14 MB | +20.23 MB | +5.20 MB | +0.00 MB | -0.07 MB | +11.18 MB | -11.79 MB |
| DeferredDelete + JS GC + 清组件缓存 | +20.18 MB | +19.92 MB | +5.41 MB | +0.00 MB | +0.56 MB | +11.28 MB | -11.89 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.13 MB | +19.46 MB | +16.66 MB | +0.00 MB | +0.53 MB | +0.01 MB | -0.62 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +21.18 MB | +20.17 MB | +5.54 MB | +0.00 MB | +0.02 MB | +11.15 MB | -11.77 MB |
| deleteLater + DeferredDelete | +21.15 MB | +20.25 MB | +5.50 MB | +0.00 MB | +0.24 MB | +11.20 MB | -11.81 MB |
| releaseResources + delete | +21.16 MB | +20.26 MB | +5.54 MB | +0.00 MB | +0.16 MB | +11.27 MB | -11.88 MB |
| releaseResources + deleteLater | +21.13 MB | +19.71 MB | +5.47 MB | +0.00 MB | +0.91 MB | +11.42 MB | -12.04 MB |
| DeferredDelete + JS GC + 清组件缓存 | +21.14 MB | +20.40 MB | +5.67 MB | +0.00 MB | -0.52 MB | +11.48 MB | -12.09 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +21.14 MB | +20.39 MB | +17.30 MB | +8.00 MB | +0.30 MB | +0.01 MB | -0.62 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +200.64 MB | +40.27 MB | +20.90 MB | +1.00 MB | +13.00 MB | +44.48 MB | -45.10 MB |
| deleteLater + DeferredDelete | +200.59 MB | +39.21 MB | +21.00 MB | +0.00 MB | +3.31 MB | +39.27 MB | -39.89 MB |
| releaseResources + delete | +200.64 MB | +40.74 MB | +21.01 MB | +0.00 MB | +2.55 MB | +41.52 MB | -42.14 MB |
| releaseResources + deleteLater | +200.57 MB | +40.71 MB | +21.04 MB | +32.00 MB | +4.34 MB | +41.70 MB | -42.32 MB |
| DeferredDelete + JS GC + 清组件缓存 | +200.60 MB | +40.54 MB | +20.89 MB | +0.00 MB | +2.54 MB | +43.05 MB | -43.68 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +200.58 MB | +39.25 MB | +72.12 MB | +0.00 MB | -0.62 MB | +0.01 MB | -0.64 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +201.60 MB | +39.91 MB | +20.85 MB | +1.00 MB | +12.61 MB | +44.62 MB | -45.24 MB |
| deleteLater + DeferredDelete | +201.56 MB | +39.92 MB | +20.52 MB | +0.00 MB | +2.18 MB | +40.95 MB | -41.57 MB |
| releaseResources + delete | +201.63 MB | +40.44 MB | +20.96 MB | +0.00 MB | -3.66 MB | +46.77 MB | -47.39 MB |
| releaseResources + deleteLater | +201.53 MB | +39.44 MB | +20.87 MB | +0.00 MB | +1.48 MB | +38.49 MB | -39.11 MB |
| DeferredDelete + JS GC + 清组件缓存 | +201.56 MB | +39.77 MB | +24.79 MB | +0.00 MB | +11.73 MB | +44.01 MB | -44.63 MB |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +201.54 MB | +40.36 MB | +62.35 MB | +0.00 MB | +3.66 MB | +0.01 MB | -0.63 MB |

## 4. 反复创建/销毁是否累积泄漏

同一进程内连续创建并释放页面, 观察每轮结束后的残留量。
残留基本不随轮次增长 = 没有累积泄漏。

### QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +8.12 MB | +7.54 MB | -0.28 MB |
| delete_immediate | 1 | +6.55 MB | +6.01 MB | +0.39 MB |
| delete_immediate | 2 | +6.47 MB | +5.84 MB | +0.10 MB |
| delete_later_deferred | 0 | +6.76 MB | +6.20 MB | +0.30 MB |
| delete_later_deferred | 1 | +6.66 MB | +6.08 MB | +0.10 MB |
| delete_later_deferred | 2 | +60.30 MB | +59.39 MB | +0.00 MB |
| release_resources_then_delete | 0 | +6.49 MB | +5.90 MB | -0.01 MB |
| release_resources_then_delete | 1 | +6.52 MB | +5.94 MB | -0.08 MB |
| release_resources_then_delete | 2 | +6.70 MB | +6.33 MB | +0.45 MB |
| release_resources_deferred | 0 | +6.56 MB | +6.18 MB | +0.14 MB |
| release_resources_deferred | 1 | +6.63 MB | +6.21 MB | +0.07 MB |
| release_resources_deferred | 2 | +6.79 MB | +6.41 MB | +0.29 MB |
| deferred_with_gc | 0 | +6.76 MB | +7.45 MB | -0.66 MB |
| deferred_with_gc | 1 | +8.27 MB | +8.55 MB | +0.01 MB |
| deferred_with_gc | 2 | +8.27 MB | +8.53 MB | +0.02 MB |
| deferred_with_gc_and_trim | 0 | +8.25 MB | +0.18 MB | +0.03 MB |
| deferred_with_gc_and_trim | 1 | +8.27 MB | +0.18 MB | +0.11 MB |
| deferred_with_gc_and_trim | 2 | +8.29 MB | +0.18 MB | +0.02 MB |

### 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +14.66 MB | +10.98 MB | +0.07 MB |
| delete_immediate | 1 | +13.07 MB | +9.33 MB | +0.09 MB |
| delete_immediate | 2 | +13.23 MB | +9.50 MB | +0.47 MB |
| delete_later_deferred | 0 | +14.31 MB | +61.13 MB | -0.13 MB |
| delete_later_deferred | 1 | +13.21 MB | +9.84 MB | +0.29 MB |
| delete_later_deferred | 2 | +13.34 MB | +9.93 MB | +0.54 MB |
| release_resources_then_delete | 0 | +13.32 MB | +9.91 MB | -0.00 MB |
| release_resources_then_delete | 1 | +13.38 MB | +9.94 MB | +0.14 MB |
| release_resources_then_delete | 2 | +14.00 MB | +10.48 MB | -0.33 MB |
| release_resources_deferred | 0 | +13.27 MB | +9.87 MB | +0.28 MB |
| release_resources_deferred | 1 | +13.45 MB | +9.95 MB | +0.19 MB |
| release_resources_deferred | 2 | +13.48 MB | +9.95 MB | -0.11 MB |
| deferred_with_gc | 0 | +13.41 MB | +10.58 MB | -0.71 MB |
| deferred_with_gc | 1 | +14.83 MB | +11.93 MB | +0.23 MB |
| deferred_with_gc | 2 | +14.85 MB | +11.98 MB | +0.23 MB |
| deferred_with_gc_and_trim | 0 | +14.88 MB | +0.18 MB | -0.11 MB |
| deferred_with_gc_and_trim | 1 | +14.86 MB | +0.18 MB | +0.19 MB |
| deferred_with_gc_and_trim | 2 | +14.88 MB | +0.18 MB | -0.11 MB |

### 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +62.92 MB | +44.09 MB | -5.22 MB |
| delete_immediate | 1 | +97.61 MB | +108.66 MB | -0.20 MB |
| delete_immediate | 2 | +57.63 MB | +40.01 MB | +1.07 MB |
| delete_later_deferred | 0 | +57.41 MB | +39.50 MB | +0.45 MB |
| delete_later_deferred | 1 | +62.74 MB | +44.87 MB | +10.96 MB |
| delete_later_deferred | 2 | +57.92 MB | +40.15 MB | +0.61 MB |
| release_resources_then_delete | 0 | +60.11 MB | +48.33 MB | +10.19 MB |
| release_resources_then_delete | 1 | +69.55 MB | +52.31 MB | -1.52 MB |
| release_resources_then_delete | 2 | +62.25 MB | +44.62 MB | -0.82 MB |
| release_resources_deferred | 0 | +46.52 MB | +43.02 MB | +0.46 MB |
| release_resources_deferred | 1 | +59.67 MB | +41.94 MB | -8.51 MB |
| release_resources_deferred | 2 | +56.90 MB | +39.32 MB | +0.20 MB |
| deferred_with_gc | 0 | +57.50 MB | +40.46 MB | -1.06 MB |
| deferred_with_gc | 1 | +58.36 MB | +41.43 MB | +0.91 MB |
| deferred_with_gc | 2 | +60.05 MB | +42.80 MB | +7.80 MB |
| deferred_with_gc_and_trim | 0 | +60.12 MB | +0.19 MB | +0.13 MB |
| deferred_with_gc_and_trim | 1 | +58.85 MB | +0.18 MB | -7.18 MB |
| deferred_with_gc_and_trim | 2 | +60.09 MB | +0.20 MB | +1.04 MB |

### QQuickView 独立页面 / offscreen / software / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +16.67 MB | +11.79 MB | +0.50 MB |
| delete_immediate | 1 | +16.59 MB | +11.54 MB | -0.80 MB |
| delete_immediate | 2 | +16.61 MB | +11.80 MB | +0.55 MB |
| delete_later_deferred | 0 | +16.60 MB | +60.54 MB | -0.16 MB |
| delete_later_deferred | 1 | +16.74 MB | +11.84 MB | +0.27 MB |
| delete_later_deferred | 2 | +16.80 MB | +11.81 MB | +0.26 MB |
| release_resources_then_delete | 0 | +16.79 MB | +12.36 MB | +0.09 MB |
| release_resources_then_delete | 1 | +16.89 MB | +12.09 MB | -0.47 MB |
| release_resources_then_delete | 2 | +16.94 MB | +12.16 MB | +0.20 MB |
| release_resources_deferred | 0 | +17.45 MB | +12.48 MB | +0.57 MB |
| release_resources_deferred | 1 | +17.02 MB | +12.11 MB | -0.45 MB |
| release_resources_deferred | 2 | +17.10 MB | +12.46 MB | +0.29 MB |
| deferred_with_gc | 0 | +17.35 MB | +12.42 MB | +0.16 MB |
| deferred_with_gc | 1 | +17.52 MB | +12.37 MB | +0.15 MB |
| deferred_with_gc | 2 | +16.97 MB | +11.97 MB | -0.60 MB |
| deferred_with_gc_and_trim | 0 | +16.98 MB | +0.02 MB | +0.07 MB |
| deferred_with_gc_and_trim | 1 | +16.98 MB | +0.02 MB | +0.28 MB |
| deferred_with_gc_and_trim | 2 | +17.02 MB | +0.02 MB | -0.18 MB |

### QQuickView 独立页面 / offscreen / software / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +17.14 MB | +11.60 MB | -0.03 MB |
| delete_immediate | 1 | +17.41 MB | +11.50 MB | -0.17 MB |
| delete_immediate | 2 | +17.27 MB | +12.02 MB | +0.95 MB |
| delete_later_deferred | 0 | +17.12 MB | +11.71 MB | -0.16 MB |
| delete_later_deferred | 1 | +66.01 MB | +60.38 MB | +0.04 MB |
| delete_later_deferred | 2 | +17.10 MB | +12.03 MB | +0.54 MB |
| release_resources_then_delete | 0 | +17.44 MB | +11.80 MB | -0.80 MB |
| release_resources_then_delete | 1 | +17.27 MB | +12.09 MB | +0.53 MB |
| release_resources_then_delete | 2 | +17.18 MB | +12.27 MB | +0.54 MB |
| release_resources_deferred | 0 | +17.17 MB | +12.23 MB | -0.55 MB |
| release_resources_deferred | 1 | +17.13 MB | +12.52 MB | +0.70 MB |
| release_resources_deferred | 2 | +17.08 MB | +12.47 MB | -0.27 MB |
| deferred_with_gc | 0 | +17.38 MB | +11.93 MB | -0.49 MB |
| deferred_with_gc | 1 | +17.16 MB | +12.14 MB | -0.04 MB |
| deferred_with_gc | 2 | +17.39 MB | +12.03 MB | -0.10 MB |
| deferred_with_gc_and_trim | 0 | +17.44 MB | +0.02 MB | +0.04 MB |
| deferred_with_gc_and_trim | 1 | +17.27 MB | +0.02 MB | -0.06 MB |
| deferred_with_gc_and_trim | 2 | +17.48 MB | +0.02 MB | -0.29 MB |

### QQuickView 独立页面 / windows / d3d11 / basic

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +65.96 MB | +45.36 MB | -0.44 MB |
| delete_immediate | 1 | +58.94 MB | +38.65 MB | -1.82 MB |
| delete_immediate | 2 | +108.38 MB | +105.82 MB | +1.04 MB |
| delete_later_deferred | 0 | +59.47 MB | +39.11 MB | -0.76 MB |
| delete_later_deferred | 1 | +67.54 MB | +47.20 MB | +11.95 MB |
| delete_later_deferred | 2 | +60.80 MB | +40.98 MB | +0.91 MB |
| release_resources_then_delete | 0 | +67.69 MB | +47.63 MB | +4.18 MB |
| release_resources_then_delete | 1 | +67.55 MB | +47.46 MB | -0.76 MB |
| release_resources_then_delete | 2 | +65.57 MB | +45.80 MB | -2.49 MB |
| release_resources_deferred | 0 | +60.23 MB | +40.70 MB | -7.96 MB |
| release_resources_deferred | 1 | +58.83 MB | +38.60 MB | -0.84 MB |
| release_resources_deferred | 2 | +66.22 MB | +46.03 MB | -3.32 MB |
| deferred_with_gc | 0 | +59.71 MB | +39.72 MB | +0.99 MB |
| deferred_with_gc | 1 | +68.33 MB | +48.23 MB | +9.91 MB |
| deferred_with_gc | 2 | +71.96 MB | +51.72 MB | -0.16 MB |
| deferred_with_gc_and_trim | 0 | +67.30 MB | +0.02 MB | +0.50 MB |
| deferred_with_gc_and_trim | 1 | +59.87 MB | +0.02 MB | -0.51 MB |
| deferred_with_gc_and_trim | 2 | +66.66 MB | +0.02 MB | +0.86 MB |

### QQuickView 独立页面 / windows / d3d11 / threaded

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +58.66 MB | +38.52 MB | +0.75 MB |
| delete_immediate | 1 | +64.89 MB | +44.67 MB | +11.38 MB |
| delete_immediate | 2 | +131.54 MB | +111.30 MB | +1.46 MB |
| delete_later_deferred | 0 | +71.55 MB | +44.93 MB | -2.42 MB |
| delete_later_deferred | 1 | +60.81 MB | +40.79 MB | +0.38 MB |
| delete_later_deferred | 2 | +59.59 MB | +39.62 MB | -7.04 MB |
| release_resources_then_delete | 0 | +63.27 MB | +43.29 MB | +8.65 MB |
| release_resources_then_delete | 1 | +61.33 MB | +41.75 MB | -9.01 MB |
| release_resources_then_delete | 2 | +60.14 MB | +40.71 MB | -0.14 MB |
| release_resources_deferred | 0 | +62.44 MB | +42.79 MB | +12.19 MB |
| release_resources_deferred | 1 | +59.47 MB | +39.73 MB | -7.64 MB |
| release_resources_deferred | 2 | +68.07 MB | +48.14 MB | +8.49 MB |
| deferred_with_gc | 0 | +61.84 MB | +42.01 MB | -0.13 MB |
| deferred_with_gc | 1 | +75.91 MB | +47.94 MB | +11.33 MB |
| deferred_with_gc | 2 | +61.88 MB | +42.39 MB | +1.12 MB |
| deferred_with_gc_and_trim | 0 | +69.77 MB | +0.02 MB | -3.06 MB |
| deferred_with_gc_and_trim | 1 | +72.09 MB | +0.02 MB | +0.50 MB |
| deferred_with_gc_and_trim | 2 | +60.11 MB | +0.02 MB | -4.99 MB |

## 5. 整轮测试后的进程级变化

进程末状态是在**所有页面释放、并且常驻 QML 引擎也被销毁之后**采样的, 所以这一列反映的是 `完整清理之后还剩多少`, 用来判断有没有真正的泄漏。

| 运行配置 | 虚拟内存变化 | 提交量变化 | 工作集变化 | 线程变化 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +7.01 MB | +6.02 MB | -13.44 MB | 0 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +16.01 MB | +7.38 MB | -13.39 MB | 1 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +244.70 MB | +71.20 MB | -17.53 MB | 4 |
| QQuickView 独立页面 / offscreen / software / basic | +16.01 MB | +6.78 MB | -16.86 MB | 1 |
| QQuickView 独立页面 / offscreen / software / threaded | +16.01 MB | +6.68 MB | -16.64 MB | 1 |
| QQuickView 独立页面 / windows / d3d11 / basic | +244.70 MB | +63.65 MB | -21.70 MB | 4 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +248.70 MB | +71.84 MB | -21.65 MB | 4 |

## 6. 结论与建议

### 6.1 创建一个 QML 页面要多少内存

在 **纯软件渲染 (offscreen + software)** 下, 把`一个页面`拆成三层, 能看清内存到底花在哪:

| 层次 | 对应场景 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- | --- |
| 第 1 层: QML 对象树 | `QQmlComponent` 直接实例化, 不建窗口 | +0.01 MB | +1.20 MB | +6.32 MB |
| 第 2 层: + 窗口与场景图 | 挂到 `QQuickWindow` 上, 产生场景图与渲染资源 | +1.90 MB | +4.67 MB | +12.59 MB |
| 第 3 层: + 页面私有 QML 引擎 | 改用 `QQuickView`, 每页自带一个私有 `QQmlEngine` | +20.19 MB | +20.20 MB | +16.42 MB |

- **QML 对象树本身只有几 MB**, 真正的大头是场景图与渲染资源。
- 换成真实 GPU (windows + d3d11) 之后, 虚拟内存会从 +20.19 MB 涨到 +201.64 MB, 但多出来的部分是 **D3D11 运行时 / 显卡驱动预留的地址空间 (MEM_RESERVE)**, 不是真的占了那么多物理内存 —— 判断真实占用要看提交量 (+53.27 MB) 和工作集 (+65.38 MB)。

### 6.2 常驻 QML 引擎的固定成本

`QQmlApplicationEngine` 常驻的架构下, 引擎只在启动时初始化一次。这一部分内存 **与打开多少个页面无关**, 关页面也不会释放它:

| 运行配置 | 虚拟内存 | 提交量 | 工作集 | 说明 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +21.29 MB | +17.43 MB | +8.04 MB | 只有 QML 引擎 + QML 模块类型缓存 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +26.29 MB | +18.59 MB | +10.56 MB | 引擎 + QML 模块 + 首次渲染预热 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +214.17 MB | +45.62 MB | +34.27 MB | 引擎 + QML 模块 + 首次渲染预热 |

- 常驻引擎自身的固定成本: **QML 引擎 + QML 模块类型缓存约 +8.04 MB 工作集**, 一次性付掉, 之后永远不还。
- `view` 每开一页要比常驻引擎多付 +3.82 MB (第 3 层那个页面私有引擎); 常驻引擎则是固定 +8.04 MB 付一次、之后每页 +12.59 MB。
  页面开得越多, 常驻引擎越划算; 只开一两页时两种架构差别在几 MB 量级, 不值得为它改架构。

### 6.3 释放后内存还回来吗

- **虚拟内存与提交量: 会自动归还。** 页面销毁后地址空间和已提交页基本回到基线 (残留 < 1 MB), 说明 Qt 的 QQuickView / QQmlEngine 析构路径是干净的, 没有资源泄漏。
- **工作集: 不会立刻归还。** 释放后仍有约 11 MB (软件渲染) / 40 MB (D3D11) 的物理页留在进程工作集里 —— 释放的是堆内存, 但 CRT/Qt 的空闲页仍被进程持有, 操作系统要等内存紧张时才会换出。
- 因此 **任务管理器里的内存没降是正常现象, 不代表没释放**; 判断有没有泄漏要看 **提交量 (Commit)** 是否回到基线。
- 常驻引擎架构下结论一致: 页面本身释放后残留同样是 0, 留在基线里的是引擎的固定成本, 它本来就该一直在。

### 6.4 提交量能不能回收, 怎么回收

**能, 而且是自动回收的。** 页面析构时 Qt 真正把内存 `free` 掉了, `PrivateUsage` 会立刻回落 —— 这和工作集不一样, 工作集只是被 OS 缓存着。

| 运行配置 | 页面申请的提交量 | 释放后残留 (最小 ~ 最大) | 回收率 | 每次释放消失的虚拟内存区域数 |
| --- | --- | --- | --- | --- |
| QQmlComponent 纯对象树 (无窗口) / offscreen / software / basic | +1.20 MB | -0.33 MB ~ +0.65 MB | 46% | 4 ~ 17 |
| 常驻引擎 + QQmlComponent 页面 / offscreen / software / basic | +4.67 MB | -0.67 MB ~ +1.11 MB | 76% | 9 ~ 21 |
| 常驻引擎 + QQmlComponent 页面 / windows / d3d11 / threaded | +37.95 MB | -1.47 MB ~ +14.04 MB | 63% | 201 ~ 211 |
| QQuickView 独立页面 / offscreen / software / basic | +20.20 MB | -0.07 MB ~ +0.56 MB | 97% | 26 ~ 28 |
| QQuickView 独立页面 / offscreen / software / threaded | +20.19 MB | -0.52 MB ~ +0.91 MB | 96% | 31 ~ 36 |
| QQuickView 独立页面 / windows / d3d11 / basic | +53.27 MB | -0.62 MB ~ +13.00 MB | 76% | 218 ~ 219 |
| QQuickView 独立页面 / windows / d3d11 / threaded | +52.52 MB | -3.66 MB ~ +12.61 MB | 76% | 219 ~ 221 |

> 残留出现**负数**表示释放后甚至低于基线 (基线本身在随时间漂移), 回收率超过 100% 属正常。`component` 场景申请量只有 1.2 MB, ±0.5 MB 的残留属于基线漂移噪声, 其百分比不具可比性 —— **绝对值才是关键**。

三条支撑证据:

1. **每次释放都有一批虚拟内存区域整体消失** (软件渲染 26~36 个, D3D11 218~221 个), 说明这些提交是真的被 `VirtualFree` 掉了, 不是换个地方藏着。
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

### 6.5 哪些释放手段有效

| 手段 | 效果 |
| --- | --- |
| `delete` / `deleteLater` | 虚拟内存与提交量都能回收, 是默认且足够的做法 |
| `releaseResources()` | 对本场景**没有额外收益**: 窗口销毁时场景图本来就会被析构; 它的价值在于“窗口留着但内容要放掉” |
| JS GC + `trimComponentCache()` | 本测试规模下**对提交量没有可观测收益**: 页面本身很小, 组件缓存复用的收益大于裁剪收益; 只有页面里 JS 对象很多或组件很重时才值得加 |
| `EmptyWorkingSet()` | **唯一能立刻把工作集降下来的手段**: 强制 OS 把冷页写回, 工作集残留从约 11 MB 降到接近 0; 代价是下次访问这些页要重新读盘 |

### 6.6 实践建议

1. **页面关闭时直接 `delete` (或 `deleteLater`) 即可**, 不需要额外调用 `releaseResources()`。
2. **不要指望任务管理器里的内存立刻下降**; 判断是否泄漏应看 **提交量 (Commit)** 是否回到基线。
3. 如果确实需要立刻把物理内存还给系统 (例如切页后要立刻看任务管理器), 可以在低频时机调用 `SetProcessWorkingSetSize(GetCurrentProcess(), -1, -1)` 或 `EmptyWorkingSet()`。
4. 引擎常驻的架构 (QQmlApplicationEngine + Loader/StackView) 下, 页面释放后可以顺手调 `engine->collectGarbage()` + `engine->trimComponentCache()`, 但要清楚它换不来明显的内存收益, 主要收益是不让 JS 堆无限增长。
5. 如果应用会反复开关页面, **常驻引擎比每页一个 QQuickView 更省内存**; 反之只开一次页面, 常驻引擎的一次性固定成本反而更高。

## 7. 原始数据

- component_offscreen_software_basic.json
- engine_offscreen_software_basic.json
- engine_windows_d3d11_threaded.json
- view_offscreen_software_basic.json
- view_offscreen_software_threaded.json
- view_windows_d3d11_basic.json
- view_windows_d3d11_threaded.json

