# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:26:29 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 25137 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.37 GB | 32.53 MB | 704.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.23 MB | +6.28 MB |
| QML 解析 + 对象树 | +20.0 KB | +960.0 KB | +5.81 MB |
| 首帧渲染 (场景图) | +184.31 MB | +36.35 MB | +53.38 MB |
| **合计 (页面创建成本)** | **+202.60 MB** | **+52.52 MB** | **+65.47 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +201.60 MB | +39.91 MB | +20.85 MB | +1.00 MB | +12.61 MB | +44.62 MB | -45.24 MB | 0 |
| deleteLater + DeferredDelete | +201.56 MB | +39.92 MB | +20.52 MB | +0 B | +2.18 MB | +40.95 MB | -41.57 MB | 0 |
| releaseResources + delete | +201.63 MB | +40.44 MB | +20.96 MB | +0 B | -3.66 MB | +46.77 MB | -47.39 MB | 0 |
| releaseResources + deleteLater | +201.53 MB | +39.44 MB | +20.87 MB | +0 B | +1.48 MB | +38.49 MB | -39.11 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +201.56 MB | +39.77 MB | +24.79 MB | +0 B | +11.73 MB | +44.01 MB | -44.63 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +201.54 MB | +40.36 MB | +62.35 MB | +0 B | +3.66 MB | +12.0 KB | -648.0 KB | 0 |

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
| delete_immediate | 0 | +58.66 MB | +38.52 MB | +764.0 KB |
| delete_immediate | 1 | +64.89 MB | +44.67 MB | +11.38 MB |
| delete_immediate | 2 | +131.54 MB | +111.30 MB | +1.46 MB |
| delete_later_deferred | 0 | +71.55 MB | +44.93 MB | -2.42 MB |
| delete_later_deferred | 1 | +60.81 MB | +40.79 MB | +384.0 KB |
| delete_later_deferred | 2 | +59.59 MB | +39.62 MB | -7.04 MB |
| release_resources_then_delete | 0 | +63.27 MB | +43.29 MB | +8.65 MB |
| release_resources_then_delete | 1 | +61.33 MB | +41.75 MB | -9.01 MB |
| release_resources_then_delete | 2 | +60.14 MB | +40.71 MB | -144.0 KB |
| release_resources_deferred | 0 | +62.44 MB | +42.79 MB | +12.19 MB |
| release_resources_deferred | 1 | +59.47 MB | +39.73 MB | -7.64 MB |
| release_resources_deferred | 2 | +68.07 MB | +48.14 MB | +8.49 MB |
| deferred_with_gc | 0 | +61.84 MB | +42.01 MB | -136.0 KB |
| deferred_with_gc | 1 | +75.91 MB | +47.94 MB | +11.33 MB |
| deferred_with_gc | 2 | +61.88 MB | +42.39 MB | +1.12 MB |
| deferred_with_gc_and_trim | 0 | +69.77 MB | +16.0 KB | -3.06 MB |
| deferred_with_gc_and_trim | 1 | +72.09 MB | +16.0 KB | +508.0 KB |
| deferred_with_gc_and_trim | 2 | +60.11 MB | +20.0 KB | -4.99 MB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.42 GB | +248.70 MB |
| 提交量 | 4.26 MB | 76.10 MB | +71.84 MB |
| 工作集 | 23.44 MB | 1.79 MB | -21.65 MB |
| 句柄数 | 280 | 346 | 66 |
| 线程数 | 6 | 10 | 4 |

