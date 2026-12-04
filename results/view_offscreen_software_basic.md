# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:09:19 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 14895 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.16 GB | 6.20 MB | 0 B |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.21 MB | +5.39 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.24 MB | +5.57 MB |
| 首帧渲染 (场景图) | +1.89 MB | +2.68 MB | +4.27 MB |
| **合计 (页面创建成本)** | **+20.18 MB** | **+19.13 MB** | **+15.22 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +20.18 MB | +19.23 MB | +4.46 MB | +0 B | -0 B | +10.76 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +20.14 MB | +18.38 MB | +4.37 MB | +0 B | +1.15 MB | +11.07 MB | -0 B | 0 |
| releaseResources + delete | +20.14 MB | +19.00 MB | +4.59 MB | +0 B | -0 B | +10.86 MB | -0 B | 0 |
| releaseResources + deleteLater | +20.17 MB | +19.94 MB | +4.79 MB | +0 B | -0 B | +10.81 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +20.16 MB | +19.11 MB | +4.27 MB | +0 B | +664.0 KB | +11.32 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +20.13 MB | +18.98 MB | +15.58 MB | +0 B | +472.0 KB | +12.0 KB | -0 B | 0 |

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
| delete_immediate | 0 | +15.55 MB | +11.12 MB | -0 B |
| delete_immediate | 1 | +15.54 MB | +11.46 MB | +496.0 KB |
| delete_immediate | 2 | +15.66 MB | +11.50 MB | +124.0 KB |
| delete_later_deferred | 0 | +15.78 MB | +11.57 MB | +272.0 KB |
| delete_later_deferred | 1 | +15.77 MB | +11.24 MB | -0 B |
| delete_later_deferred | 2 | +15.66 MB | +11.64 MB | +916.0 KB |
| release_resources_then_delete | 0 | +15.63 MB | +11.18 MB | -0 B |
| release_resources_then_delete | 1 | +15.70 MB | +11.49 MB | +756.0 KB |
| release_resources_then_delete | 2 | +15.77 MB | +11.40 MB | -0 B |
| release_resources_deferred | 0 | +15.85 MB | +11.47 MB | +36.0 KB |
| release_resources_deferred | 1 | +15.80 MB | +11.50 MB | -0 B |
| release_resources_deferred | 2 | +15.79 MB | +60.69 MB | +312.0 KB |
| deferred_with_gc | 0 | +15.79 MB | +11.71 MB | -0 B |
| deferred_with_gc | 1 | +15.87 MB | +11.77 MB | +156.0 KB |
| deferred_with_gc | 2 | +15.79 MB | +12.03 MB | +512.0 KB |
| deferred_with_gc_and_trim | 0 | +15.89 MB | +16.0 KB | -0 B |
| deferred_with_gc_and_trim | 1 | +15.80 MB | +16.0 KB | +304.0 KB |
| deferred_with_gc_and_trim | 2 | +15.89 MB | +16.0 KB | -0 B |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.38 MB | 9.74 MB | +6.36 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 217 | 224 | 7 |
| 线程数 | 4 | 5 | 1 |

