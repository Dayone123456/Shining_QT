# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:26:55 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 25583 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.37 GB | 32.28 MB | 708.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.25 MB | +6.28 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.01 MB | +5.80 MB |
| 首帧渲染 (场景图) | +183.35 MB | +37.00 MB | +53.30 MB |
| **合计 (页面创建成本)** | **+201.64 MB** | **+53.27 MB** | **+65.38 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +200.64 MB | +40.27 MB | +20.90 MB | +1.00 MB | +13.00 MB | +44.48 MB | -45.10 MB | 0 |
| deleteLater + DeferredDelete | +200.59 MB | +39.21 MB | +21.00 MB | +0 B | +3.31 MB | +39.27 MB | -39.89 MB | 0 |
| releaseResources + delete | +200.64 MB | +40.74 MB | +21.01 MB | +0 B | +2.55 MB | +41.52 MB | -42.14 MB | 0 |
| releaseResources + deleteLater | +200.57 MB | +40.71 MB | +21.04 MB | +32.00 MB | +4.34 MB | +41.70 MB | -42.32 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +200.60 MB | +40.54 MB | +20.89 MB | +0 B | +2.54 MB | +43.05 MB | -43.68 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +200.58 MB | +39.25 MB | +72.13 MB | +0 B | -640.0 KB | +12.0 KB | -652.0 KB | 0 |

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
| delete_immediate | 0 | +65.96 MB | +45.36 MB | -448.0 KB |
| delete_immediate | 1 | +58.94 MB | +38.65 MB | -1.82 MB |
| delete_immediate | 2 | +108.38 MB | +105.82 MB | +1.04 MB |
| delete_later_deferred | 0 | +59.47 MB | +39.11 MB | -776.0 KB |
| delete_later_deferred | 1 | +67.54 MB | +47.20 MB | +11.95 MB |
| delete_later_deferred | 2 | +60.80 MB | +40.98 MB | +932.0 KB |
| release_resources_then_delete | 0 | +67.69 MB | +47.63 MB | +4.18 MB |
| release_resources_then_delete | 1 | +67.55 MB | +47.46 MB | -780.0 KB |
| release_resources_then_delete | 2 | +65.57 MB | +45.80 MB | -2.49 MB |
| release_resources_deferred | 0 | +60.23 MB | +40.70 MB | -7.96 MB |
| release_resources_deferred | 1 | +58.83 MB | +38.60 MB | -856.0 KB |
| release_resources_deferred | 2 | +66.22 MB | +46.03 MB | -3.32 MB |
| deferred_with_gc | 0 | +59.71 MB | +39.72 MB | +1016.0 KB |
| deferred_with_gc | 1 | +68.33 MB | +48.23 MB | +9.91 MB |
| deferred_with_gc | 2 | +71.96 MB | +51.72 MB | -160.0 KB |
| deferred_with_gc_and_trim | 0 | +67.30 MB | +16.0 KB | +508.0 KB |
| deferred_with_gc_and_trim | 1 | +59.87 MB | +16.0 KB | -520.0 KB |
| deferred_with_gc_and_trim | 2 | +66.66 MB | +16.0 KB | +884.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.42 GB | +244.70 MB |
| 提交量 | 4.28 MB | 67.93 MB | +63.65 MB |
| 工作集 | 23.46 MB | 1.76 MB | -21.70 MB |
| 句柄数 | 280 | 347 | 67 |
| 线程数 | 6 | 10 | 4 |

