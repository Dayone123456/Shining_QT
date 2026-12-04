# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T14:10:48 |
| 平台插件 (QT_QPA_PLATFORM) | windows |
| 渲染后端 (QSG_RHI_BACKEND) | d3d11 |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | 常驻引擎 + QQmlComponent 页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 18926 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集(裁剪后) |
| --- | --- | --- | --- |
| 基线 | 4.38 GB | 65.50 MB | 0 B |
| 容器构造 (常驻引擎 + QQmlComponent 页面) | +0 B | +0 B | +1.46 MB |
| QML 解析 + 对象树 | +16.0 KB | +820.0 KB | +5.73 MB |
| 首帧渲染 (场景图) | +1.00 MB | +15.02 MB | +51.01 MB |
| **合计 (页面创建成本)** | **+1.02 MB** | **+15.82 MB** | **+58.20 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +12.0 KB | +1.61 MB | +1.17 MB | +1.01 MB | +14.21 MB | +57.03 MB | -0 B | 0 |
| deleteLater + DeferredDelete | +12.0 KB | +1.79 MB | +1.29 MB | +8.0 KB | +108.0 KB | +52.93 MB | -0 B | 0 |
| releaseResources + delete | +28.0 KB | +2.35 MB | +1.23 MB | -0 B | +1000.0 KB | +53.49 MB | -0 B | 0 |
| releaseResources + deleteLater | +12.0 KB | +1.19 MB | +1.05 MB | +0 B | +5.97 MB | +55.70 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +28.0 KB | +2.75 MB | +444.0 KB | -0 B | +12.01 MB | +57.12 MB | -0 B | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +16.0 KB | +1.48 MB | +54.25 MB | -0 B | +952.0 KB | +184.0 KB | -0 B | 0 |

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
| delete_immediate | 0 | +64.31 MB | +63.56 MB | +708.0 KB |
| delete_immediate | 1 | +57.78 MB | +56.88 MB | +12.29 MB |
| delete_immediate | 2 | +68.56 MB | +67.58 MB | +0 B |
| delete_later_deferred | 0 | +63.16 MB | +62.06 MB | -0 B |
| delete_later_deferred | 1 | +56.66 MB | +55.86 MB | -0 B |
| delete_later_deferred | 2 | +53.39 MB | +112.56 MB | -0 B |
| release_resources_then_delete | 0 | +55.32 MB | +54.43 MB | -0 B |
| release_resources_then_delete | 1 | +59.88 MB | +58.92 MB | +10.32 MB |
| release_resources_then_delete | 2 | +66.94 MB | +65.56 MB | +11.27 MB |
| release_resources_deferred | 0 | +71.10 MB | +70.23 MB | +12.11 MB |
| release_resources_deferred | 1 | +62.18 MB | +61.98 MB | -0 B |
| release_resources_deferred | 2 | +55.40 MB | +55.04 MB | -0 B |
| deferred_with_gc | 0 | +62.42 MB | +63.46 MB | +10.51 MB |
| deferred_with_gc | 1 | +68.86 MB | +69.06 MB | -0 B |
| deferred_with_gc | 2 | +60.79 MB | +60.51 MB | -0 B |
| deferred_with_gc_and_trim | 0 | +62.08 MB | +196.0 KB | -0 B |
| deferred_with_gc_and_trim | 1 | +63.72 MB | +188.0 KB | +4.80 MB |
| deferred_with_gc_and_trim | 2 | +60.53 MB | +200.0 KB | -0 B |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.18 GB | 4.43 GB | +257.34 MB |
| 提交量 | 4.28 MB | 99.96 MB | +95.68 MB |
| 工作集(裁剪后) | 0 B | 0 B | +0 B |
| 句柄数 | 280 | 303 | 23 |
| 线程数 | 6 | 6 | 0 |

