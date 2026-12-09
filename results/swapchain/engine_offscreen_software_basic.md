# QML 页面内存占用测试结果

| 项 | 值 |
| --- | --- |
| 生成时间 | 2026-12-04T11:27:17 |
| 平台插件 (QT_QPA_PLATFORM) | offscreen |
| 渲染后端 (QSG_RHI_BACKEND) | software |
| 渲染循环 (QSG_RENDER_LOOP) | basic |
| 页面模型 | 常驻引擎 + QQmlComponent 页面 |
| QML 文件 | `qrc:/qml/MemoryTestItem.qml` |
| 本轮耗时 | 21259 ms |

## 1. 创建一个 QML 页面的内存成本

采样点: `基线` = 页面创建前; `容器构造` = 窗口/引擎对象构造完; `QML 实例化` = QML 解析并生成对象树; `首帧渲染` = 场景图与渲染资源就绪。

| 阶段 | 虚拟内存 | 提交量 | 工作集 |
| --- | --- | --- | --- |
| 基线 | 4.18 GB | 22.01 MB | 712.0 KB |
| 容器构造 (常驻引擎 + QQmlComponent 页面) | +0 B | +28.0 KB | +1.25 MB |
| QML 解析 + 对象树 | +16.0 KB | +776.0 KB | +5.34 MB |
| 首帧渲染 (场景图) | +1.88 MB | +3.88 MB | +6.01 MB |
| **合计 (页面创建成本)** | **+1.90 MB** | **+4.67 MB** | **+12.59 MB** |

## 2. 释放手段对比矩阵

`归还` = 释放后回到基线的量 (>0 表示还给系统); `残留` = 释放完仍占用的量。

| 释放手段 | 归还虚拟内存 | 归还提交量 | 归还工作集 | 残留虚拟内存 | 残留提交量 | 残留工作集 | 还能换出 | 线程变化 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 立即 delete | +1.89 MB | +4.39 MB | +4.22 MB | +8.0 KB | +284.0 KB | +8.38 MB | -9.00 MB | 0 |
| deleteLater + DeferredDelete | +1.87 MB | +3.88 MB | +4.07 MB | +8.0 KB | +1.11 MB | +8.83 MB | -9.46 MB | 0 |
| releaseResources + delete | +1.85 MB | +4.35 MB | +4.17 MB | -12.0 KB | -684.0 KB | +9.63 MB | -10.25 MB | 0 |
| releaseResources + deleteLater | +1.89 MB | +3.65 MB | +3.93 MB | +4.0 KB | +856.0 KB | +9.03 MB | -9.66 MB | 0 |
| DeferredDelete + JS GC + 清组件缓存 | +1.89 MB | +4.32 MB | +2.73 MB | -8.0 KB | -360.0 KB | +10.26 MB | -10.89 MB | 0 |
| DeferredDelete + JS GC + 清缓存 + 工作集裁剪 | +1.88 MB | +3.93 MB | +14.50 MB | +8.00 MB | +336.0 KB | +180.0 KB | -824.0 KB | 0 |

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
| delete_immediate | 0 | +14.66 MB | +10.98 MB | +68.0 KB |
| delete_immediate | 1 | +13.07 MB | +9.33 MB | +96.0 KB |
| delete_immediate | 2 | +13.23 MB | +9.50 MB | +484.0 KB |
| delete_later_deferred | 0 | +14.31 MB | +61.13 MB | -136.0 KB |
| delete_later_deferred | 1 | +13.21 MB | +9.84 MB | +296.0 KB |
| delete_later_deferred | 2 | +13.34 MB | +9.93 MB | +556.0 KB |
| release_resources_then_delete | 0 | +13.32 MB | +9.91 MB | -4.0 KB |
| release_resources_then_delete | 1 | +13.38 MB | +9.94 MB | +140.0 KB |
| release_resources_then_delete | 2 | +14.00 MB | +10.48 MB | -340.0 KB |
| release_resources_deferred | 0 | +13.27 MB | +9.87 MB | +284.0 KB |
| release_resources_deferred | 1 | +13.45 MB | +9.95 MB | +196.0 KB |
| release_resources_deferred | 2 | +13.48 MB | +9.95 MB | -108.0 KB |
| deferred_with_gc | 0 | +13.41 MB | +10.58 MB | -732.0 KB |
| deferred_with_gc | 1 | +14.83 MB | +11.93 MB | +232.0 KB |
| deferred_with_gc | 2 | +14.85 MB | +11.98 MB | +236.0 KB |
| deferred_with_gc_and_trim | 0 | +14.88 MB | +184.0 KB | -108.0 KB |
| deferred_with_gc_and_trim | 1 | +14.86 MB | +184.0 KB | +196.0 KB |
| deferred_with_gc_and_trim | 2 | +14.88 MB | +188.0 KB | -116.0 KB |

## 4. 进程级内存

| 指标 | 进程开始 | 进程结束 | 差值 |
| --- | --- | --- | --- |
| 虚拟内存 | 4.15 GB | 4.17 GB | +16.01 MB |
| 提交量 | 3.38 MB | 10.76 MB | +7.38 MB |
| 工作集 | 18.27 MB | 4.88 MB | -13.39 MB |
| 句柄数 | 217 | 222 | 5 |
| 线程数 | 4 | 5 | 1 |

