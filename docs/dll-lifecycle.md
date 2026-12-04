# Qt UI DLL 动态加载 / 卸载: 实现方式与效果保证

> 本文对应代码: `src/common/plugin_interface.h`、`src/host/plugin_loader.cpp`、
> `src/host/module_probe.cpp`、`src/host/scenarios.cpp`、`src/plugin_a`、`src/plugin_b`。
> 实测数据见 `results/dll-load-unload.md`。

## 1. 目标

一次跑完, 验证两个 UI 插件 DLL 能被**动态加载**、**真正卸载**(不是"看起来卸载了"),
并且在这个过程中不崩溃、不泄漏。

"真正卸载"这件事必须先定义清楚, 否则无法验证。上面的判定标准是:

| 判定维度 | 观测手段 | 通过条件 |
| --- | --- | --- |
| 模块是否离开进程 | `GetModuleHandleExW(UNCHANGED_REFCOUNT, 路径)` | 卸载后查不到该模块 |
| 进程模块总数 | `EnumProcessModulesEx` | 卸载后回到加载前的基线 |
| 插件活对象数 | 插件通过 `LiveCountCallback` 回调宿主 | 归零 |
| 进程私有内存 | `PROCESS_MEMORY_COUNTERS_EX::PrivateUsage` | 反复加载卸载后不持续增长 |
| 崩溃对照 | 故意做错顺序的子进程 | 以 `0xC0000005` 退出(证明风险是真的) |

`QLibrary::unload()` 返回 `true` **不能**作为"卸载成功"的证据 —— 它只代表
`FreeLibrary` 成功递减了引用计数。只要还有别的引用, 模块仍然留在进程里,
但调用方已经以为它走了。所以本项目一律以"模块是否还能被查出来"为准。

## 2. 整体结构

```
┌──────────────────────────── dll_test_host.exe ────────────────────────────┐
│                                                                        │
│  PluginLoader (A) ──┐                                                  │
│  PluginLoader (B) ──┼──► IUiPlugin (纯 C++ 虚接口)                     │
│                     │      ├─ createUi()  ──► 插件内部 new QWidget      │
│                     │      ├─ destroyUi() ──► 插件内部 delete QWidget   │
│                     │      ├─ shutdown()  ──► 停线程 / 停定时器          │
│                     │      └─ liveUiCount() / activeThreadCount()        │
│                     │                                                  │
│  ModuleProbe ───────┴──► 直接问 Windows: 模块还在不在? 内存涨了多少?    │
│                                                                        │
└────────────────────────────────────────────────────────────────────────┘
              │ LoadLibrary / FreeLibrary                     │
              ▼                                                │
┌──────────── ui_plugin_a.dll ────────┐  ┌──── ui_plugin_b.dll ─────┐
│  PluginAWindow : QWidget             │  │  PluginBWindow : QWidget │
│   QTimer + 跨模块信号                │  │   QTimer                 │
│  PluginAInstance : IUiPlugin         │  │  PluginBWorker : QThread │
│   静态登记表 + 兜底清理              │  │   PluginBInstance        │
└──────────────────────────────────────┘  └──────────────────────────┘
```

## 3. 插件 ABI: 契约怎么定

接口 (`src/common/plugin_interface.h`) 有三条硬规矩, 每一条都是为"能卸载"服务的:

1. **接口里不出现任何 Qt 类型。** 宿主与插件之间只用 `void*` 传递 `QWidget*`。
   好处: 宿主不需要共享插件的 moc 头文件; 插件升级 Qt 版本不会让宿主编译失败;
   也不存在两个 Qt 版本的 moc 产物混用的问题。

2. **接口不继承 QObject。** 纯 C++ 抽象类, 没有元对象, 也就没有"指向已卸载代码段的
   metaObject 指针"这类悬垂。跨模块只发生虚函数调用, 而虚表在 DLL 里 —— 所以
   **DLL 卸载后不能再调用任何接口方法**, 这条约束被写进了加载器的守卫里。

3. **销毁权归插件。** `createUi()` / `destroyUi()` 成对出现, `delete` 动作永远在 DLL 内部完成。
   宿主永远不跨模块 `delete` 插件创建的对象。

另外加了一层**版本协商**: 宿主加载后先调 `uiPluginAbiVersion()`, 与 `kPluginAbiVersion`
不一致直接拒绝加载并卸载 DLL。结构体布局不匹配导致的内存踩踏, 比拒绝加载糟糕得多。

## 4. 加载流程

```cpp
QLibrary lib(path);
lib.load();                                     // LoadLibrary
auto createFn = lib.resolve("createUiPlugin"); // 运行时解析, 不需要导入库
if (createFn() 的 ABI 版本 != 宿主版本) { lib.unload(); return 失败; }
plugin = createFn();                            // 插件实例, 虚表在 DLL 里
```

