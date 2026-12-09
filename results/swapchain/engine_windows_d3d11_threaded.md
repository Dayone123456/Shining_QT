# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:27:44 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | 常驻引擎 + QQmlComponent 页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 26563 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.39 GB | 49.93 MB | 712.0 KB |
| 容器构造 (常驻引擎 + QQmlComponent 页面) | +0 B | +60.0 KB | +1.48 MB |
| QML 解析 + 对象树 | +16.0 KB | +676.0 KB | +5.70 MB |
| 首帧渲染 (场景图) | +184.34 MB | +37.23 MB | +52.57 MB |
| **合计 (页面创建成本)** | **+184.35 MB** | **+37.95 MB** | **+59.75 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +183.34 MB | +23.91 MB | +15.56 MB | +1.01 MB | +14.04 MB | +44.19 MB | -44.82 MB | 0 |
| deleteLater + DeferredDelete | +183.29 MB | +24.30 MB | +17.19 MB | +8.0 KB | +1.58 MB | +38.93 MB | -39.56 MB | 0 |
| releaseResources + delete | +183.32 MB | +24.36 MB | +13.93 MB | -12.0 KB | -1.47 MB | +42.48 MB | -43.11 MB | 0 |
| releaseResources + deleteLater | +183.34 MB | +23.70 MB | +18.91 MB | +32.00 MB | +5.34 MB | +41.29 MB | -41.92 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +183.34 MB | +24.24 MB | +12.02 MB | -8.0 KB | +13.93 MB | +44.07 MB | -44.70 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +183.26 MB | +23.84 MB | +57.99 MB | -4.0 KB | -1.01 MB | +196.0 KB | -840.0 KB | 0 |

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
| delete_immediate | 0 | +62.92 MB | +44.09 MB | -5.22 MB |
| delete_immediate | 1 | +97.61 MB | +108.66 MB | -204.0 KB |
| delete_immediate | 2 | +57.63 MB | +40.01 MB | +1.07 MB |
| delete_later_deferred | 0 | +57.41 MB | +39.50 MB | +456.0 KB |
| delete_later_deferred | 1 | +62.74 MB | +44.87 MB | +10.96 MB |
| delete_later_deferred | 2 | +57.92 MB | +40.15 MB | +620.0 KB |
| release_resources_then_delete | 0 | +60.11 MB | +48.33 MB | +10.19 MB |
| release_resources_then_delete | 1 | +69.55 MB | +52.31 MB | -1.52 MB |
| release_resources_then_delete | 2 | +62.25 MB | +44.63 MB | -844.0 KB |
| release_resources_deferred | 0 | +46.52 MB | +43.02 MB | +476.0 KB |
| release_resources_deferred | 1 | +59.67 MB | +41.94 MB | -8.51 MB |
| release_resources_deferred | 2 | +56.90 MB | +39.32 MB | +204.0 KB |
| deferred_with_gc | 0 | +57.50 MB | +40.46 MB | -1.06 MB |
| deferred_with_gc | 1 | +58.36 MB | +41.43 MB | +936.0 KB |
| deferred_with_gc | 2 | +60.05 MB | +42.80 MB | +7.80 MB |
| deferred_with_gc_and_trim | 0 | +60.12 MB | +192.0 KB | +132.0 KB |
| deferred_with_gc_and_trim | 1 | +58.85 MB | +188.0 KB | -7.18 MB |
| deferred_with_gc_and_trim | 2 | +60.09 MB | +204.0 KB | +1.04 MB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.42 GB | +244.70 MB |
| 提交量 | 4.29 MB | 75.49 MB | +71.20 MB |
| 工作集 | 23.46 MB | 5.93 MB | -17.53 MB |
| 句柄数 | 280 | 345 | 65 |
| 线程数 | 6 | 10 | 4 |

