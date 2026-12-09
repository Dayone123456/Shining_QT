# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:40:27 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQmlComponent 纯对象树 (无窗口) |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 13126 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.17 GB | 21.27 MB | 688.0 KB |
| 容器构造 (QQmlComponent 纯对象树 (无窗口)) | +0 B | +32.0 KB | +552.0 KB |
| QML 解析 + 对象树 | +12.0 KB | +748.0 KB | +5.74 MB |
| 首帧渲染 (场景图) | +0 B | +52.0 KB | +64.0 KB |
| **合计 (页面创建成本)** | **+12.0 KB** | **+832.0 KB** | **+6.34 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +8.0 KB | +844.0 KB | +312.0 KB | +4.0 KB | -12.0 KB | +6.04 MB | -6.64 MB | 0 |
| deleteLater + DeferredDelete | +8.0 KB | +596.0 KB | +552.0 KB | +4.00 MB | +604.0 KB | +5.90 MB | -6.51 MB | 0 |
| releaseResources + delete | +8.0 KB | +452.0 KB | +424.0 KB | +4.0 KB | +376.0 KB | +6.26 MB | -6.86 MB | 0 |
| releaseResources + deleteLater | +8.0 KB | +668.0 KB | +504.0 KB | +4.0 KB | +200.0 KB | +6.06 MB | -6.66 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +28.0 KB | +1.81 MB | +712.0 KB | -16.0 KB | -868.0 KB | +7.11 MB | -7.72 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +12.0 KB | +528.0 KB | +8.05 MB | -4.0 KB | +600.0 KB | +184.0 KB | -804.0 KB | 0 |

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
| delete_immediate | 0 | +8.19 MB | +7.57 MB | -88.0 KB |
| delete_immediate | 1 | +6.52 MB | +5.95 MB | +144.0 KB |
| delete_immediate | 2 | +6.48 MB | +5.92 MB | +44.0 KB |
| delete_later_deferred | 0 | +6.75 MB | +6.11 MB | +56.0 KB |
| delete_later_deferred | 1 | +6.65 MB | +6.05 MB | +212.0 KB |
| delete_later_deferred | 2 | +7.81 MB | +7.04 MB | -56.0 KB |
| release_resources_then_delete | 0 | +6.59 MB | +6.26 MB | +412.0 KB |
| release_resources_then_delete | 1 | +6.48 MB | +6.16 MB | +52.0 KB |
| release_resources_then_delete | 2 | +6.71 MB | +6.37 MB | +192.0 KB |
| release_resources_deferred | 0 | +6.51 MB | +6.15 MB | +88.0 KB |
| release_resources_deferred | 1 | +6.65 MB | +58.63 MB | +32.0 KB |
| release_resources_deferred | 2 | +6.74 MB | +6.37 MB | +304.0 KB |
| deferred_with_gc | 0 | +6.75 MB | +7.48 MB | -752.0 KB |
| deferred_with_gc | 1 | +8.30 MB | +8.54 MB | +156.0 KB |
| deferred_with_gc | 2 | +8.31 MB | +8.59 MB | +152.0 KB |
| deferred_with_gc_and_trim | 0 | +8.32 MB | +188.0 KB | +36.0 KB |
| deferred_with_gc_and_trim | 1 | +8.34 MB | +188.0 KB | +84.0 KB |
| deferred_with_gc_and_trim | 2 | +8.32 MB | +188.0 KB | +100.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.16 GB | +7.01 MB |
| 提交量 | 3.39 MB | 9.41 MB | +6.02 MB |
| 工作集 | 18.25 MB | 4.76 MB | -13.50 MB |
| 句柄数 | 217 | 217 | 0 |
| 线程数 | 4 | 4 | 0 |

