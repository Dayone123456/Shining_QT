# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:39:20 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 19405 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.36 GB | 48.51 MB | 712.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.25 MB | +6.02 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.22 MB | +5.87 MB |
| 首帧渲染 (场景图) | +1.00 MB | +432.0 KB | +44.30 MB |
| **合计 (页面创建成本)** | **+19.29 MB** | **+16.89 MB** | **+56.18 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +18.29 MB | +15.91 MB | +1.77 MB | +1.00 MB | +1012.0 KB | +54.41 MB | -55.04 MB | 0 |
| deleteLater + DeferredDelete | +18.29 MB | +16.38 MB | +1.70 MB | +0 B | +1.27 MB | +54.64 MB | -55.27 MB | 0 |
| releaseResources + delete | +18.29 MB | +16.00 MB | +1.71 MB | +0 B | -104.0 KB | +55.76 MB | -56.39 MB | 0 |
| releaseResources + deleteLater | +18.29 MB | +16.43 MB | +1.80 MB | +0 B | +12.65 MB | +55.94 MB | -56.57 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +18.29 MB | +16.18 MB | +1.57 MB | +0 B | +1.30 MB | +64.92 MB | -65.55 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +18.29 MB | +16.03 MB | +64.79 MB | +0 B | -552.0 KB | +12.0 KB | -656.0 KB | 0 |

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
| delete_immediate | 0 | +62.66 MB | +61.05 MB | -864.0 KB |
| delete_immediate | 1 | +61.17 MB | +59.40 MB | +1.00 MB |
| delete_immediate | 2 | +61.04 MB | +59.27 MB | -1.88 MB |
| delete_later_deferred | 0 | +60.51 MB | +58.73 MB | +12.86 MB |
| delete_later_deferred | 1 | +60.16 MB | +58.70 MB | +1.34 MB |
| delete_later_deferred | 2 | +67.14 MB | +65.77 MB | -900.0 KB |
| release_resources_then_delete | 0 | +120.76 MB | +119.07 MB | -204.0 KB |
| release_resources_then_delete | 1 | +61.92 MB | +60.46 MB | -3.45 MB |
| release_resources_then_delete | 2 | +60.69 MB | +59.22 MB | +12.46 MB |
| release_resources_deferred | 0 | +62.20 MB | +60.64 MB | -2.06 MB |
| release_resources_deferred | 1 | +68.54 MB | +67.00 MB | -1.32 MB |
| release_resources_deferred | 2 | +62.16 MB | +60.58 MB | -1.52 MB |
| deferred_with_gc | 0 | +62.08 MB | +61.11 MB | -596.0 KB |
| deferred_with_gc | 1 | +64.33 MB | +63.48 MB | +10.70 MB |
| deferred_with_gc | 2 | +61.52 MB | +60.55 MB | -64.0 KB |
| deferred_with_gc_and_trim | 0 | +67.11 MB | +16.0 KB | -344.0 KB |
| deferred_with_gc_and_trim | 1 | +64.08 MB | +16.0 KB | +40.0 KB |
| deferred_with_gc_and_trim | 2 | +65.14 MB | +24.0 KB | +1.42 MB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.40 GB | +226.34 MB |
| 提交量 | 4.30 MB | 93.75 MB | +89.45 MB |
| 工作集 | 23.45 MB | 1.57 MB | -21.88 MB |
| 句柄数 | 280 | 309 | 29 |
| 线程数 | 6 | 7 | 1 |

