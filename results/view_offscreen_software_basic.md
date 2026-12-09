# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:38:45 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 15771 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.16 GB | 6.03 MB | 700.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.19 MB | +5.49 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.27 MB | +5.48 MB |
| 首帧渲染 (场景图) | +1.85 MB | +2.73 MB | +4.21 MB |
| **合计 (页面创建成本)** | **+20.14 MB** | **+19.19 MB** | **+15.18 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.14 MB | +19.11 MB | +4.50 MB | +0 B | +80.0 KB | +10.68 MB | -11.29 MB | 0 |
| deleteLater + DeferredDelete | +20.16 MB | +19.23 MB | +4.49 MB | +0 B | +288.0 KB | +10.93 MB | -11.54 MB | 0 |
| releaseResources + delete | +20.15 MB | +19.43 MB | +4.68 MB | +0 B | +224.0 KB | +10.95 MB | -11.57 MB | 0 |
| releaseResources + deleteLater | +20.16 MB | +19.92 MB | +4.73 MB | +0 B | +20.0 KB | +11.08 MB | -11.70 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +20.15 MB | +19.38 MB | +4.44 MB | +0 B | +200.0 KB | +11.32 MB | -11.94 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.14 MB | +19.58 MB | +15.75 MB | +0 B | -320.0 KB | +12.0 KB | -644.0 KB | 0 |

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
| delete_immediate | 0 | +15.59 MB | +11.15 MB | +208.0 KB |
| delete_immediate | 1 | +15.75 MB | +11.25 MB | -28.0 KB |
| delete_immediate | 2 | +15.69 MB | +11.26 MB | +140.0 KB |
| delete_later_deferred | 0 | +15.75 MB | +11.17 MB | -24.0 KB |
| delete_later_deferred | 1 | +15.75 MB | +11.45 MB | +376.0 KB |
| delete_later_deferred | 2 | +15.77 MB | +11.58 MB | -108.0 KB |
| release_resources_then_delete | 0 | +15.89 MB | +11.29 MB | -196.0 KB |
| release_resources_then_delete | 1 | +15.89 MB | +11.59 MB | +700.0 KB |
| release_resources_then_delete | 2 | +39.41 MB | +34.83 MB | -40.0 KB |
| release_resources_deferred | 0 | +16.07 MB | +11.72 MB | -228.0 KB |
| release_resources_deferred | 1 | +16.09 MB | +11.57 MB | -24.0 KB |
| release_resources_deferred | 2 | +16.03 MB | +11.94 MB | +304.0 KB |
| deferred_with_gc | 0 | +15.99 MB | +11.77 MB | +368.0 KB |
| deferred_with_gc | 1 | +16.04 MB | +11.52 MB | -740.0 KB |
| deferred_with_gc | 2 | +16.11 MB | +11.95 MB | +680.0 KB |
| deferred_with_gc_and_trim | 0 | +16.01 MB | +16.0 KB | +12.0 KB |
| deferred_with_gc_and_trim | 1 | +16.01 MB | +16.0 KB | -44.0 KB |
| deferred_with_gc_and_trim | 2 | +15.93 MB | +16.0 KB | -204.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.42 MB | 9.86 MB | +6.44 MB |
| 工作集 | 18.27 MB | 1.44 MB | -16.82 MB |
| 句柄数 | 217 | 224 | 7 |
| 线程数 | 4 | 5 | 1 |

