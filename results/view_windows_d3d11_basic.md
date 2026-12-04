# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:10:13 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 19201 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.36 GB | 49.15 MB | 0 B |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.82 MB | +6.11 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.21 MB | +5.82 MB |
| 首帧渲染 (场景图) | +1.00 MB | +13.48 MB | +47.33 MB |
| **合计 (页面创建成本)** | **+19.29 MB** | **+30.51 MB** | **+59.25 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.69 MB | +1.61 MB | +1.00 MB | +13.82 MB | +57.64 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +18.29 MB | +15.28 MB | +1.54 MB | +0 B | +772.0 KB | +53.33 MB | -0 B | 0 |
| releaseResources + delete | +18.29 MB | +16.07 MB | +1.75 MB | +0 B | +7.75 MB | +57.87 MB | -0 B | 0 |
| releaseResources + deleteLater | +18.29 MB | +15.84 MB | +1.63 MB | +0 B | +10.25 MB | +54.28 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +17.13 MB | +1.84 MB | +32.00 MB | +576.0 KB | +53.71 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.97 MB | +64.00 MB | +0 B | -0 B | +12.0 KB | -0 B | 0 |

### 各手段说明

- **立即 delete**: 最直接的写法: 析构函数里 delete 页面对象。
- **deleteLater + DeferredDelete**: deleteLater() 后用 sendPostedEvents(DeferredDelete) 立刻冲刷事件队列。
- **releaseResources + delete**: 先 releaseResources() 归还场景图/渲染资源, 再 delete 页面。
- **releaseResources + deleteLater**: 先 releaseResources(), 再走 deleteLater + DeferredDelete 流程。
- **DeferredDelete + JS GC + 清组件缓存**: 销毁后主动触发 JS 垃圾回收并裁剪 QML 组件缓存 (只对引擎常驻的场景有意义)。
- **DeferredDelete + JS GC + 清缓存 + 工作集裁剪**: 在上一条基础上再调用 EmptyWorkingSet, 让 OS 立刻把物理页换出。

## 3. 反复创建/销毁的累积趋势

| 释放手段 | 轮次 | 创建成本(工作集) | 释放后残留(工作集) | 残留(提交量) |
| --- | --- | --- | --- | --- |
| delete_immediate | 0 | +60.39 MB | +58.82 MB | +15.07 MB |
| delete_immediate | 1 | +57.42 MB | +55.68 MB | -0 B |
| delete_immediate | 2 | +62.93 MB | +61.55 MB | +1.03 MB |
| delete_later_deferred | 0 | +63.85 MB | +62.44 MB | +48.0 KB |
| delete_later_deferred | 1 | +62.08 MB | +60.23 MB | -0 B |
| delete_later_deferred | 2 | +62.12 MB | +60.31 MB | +3.70 MB |
| release_resources_then_delete | 0 | +120.23 MB | +118.13 MB | -0 B |
| release_resources_then_delete | 1 | +62.50 MB | +61.04 MB | +1.49 MB |
| release_resources_then_delete | 2 | +60.13 MB | +58.59 MB | -0 B |
| release_resources_deferred | 0 | +55.29 MB | +53.75 MB | +144.0 KB |
| release_resources_deferred | 1 | +61.52 MB | +60.01 MB | +12.27 MB |
| release_resources_deferred | 2 | +57.26 MB | +55.15 MB | +1.10 MB |
| deferred_with_gc | 0 | +68.93 MB | +67.43 MB | +976.0 KB |
| deferred_with_gc | 1 | +63.26 MB | +61.79 MB | -0 B |
| deferred_with_gc | 2 | +59.00 MB | +57.57 MB | +784.0 KB |
| deferred_with_gc_and_trim | 0 | +67.12 MB | +16.0 KB | -0 B |
| deferred_with_gc_and_trim | 1 | +59.04 MB | +16.0 KB | +1.33 MB |
| deferred_with_gc_and_trim | 2 | +57.98 MB | +16.0 KB | -0 B |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.41 GB | +234.34 MB |
| 提交量 | 4.29 MB | 89.13 MB | +84.84 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 280 | 309 | 29 |
| 线程数 | 6 | 7 | 1 |

