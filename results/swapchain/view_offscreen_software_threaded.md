# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:26:04 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | threaded |
| 页面模型 | QQuickView 独立页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 20166 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.16 GB | 6.07 MB | 704.0 KB |
| 容器构造 (QQuickView 独立页面) | +18.27 MB | +15.21 MB | +5.59 MB |
| QML 解析 + 对象树 | +20.0 KB | +1.16 MB | +5.42 MB |
| 首帧渲染 (场景图) | +2.89 MB | +3.82 MB | +5.68 MB |
| **合计 (页面创建成本)** | **+21.18 MB** | **+20.19 MB** | **+16.69 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +21.18 MB | +20.17 MB | +5.54 MB | +0 B | +20.0 KB | +11.15 MB | -11.77 MB | 0 |
| deleteLater + DeferredDelete | +21.15 MB | +20.25 MB | +5.50 MB | +0 B | +244.0 KB | +11.20 MB | -11.81 MB | 0 |
| releaseResources + delete | +21.16 MB | +20.26 MB | +5.54 MB | +0 B | +168.0 KB | +11.27 MB | -11.88 MB | 0 |
| releaseResources + deleteLater | +21.13 MB | +19.71 MB | +5.47 MB | +0 B | +928.0 KB | +11.42 MB | -12.04 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +21.14 MB | +20.40 MB | +5.67 MB | +0 B | -536.0 KB | +11.48 MB | -12.09 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +21.14 MB | +20.39 MB | +17.30 MB | +8.00 MB | +304.0 KB | +12.0 KB | -640.0 KB | 0 |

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
| delete_immediate | 0 | +17.14 MB | +11.60 MB | -32.0 KB |
| delete_immediate | 1 | +17.41 MB | +11.50 MB | -172.0 KB |
| delete_immediate | 2 | +17.27 MB | +12.02 MB | +972.0 KB |
| delete_later_deferred | 0 | +17.12 MB | +11.71 MB | -168.0 KB |
| delete_later_deferred | 1 | +66.01 MB | +60.38 MB | +36.0 KB |
| delete_later_deferred | 2 | +17.10 MB | +12.03 MB | +548.0 KB |
| release_resources_then_delete | 0 | +17.44 MB | +11.80 MB | -820.0 KB |
| release_resources_then_delete | 1 | +17.27 MB | +12.09 MB | +544.0 KB |
| release_resources_then_delete | 2 | +17.18 MB | +12.27 MB | +552.0 KB |
| release_resources_deferred | 0 | +17.17 MB | +12.23 MB | -560.0 KB |
| release_resources_deferred | 1 | +17.13 MB | +12.52 MB | +712.0 KB |
| release_resources_deferred | 2 | +17.08 MB | +12.47 MB | -276.0 KB |
| deferred_with_gc | 0 | +17.38 MB | +11.93 MB | -500.0 KB |
| deferred_with_gc | 1 | +17.16 MB | +12.14 MB | -36.0 KB |
| deferred_with_gc | 2 | +17.39 MB | +12.03 MB | -100.0 KB |
| deferred_with_gc_and_trim | 0 | +17.44 MB | +16.0 KB | +36.0 KB |
| deferred_with_gc_and_trim | 1 | +17.27 MB | +16.0 KB | -64.0 KB |
| deferred_with_gc_and_trim | 2 | +17.48 MB | +20.0 KB | -296.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.38 MB | 10.05 MB | +6.68 MB |
| 工作集 | 18.26 MB | 1.62 MB | -16.64 MB |
| 句柄数 | 217 | 224 | 7 |
| 线程数 | 4 | 5 | 1 |

