# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:39:38 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 17973 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.36 GB | 49.48 MB | 704.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.23 MB | +5.94 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.13 MB | +6.03 MB |
| 首帧渲染 (场景图) | +1.00 MB | +1.52 MB | +45.26 MB |
| **合计 (页面创建成本)** | **+19.29 MB** | **+17.88 MB** | **+57.22 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +16.85 MB | +1.97 MB | +1.00 MB | +1.04 MB | +55.25 MB | -55.87 MB | 0 |
| deleteLater + DeferredDelete | +18.29 MB | +16.75 MB | +1.85 MB | +0 B | +1.00 MB | +56.14 MB | -56.77 MB | 0 |
| releaseResources + delete | +18.29 MB | +16.42 MB | +1.79 MB | +0 B | +548.0 KB | +57.11 MB | -57.73 MB | 0 |
| releaseResources + deleteLater | +18.29 MB | +17.19 MB | +2.07 MB | +0 B | +12.98 MB | +56.16 MB | -56.78 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +16.98 MB | +1.93 MB | +0 B | +120.0 KB | +58.14 MB | -58.77 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.69 MB | +66.16 MB | +0 B | +740.0 KB | +12.0 KB | -648.0 KB | 0 |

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
| delete_immediate | 0 | +63.85 MB | +62.04 MB | +556.0 KB |
| delete_immediate | 1 | +61.70 MB | +59.93 MB | +588.0 KB |
| delete_immediate | 2 | +59.28 MB | +57.92 MB | +544.0 KB |
| delete_later_deferred | 0 | +60.05 MB | +58.15 MB | +8.38 MB |
| delete_later_deferred | 1 | +59.19 MB | +57.30 MB | +444.0 KB |
| delete_later_deferred | 2 | +125.20 MB | +123.59 MB | +780.0 KB |
| release_resources_then_delete | 0 | +60.11 MB | +58.71 MB | +432.0 KB |
| release_resources_then_delete | 1 | +63.10 MB | +61.64 MB | +56.0 KB |
| release_resources_then_delete | 2 | +61.10 MB | +59.53 MB | +128.0 KB |
| release_resources_deferred | 0 | +60.84 MB | +59.39 MB | +1.30 MB |
| release_resources_deferred | 1 | +59.71 MB | +58.14 MB | +160.0 KB |
| release_resources_deferred | 2 | +60.21 MB | +58.66 MB | +492.0 KB |
| deferred_with_gc | 0 | +59.97 MB | +58.45 MB | -5.11 MB |
| deferred_with_gc | 1 | +59.93 MB | +58.47 MB | +7.68 MB |
| deferred_with_gc | 2 | +60.85 MB | +59.25 MB | -224.0 KB |
| deferred_with_gc_and_trim | 0 | +60.86 MB | +16.0 KB | +1.37 MB |
| deferred_with_gc_and_trim | 1 | +63.68 MB | +16.0 KB | -232.0 KB |
| deferred_with_gc_and_trim | 2 | +62.09 MB | +16.0 KB | -1.37 MB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.38 GB | +202.34 MB |
| 提交量 | 4.26 MB | 77.64 MB | +73.38 MB |
| 工作集 | 23.42 MB | 1.59 MB | -21.82 MB |
| 句柄数 | 280 | 309 | 29 |
| 线程数 | 6 | 7 | 1 |

