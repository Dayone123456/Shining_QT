# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:25:43 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 22373 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.16 GB | 5.95 MB | 692.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.23 MB | +5.32 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.15 MB | +5.72 MB |
| 首帧渲染 (场景图) | +1.90 MB | +3.82 MB | +5.38 MB |
| **合计 (页面创建成本)** | **+20.19 MB** | **+20.20 MB** | **+16.42 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.19 MB | +20.02 MB | +5.45 MB | +0 B | +180.0 KB | +10.97 MB | -11.58 MB | 0 |
| deleteLater + DeferredDelete | +20.17 MB | +19.64 MB | +5.30 MB | +0 B | +404.0 KB | +11.01 MB | -11.62 MB | 0 |
| releaseResources + delete | +20.19 MB | +19.74 MB | +5.13 MB | +0 B | +76.0 KB | +11.28 MB | -11.89 MB | 0 |
| releaseResources + deleteLater | +20.14 MB | +20.23 MB | +5.20 MB | +0 B | -68.0 KB | +11.18 MB | -11.79 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +20.18 MB | +19.92 MB | +5.41 MB | +0 B | +572.0 KB | +11.28 MB | -11.89 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.13 MB | +19.46 MB | +16.66 MB | +0 B | +540.0 KB | +12.0 KB | -636.0 KB | 0 |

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
| delete_immediate | 0 | +16.67 MB | +11.79 MB | +508.0 KB |
| delete_immediate | 1 | +16.59 MB | +11.54 MB | -816.0 KB |
| delete_immediate | 2 | +16.61 MB | +11.80 MB | +564.0 KB |
| delete_later_deferred | 0 | +16.60 MB | +60.54 MB | -160.0 KB |
| delete_later_deferred | 1 | +16.74 MB | +11.84 MB | +272.0 KB |
| delete_later_deferred | 2 | +16.80 MB | +11.81 MB | +268.0 KB |
| release_resources_then_delete | 0 | +16.79 MB | +12.36 MB | +96.0 KB |
| release_resources_then_delete | 1 | +16.89 MB | +12.09 MB | -484.0 KB |
| release_resources_then_delete | 2 | +16.94 MB | +12.16 MB | +204.0 KB |
| release_resources_deferred | 0 | +17.45 MB | +12.48 MB | +584.0 KB |
| release_resources_deferred | 1 | +17.02 MB | +12.11 MB | -464.0 KB |
| release_resources_deferred | 2 | +17.10 MB | +12.46 MB | +300.0 KB |
| deferred_with_gc | 0 | +17.35 MB | +12.42 MB | +160.0 KB |
| deferred_with_gc | 1 | +17.52 MB | +12.37 MB | +156.0 KB |
| deferred_with_gc | 2 | +16.97 MB | +11.97 MB | -616.0 KB |
| deferred_with_gc_and_trim | 0 | +16.98 MB | +16.0 KB | +76.0 KB |
| deferred_with_gc_and_trim | 1 | +16.98 MB | +16.0 KB | +288.0 KB |
| deferred_with_gc_and_trim | 2 | +17.02 MB | +16.0 KB | -180.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.38 MB | 10.16 MB | +6.78 MB |
| 工作集 | 18.27 MB | 1.42 MB | -16.86 MB |
| 句柄数 | 217 | 225 | 8 |
| 线程数 | 4 | 5 | 1 |