三个容易踩的点:

- **符号用 `extern "C"` 导出**, 避免 C++ name mangling 在跨编译器时对不上。
- **宿主不声明 `__declspec(dllimport)`**, 因为符号是运行时用 `QLibrary::resolve`
  解析的, 链接阶段根本不需要导入库。
- **`GetModuleHandleExW` 查询时必须带 `GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT`**。
  不带这个标志, 查询本身就会给模块加引用计数 —— 等于自己把要测的 DLL 钉死在进程里,
  永远卸不掉。

## 5. 卸载流程: 顺序为什么是这个顺序

```cpp
// 1. 守卫: 还有活 UI / 宿主还持有句柄 / 还有后台线程 -> 拒绝卸载
if (plugin->liveUiCount() > 0)       return 拒绝("仍有 N 个 UI 未销毁");
if (!m_handles.isEmpty())            return 拒绝("宿主仍持有 N 个句柄");
if (plugin->activeThreadCount() > 0) return 拒绝("仍有 N 个后台线程在运行");

// 2. 停掉 DLL 内部的后台线程与定时器
plugin->shutdown();

// 3. 销毁插件实例 —— 虚析构在 DLL 里, 此刻 DLL 还加载着
delete plugin;

// 4. 真正卸载
library.unload();   // FreeLibrary, 引用计数归零
```

每一步都不能换位置:

| 顺序错误 | 后果 |
| --- | --- |
| 先 `unload()` 再 `delete ui` | 虚表已随 DLL 卸载 → **访问冲突 0xC0000005**(已实测, 见 `bad_order_demo`) |
| 先 `unload()` 再 `delete plugin` | 同上, 插件实例的虚表也失效 |
| 线程没停就 `unload()` | 线程代码段被释放, 下一条指令跳进野内存 |
| UI 没销毁就 `unload()` | UI 的定时器 / 信号还在往已卸载的代码段回调 |

"先销毁 UI, 后卸载 DLL"不只是"推荐顺序", 而是被**守卫强制**的唯一合法顺序。

## 6. 五道闸门

加载器 (`src/host/plugin_loader.cpp`) 把顺序约束写成了可执行的检查:

1. **活 UI 闸门** — `liveUiCount() > 0` → 拒绝卸载。
2. **句柄闸门** — 宿主自己登记的句柄没清空 → 拒绝卸载。
3. **线程闸门** — `activeThreadCount() > 0` → 拒绝卸载。
4. **ABI 闸门** — 版本不匹配 → 加载阶段就拒绝。
5. **兜底闸门** — 插件实例析构时清空自己的静态登记表, 宿主就算忘了调 `destroyUi`,
   插件也会自己把残留 UI 收掉, 绝不允许 QWidget 泄漏到 DLL 之外。

被拒绝时返回**明确的中文原因**, 而不是崩溃 —— 宿主才能把问题上报出来。

## 7. 效果怎么"保证"

保证不是靠"记得按顺序写代码", 而是靠三件事:

### 7.1 把约定变成代码约束
卸载顺序、销毁权归属、线程清理全部固化在 `PluginLoader::unload()` 里,
业务代码只能调这一个入口, 没有第二条路径可以绕过守卫。

### 7.2 把"真的卸载了"变成可观测的断言
`ModuleProbe` 直接问内核:

```cpp
GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, 绝对路径, &h);
// 卸载后返回 FALSE -> 模块确实不在进程里了
```

同时用 `EnumProcessModulesEx` 数模块总数, 卸载后必须回到基线 ——
这一条能抓住"只卸了一个插件, 另一个还挂着"这类半吊子情况。

### 7.3 用对照实验证明风险是真的
`src/host/bad_order_demo.cpp` 故意做错顺序: 建 UI → 直接 `unload()` → `delete ui`。
实测退出码 `0xC0000005`(访问冲突)。

这说明守卫拦下来的不是假想风险。没有这个对照实验, "我们加了守卫"只是一句话;
有了它, 守卫是被实证支撑的设计决策。

## 8. 踩坑清单

