# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:40:14 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | 常驻引擎 + QQmlComponent 页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 19535 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.38 GB | 65.58 MB | 696.0 KB |
| 容器构造 (常驻引擎 + QQmlComponent 页面) | +0 B | +60.0 KB | +1.45 MB |
| QML 解析 + 对象树 | +16.0 KB | +880.0 KB | +5.71 MB |
| 首帧渲染 (场景图) | +1.00 MB | +2.39 MB | +48.71 MB |
| **合计 (页面创建成本)** | **+1.02 MB** | **+3.30 MB** | **+55.88 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +12.0 KB | +1.50 MB | +1.16 MB | +1.01 MB | +1.80 MB | +54.71 MB | -55.33 MB | 0 |
| deleteLater + DeferredDelete | +12.0 KB | +1.41 MB | +888.0 KB | +8.0 KB | +444.0 KB | +54.41 MB | -55.03 MB | 0 |
| releaseResources + delete | +28.0 KB | +2.42 MB | +1.59 MB | -8.0 KB | +1.12 MB | +56.05 MB | -56.66 MB | 0 |
| releaseResources + deleteLater | +12.0 KB | +1.78 MB | +1.07 MB | +0 B | +2.68 MB | +56.36 MB | -56.97 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +28.0 KB | +1.16 MB | +24.0 KB | -8.0 KB | +1.02 MB | +57.95 MB | -58.56 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +16.0 KB | +872.0 KB | +57.63 MB | -4.0 KB | +13.41 MB | +184.0 KB | -812.0 KB | 0 |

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
| delete_immediate | 0 | +59.59 MB | +58.27 MB | -936.0 KB |
| delete_immediate | 1 | +64.04 MB | +63.35 MB | +1.64 MB |
| delete_immediate | 2 | +62.13 MB | +60.80 MB | -1.52 MB |
| delete_later_deferred | 0 | +62.49 MB | +61.60 MB | +716.0 KB |
| delete_later_deferred | 1 | +58.45 MB | +57.57 MB | -3.90 MB |
| delete_later_deferred | 2 | +56.77 MB | +55.86 MB | +300.0 KB |
| release_resources_then_delete | 0 | +58.64 MB | +58.45 MB | +10.63 MB |
| release_resources_then_delete | 1 | +65.35 MB | +64.49 MB | -164.0 KB |
| release_resources_then_delete | 2 | +63.88 MB | +63.15 MB | +576.0 KB |
| release_resources_deferred | 0 | +61.48 MB | +60.60 MB | -80.0 KB |
| release_resources_deferred | 1 | +60.55 MB | +59.64 MB | -552.0 KB |
| release_resources_deferred | 2 | +61.30 MB | +60.98 MB | +1.21 MB |
| deferred_with_gc | 0 | +60.66 MB | +60.77 MB | +812.0 KB |
| deferred_with_gc | 1 | +67.48 MB | +67.00 MB | +96.0 KB |
| deferred_with_gc | 2 | +61.71 MB | +61.99 MB | +964.0 KB |
| deferred_with_gc_and_trim | 0 | +58.39 MB | +196.0 KB | -964.0 KB |
| deferred_with_gc_and_trim | 1 | +57.61 MB | +196.0 KB | +11.94 MB |
| deferred_with_gc_and_trim | 2 | +64.48 MB | +196.0 KB | +11.65 MB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.40 GB | +225.34 MB |
| 提交量 | 4.32 MB | 105.71 MB | +101.39 MB |
| 工作集 | 23.48 MB | 5.72 MB | -17.77 MB |
| 句柄数 | 280 | 303 | 23 |
| 线程数 | 6 | 6 | 0 |

