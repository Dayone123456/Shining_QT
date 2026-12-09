# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:39:00 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 15358 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.16 GB | 6.09 MB | 700.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.26 MB | +5.54 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.23 MB | +5.48 MB |
| 首帧渲染 (场景图) | +1.00 MB | +1.00 MB | +2.64 MB |
| **合计 (页面创建成本)** | **+19.29 MB** | **+17.50 MB** | **+13.66 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +19.29 MB | +16.90 MB | +2.27 MB | +0 B | +612.0 KB | +11.39 MB | -12.01 MB | 0 |
| deleteLater + DeferredDelete | +19.29 MB | +17.42 MB | +2.60 MB | +0 B | -264.0 KB | +11.15 MB | -11.77 MB | 0 |
| releaseResources + delete | +19.29 MB | +16.96 MB | +2.58 MB | +0 B | +888.0 KB | +11.32 MB | -11.93 MB | 0 |
| releaseResources + deleteLater | +19.29 MB | +17.39 MB | +2.65 MB | +0 B | -164.0 KB | +11.29 MB | -11.91 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +19.29 MB | +17.53 MB | +2.48 MB | +0 B | +148.0 KB | +11.52 MB | -12.14 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +19.29 MB | +16.84 MB | +14.03 MB | +0 B | +672.0 KB | +4.0 KB | -644.0 KB | 0 |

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
| delete_immediate | 0 | +14.03 MB | +11.68 MB | -188.0 KB |
| delete_immediate | 1 | +14.07 MB | +11.49 MB | -216.0 KB |
| delete_immediate | 2 | +14.16 MB | +11.46 MB | -44.0 KB |
| delete_later_deferred | 0 | +14.05 MB | +11.75 MB | +252.0 KB |
| delete_later_deferred | 1 | +14.10 MB | +11.96 MB | +712.0 KB |
| delete_later_deferred | 2 | +14.23 MB | +12.00 MB | +180.0 KB |
| release_resources_then_delete | 0 | +14.22 MB | +11.59 MB | -972.0 KB |
| release_resources_then_delete | 1 | +14.20 MB | +11.59 MB | -32.0 KB |
| release_resources_then_delete | 2 | +14.51 MB | +60.28 MB | -232.0 KB |
| release_resources_deferred | 0 | +14.33 MB | +11.73 MB | +128.0 KB |
| release_resources_deferred | 1 | +14.59 MB | +11.60 MB | +120.0 KB |
| release_resources_deferred | 2 | +14.46 MB | +11.84 MB | +240.0 KB |
| deferred_with_gc | 0 | +14.54 MB | +11.64 MB | +252.0 KB |
| deferred_with_gc | 1 | +14.52 MB | +11.68 MB | -880.0 KB |
| deferred_with_gc | 2 | +14.33 MB | +12.18 MB | +632.0 KB |
| deferred_with_gc_and_trim | 0 | +14.34 MB | +16.0 KB | +440.0 KB |
| deferred_with_gc_and_trim | 1 | +14.38 MB | +16.0 KB | +136.0 KB |
| deferred_with_gc_and_trim | 2 | +14.39 MB | +16.0 KB | -132.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.41 MB | 10.40 MB | +6.99 MB |
| 工作集 | 18.28 MB | 1.34 MB | -16.95 MB |
| 句柄数 | 217 | 224 | 7 |
| 线程数 | 4 | 5 | 1 |