| 坑 | 现象 | 本项目的做法 |
| --- | --- | --- |
| 跨模块 `delete` | 卸载后访问虚表 → 0xC0000005 | 销毁权归插件, `destroyUi()` 在 DLL 内 delete |
| **双 Qt 实例** | 插件目录里自带一份 Qt, 出现两套元对象系统, 信号槽 / 类型转换静默失效 | 场景 `single_qt_instance` 比对宿主与插件看到的 `Qt6Core/Qt6Widgets` 基址, 必须完全相同 |
| 后台线程未停 | 线程代码段被释放 | `shutdown()` + `activeThreadCount()` 闸门 |
| `QLayout` 悬垂项 | 宿主把插件 UI 塞进 `QVBoxLayout`, 布局项持有跨模块引用 | 宿主容器**不带布局**, 插件 UI 用 `setGeometry` 摆放; 插件自己的布局完全在 DLL 内部 |
| 插件静态对象析构顺序 | DLL 静态对象在 `FreeLibrary` 时析构, 可能用到已销毁的 Qt 全局状态 | 插件静态登记表只持有 `QWidget*`, 且宿主在 `QApplication` 析构前就完成卸载 |
| 资源系统残留 | 插件的 `qrc` 资源随 DLL 加载 | 插件 A 带了一个 `qrc`, 卸载时随资源系统一起释放; 资源只用于展示, 不被宿主持有 |
| 跨模块信号 | 宿主连到插件信号, 卸载后回调野指针 | 连接的生命周期由发送方 (插件 UI) 兜底, UI 销毁时自动断开; 场景 `cross_module_signal` 验证卸载后不再有回调 |
| `QString::arg` 重载陷阱 | `.arg(指针, 指针)` 第二个参数被当成 **fieldWidth**, QString 按指针值(10^18 量级)补零 → 进程卡死 | 一律用 `.arg(QString::number(...))` 显式转换 |

## 9. 搬到真实项目时的检查清单

- [ ] 插件接口头里没有 Qt 类型、没有 QObject 基类
- [ ] `createUi` / `destroyUi` 成对, 且 `delete` 在 DLL 内部
- [ ] 宿主容器不用 `QLayout` / `QStackedWidget` 装跨模块控件
- [ ] 插件的后台线程在 `shutdown()` 里 join 完
- [ ] 插件目录里**没有**自带的 Qt DLL
- [ ] 卸载后用 `GetModuleHandleExW` 验证模块真的消失
- [ ] 卸载失败返回原因, 而不是崩溃
- [ ] 有对照实验证明顺序错了真的会崩

## 10. 场景清单

| 场景 | 验证什么 |
| --- | --- |
| `load_use_unload` | 两插件同时加载 → 建 UI → 跑事件循环 → 销毁 → 卸载, 模块真正消失, 模块数回基线 |
| `guard_refuses_unsafe_unload` | 还有活 UI 时卸载被拒绝并给出原因, 且 DLL 没被误卸载 |
| `repeat_cycle_no_leak` | 反复 20 轮加载/卸载, 每轮模块都消失, 活对象数为 0, 私有内存不增长 |
| `single_qt_instance` | 宿主与两个插件共用同一份 Qt6Core / Qt6Widgets |
| `thread_cleanup_before_unload` | `shutdown()` 后线程数归零, 之后才能卸载 |
| `cross_module_signal` | 插件信号送达宿主; UI 销毁后连接自动断开; 卸载后事件循环不崩 |
| `double_unload_safe` | 重复卸载安全失败, 返回"插件未加载" |
| `bad_order_demo_crashes` | 对照实验: 错误顺序以 `0xC0000005` 崩溃 |

## 11. 交互式演示

除了自动化场景, 还有一个可以亲手点的窗口 (§--gui§):

- **① 加载两个插件** —— 两个插件的界面被嵌进宿主窗口, 各自独立计时
  (插件 A 是定时器 tick, 插件 B 是后台线程 heartbeat);
- **② 卸载两个插件** —— 界面消失, 横幅显示"模块是否还在进程里: A=已消失, B=已消失";
- **③ 违规卸载试试** —— 在插件界面还活着时强行卸载, 守卫拒绝并给出原因,
  界面照常计时、DLL 完好无损。

状态栏每 200ms 刷新一次, 实时显示每个插件的
"已加载 / 模块在进程内=是|否 / 活对象=N / tick=N"。

截图见 §results/demo/§。§--gui-auto§ 可以自动播放整个演示脚本。

## 12. 怎么跑

```powershell
# 编译 (VS2026 + CMake + Ninja, 工具链自动发现)
powershell -ExecutionPolicy Bypass -File scripts\build.ps1

# 跑测试 (ctest + 完整跑一遍出报告)
powershell -ExecutionPolicy Bypass -File scripts\run_tests.ps1

# 只跑单个场景
.\build\bin\dll_test_host.exe --scenario load_use_unload --iterations 50

# 列出所有场景
.\build\bin\dll_test_host.exe --list
```

环境变量 `QT_QPA_PLATFORM=offscreen` 下走离屏渲染, 不需要桌面会话。
要真看窗口, 用 `--platform windows`。
