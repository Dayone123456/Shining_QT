# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:10:29 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | 常驻引擎 + QQmlComponent 页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 15576 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.18 GB | 22.51 MB | 0 B |
| 容器构造 (常驻引擎 + QQmlComponent 页面) | +0 B | +28.0 KB | +1.23 MB |
| QML 解析 + 对象树 | +16.0 KB | +908.0 KB | +5.33 MB |
| 首帧渲染 (场景图) | +1.87 MB | +3.55 MB | +5.96 MB |
| **合计 (页面创建成本)** | **+1.88 MB** | **+4.46 MB** | **+12.52 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +1.88 MB | +4.41 MB | +4.18 MB | +8.0 KB | +60.0 KB | +8.34 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +1.91 MB | +4.18 MB | +4.12 MB | +8.0 KB | +704.0 KB | +8.66 MB | -0 B | 0 |
| releaseResources + delete | +1.91 MB | +4.62 MB | +4.29 MB | -0 B | -0 B | +9.88 MB | -0 B | 0 |
| releaseResources + deleteLater | +1.88 MB | +4.53 MB | +4.17 MB | +0 B | -0 B | +8.66 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +1.89 MB | +4.84 MB | +3.00 MB | +7.99 MB | +152.0 KB | +9.98 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +1.88 MB | +3.46 MB | +14.42 MB | -0 B | +1.28 MB | +192.0 KB | -0 B | 0 |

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
| delete_immediate | 0 | +14.55 MB | +10.99 MB | -0 B |
| delete_immediate | 1 | +12.93 MB | +9.24 MB | -0 B |
| delete_immediate | 2 | +13.14 MB | +9.44 MB | +840.0 KB |
| delete_later_deferred | 0 | +14.46 MB | +11.00 MB | +236.0 KB |
| delete_later_deferred | 1 | +13.19 MB | +9.85 MB | -0 B |
| delete_later_deferred | 2 | +13.27 MB | +9.80 MB | +228.0 KB |
| release_resources_then_delete | 0 | +13.41 MB | +9.28 MB | -0 B |
| release_resources_then_delete | 1 | +13.44 MB | +61.09 MB | +824.0 KB |
| release_resources_then_delete | 2 | +14.72 MB | +10.93 MB | -0 B |
| release_resources_deferred | 0 | +13.20 MB | +9.87 MB | +420.0 KB |
| release_resources_deferred | 1 | +13.41 MB | +10.46 MB | +588.0 KB |
| release_resources_deferred | 2 | +13.30 MB | +10.36 MB | -0 B |
| deferred_with_gc | 0 | +13.38 MB | +10.32 MB | -0 B |
| deferred_with_gc | 1 | +15.01 MB | +12.00 MB | +1.06 MB |
| deferred_with_gc | 2 | +14.83 MB | +11.93 MB | -0 B |
| deferred_with_gc_and_trim | 0 | +14.86 MB | +192.0 KB | +124.0 KB |
| deferred_with_gc_and_trim | 1 | +14.89 MB | +616.0 KB | -0 B |
| deferred_with_gc_and_trim | 2 | +14.93 MB | +196.0 KB | +660.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.39 MB | 10.88 MB | +7.48 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 217 | 221 | 4 |
| 线程数 | 4 | 5 | 1 |

