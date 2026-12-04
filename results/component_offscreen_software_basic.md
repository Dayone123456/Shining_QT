# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:11:03 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQmlComponent 纯对象树 (无窗口) |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 14336 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.17 GB | 21.28 MB | 0 B |
| 容器构造 (QQmlComponent 纯对象树 (无窗口)) | +0 B | +28.0 KB | +556.0 KB |
| QML 解析 + 对象树 | +12.0 KB | +684.0 KB | +5.75 MB |
| 首帧渲染 (场景图) | +0 B | +48.0 KB | +48.0 KB |
| **合计 (页面创建成本)** | **+12.0 KB** | **+760.0 KB** | **+6.34 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +8.0 KB | +824.0 KB | +668.0 KB | +4.0 KB | -0 B | +5.69 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +8.0 KB | +472.0 KB | +480.0 KB | +4.00 MB | +720.0 KB | +5.98 MB | -0 B | 0 |
| releaseResources + delete | +8.0 KB | +544.0 KB | +524.0 KB | +4.0 KB | +268.0 KB | +6.17 MB | -0 B | 0 |
| releaseResources + deleteLater | +8.0 KB | +696.0 KB | +576.0 KB | +4.0 KB | +160.0 KB | +5.98 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +28.0 KB | +1.45 MB | +576.0 KB | -0 B | -0 B | +7.23 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +12.0 KB | +348.0 KB | +8.00 MB | -0 B | +376.0 KB | +188.0 KB | -0 B | 0 |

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
| delete_immediate | 0 | +8.16 MB | +7.57 MB | -0 B |
| delete_immediate | 1 | +6.50 MB | +5.96 MB | +208.0 KB |
| delete_immediate | 2 | +6.45 MB | +6.14 MB | +552.0 KB |
| delete_later_deferred | 0 | +6.72 MB | +6.43 MB | +340.0 KB |
| delete_later_deferred | 1 | +6.64 MB | +6.32 MB | +128.0 KB |
| delete_later_deferred | 2 | +7.81 MB | +7.31 MB | +148.0 KB |
| release_resources_then_delete | 0 | +6.53 MB | +6.22 MB | -0 B |
| release_resources_then_delete | 1 | +6.50 MB | +58.55 MB | +64.0 KB |
| release_resources_then_delete | 2 | +6.68 MB | +6.33 MB | +228.0 KB |
| release_resources_deferred | 0 | +6.77 MB | +6.37 MB | +500.0 KB |
| release_resources_deferred | 1 | +6.67 MB | +6.31 MB | +196.0 KB |
| release_resources_deferred | 2 | +6.80 MB | +6.48 MB | +352.0 KB |
| deferred_with_gc | 0 | +6.75 MB | +7.46 MB | -0 B |
| deferred_with_gc | 1 | +8.25 MB | +8.53 MB | -0 B |
| deferred_with_gc | 2 | +8.27 MB | +8.54 MB | -0 B |
| deferred_with_gc_and_trim | 0 | +8.26 MB | +192.0 KB | +220.0 KB |
| deferred_with_gc_and_trim | 1 | +8.29 MB | +192.0 KB | -0 B |
| deferred_with_gc_and_trim | 2 | +8.29 MB | +192.0 KB | +192.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.16 GB | +7.01 MB |
| 提交量 | 3.38 MB | 9.32 MB | +5.94 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 217 | 217 | 0 |
| 线程数 | 4 | 4 | 0 |

