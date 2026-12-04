# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:09:54 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 19132 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.36 GB | 48.97 MB | 0 B |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.24 MB | +6.03 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.12 MB | +5.84 MB |
| 首帧渲染 (场景图) | +1.00 MB | +15.98 MB | +47.67 MB |
| **合计 (页面创建成本)** | **+19.29 MB** | **+32.34 MB** | **+59.54 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.80 MB | +1.71 MB | +1.00 MB | +15.54 MB | +57.82 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +18.29 MB | +17.24 MB | +1.90 MB | +0 B | -0 B | +53.97 MB | -0 B | 0 |
| releaseResources + delete | +18.29 MB | +15.41 MB | +1.72 MB | +0 B | +6.77 MB | +57.20 MB | -0 B | 0 |
| releaseResources + deleteLater | +18.29 MB | +16.47 MB | +1.75 MB | +32.00 MB | +7.48 MB | +53.29 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +26.01 MB | +2.01 MB | +0 B | -0 B | +51.86 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.66 MB | +62.67 MB | +0 B | +13.66 MB | +12.0 KB | -0 B | 0 |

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
| delete_immediate | 0 | +63.48 MB | +61.83 MB | +8.91 MB |
| delete_immediate | 1 | +56.70 MB | +55.42 MB | +980.0 KB |
| delete_immediate | 2 | +55.38 MB | +54.18 MB | +236.0 KB |
| delete_later_deferred | 0 | +66.30 MB | +64.53 MB | -0 B |
| delete_later_deferred | 1 | +59.09 MB | +116.64 MB | +584.0 KB |
| delete_later_deferred | 2 | +55.94 MB | +54.08 MB | -0 B |
| release_resources_then_delete | 0 | +62.70 MB | +60.72 MB | -0 B |
| release_resources_then_delete | 1 | +60.41 MB | +58.90 MB | +13.10 MB |
| release_resources_then_delete | 2 | +58.82 MB | +56.79 MB | -0 B |
| release_resources_deferred | 0 | +56.27 MB | +54.80 MB | +884.0 KB |
| release_resources_deferred | 1 | +57.03 MB | +55.55 MB | -0 B |
| release_resources_deferred | 2 | +63.61 MB | +62.07 MB | -0 B |
| deferred_with_gc | 0 | +56.90 MB | +55.28 MB | -0 B |
| deferred_with_gc | 1 | +62.60 MB | +61.07 MB | +896.0 KB |
| deferred_with_gc | 2 | +67.08 MB | +65.43 MB | +4.45 MB |
| deferred_with_gc_and_trim | 0 | +63.46 MB | +16.0 KB | +9.98 MB |
| deferred_with_gc_and_trim | 1 | +68.15 MB | +16.0 KB | -0 B |
| deferred_with_gc_and_trim | 2 | +72.59 MB | +16.0 KB | -0 B |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.43 GB | +258.34 MB |
| 提交量 | 4.30 MB | 107.54 MB | +103.24 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 280 | 309 | 29 |
| 线程数 | 6 | 7 | 1 |

