# 06. Application Verifier 与进程内存监控家族  (P2)

> **定位**：**证伪型**手段。AppVerifier 回答“这块内存有没有被写坏”，**不**回答“这 1 GB 去了哪”。
> **配套封装脚本**：`scripts/tools/06_appverifier_pmm.ps1`
> **命令依据**：[docs/reference/official-tool-commands.md](../reference/official-tool-commands.md) 第 6 节（Application Verifier 与 “PMM”）。
> **本机环境**：Windows 11 家庭版 10.0.26300 x64，**非管理员**。

---

## 1. 这一招能回答什么问题

### 能回答

- **“这 1 GB 里有没有隐藏的堆损坏 / 越界写？”** AppVerifier 的 `Heaps` 层会检测堆错误。官方原文：“Nearly 10% of application crashes on Windows systems are due to heap corruption.”
- **“越界写是谁干的？”** Heaps 层报的越界会给出**分配点调用栈**——这是本篇最有价值的一条输出。
- **“有没有句柄 / 锁 / 注册表 / 文件系统的误用？”** 官方《Problems you can investigate with AppVerifier》明确点名：无效句柄、内存损坏或堆问题、注册表与 Win32 API 误用、以及“能否在受限（非管理员）环境下运行”。
- **“程序在低资源环境下会不会崩？”** `Low Resource Simulation` 层做故障注入。
- **PMM 家族（地址与进程视角）**：`VMMap` 做内存类型分桶（Image / Private Data / Mapped Files / Heap / Stack）；`procexp64.exe` 给出进程树、内存分类与句柄；`ProcMon` 给出进程的内存分配**事件流**。

### 不能回答

- ❌ **不回答“内存多了去哪了”。** AppVerifier 是**证伪工具**（证明“没有堆损坏”），不是归因工具。主线仍应是 ETW VirtualAlloc 栈 + UMDH。
- ❌ **不能对运行中的进程启用。** 官方原文：“Application Verifier cannot be enabled for a running process.” → 必须先配置、再启动程序。
- ❌ **不区分 1 GB 的构成。** 它不告诉你多少是堆、多少是裸分配。
- ❌ **不能替代 page heap 专项。** AppVerifier 自带的 Page Heap 有 Full / Light 两种口味，与 `gflags` 的页堆是两套入口（见第 08 篇）。

### 与自研主线的分工

| 维度 | 工具 | 回答 |
| --- | --- | --- |
| 地址 + 类型分桶 | `memvad`（自研） | 这 1 GB 是堆 / 裸分配 / 映射 / 映像 |
| 分配点归因 | `memtrack`（自研）、UMDH（第 04 篇）、ETW（第 05 篇） | 谁分配的 |
| **正确性取证** | **AppVerifier（本篇）** | 是不是被写坏了 |
| 进程树 / 事件流 | ProcMon、Process Explorer、VMMap | 哪个子进程吃的、事件顺序 |

---

## 2. 前置条件

### 工具

| 工具 | 路径 / 来源 | 说明 |
| --- | --- | --- |
| **`appverif.exe`** | `C:\Windows\System32\appverif.exe`（✅ 本机实测存在，版本 `10.0.26100.9457`） | **Windows SDK 组件**。官方页面写的是 `AppVerif.exe`，本机文件名是 `appverif.exe`（Windows 文件名不区分大小写） |
| `Procmon64.exe` / `Procmon.exe` | Sysinternals Process Monitor（绿色 ZIP，免安装） | 采内存分配**事件流**；本机 ❌ 缺失 |
| `procexp64.exe` | Sysinternals Process Explorer | 进程树 + 内存分类；本机 ❌ 缺失 |
| `VMMap.exe` | Sysinternals VMMap | **地址视角**的内存分布；本机 ❌ 缺失（见 `03_vmmap_diff.ps1`） |
| 调试器（cdb） | Debugging Tools for Windows | AppVerifier 出错时需要断到调试器看栈 |

官方安装说明：“Application Verifier is included in the Windows Software Development Kit (SDK). To install Application Verifier, select the checkbox for the tool during installation of the SDK.”

### 权限

- 官方原文：“The current user must be a member of the **Administrators** group on the computer.” → **需要管理员**（AppVerifier 要写 IFEO 注册表项）。
- ✅ 本机实测：非管理员下执行 `appverif.exe /?` **启动即报** “The requested operation requires elevation”。
- ProcMon 采内核事件也需要管理员。

### 其他前置条件

- **不能对运行中的进程启用**；设置会**一直保留直到显式删除**。
- 官方建议**在调试器下运行**目标程序（出错时中断到调试器并给出分配栈）。
- 官方声明**不支持 ARM64EC**。
- Full Page Heap 会显著放大内存占用（每个分配多占一整页）→ 1 GB 级进程要预估。

### 本机现状（✅ 只读核实，2026-12-06）

| 项 | 结果 |
| --- | --- |
| `appverif.exe` | ✅ 存在 → `C:\Windows\System32\appverif.exe`，文件版本 `10.0.26100.9457` |
| `appverifier.exe` | ❌ 不存在（**这个文件名本身就是错的**，见第 5 节） |
| 管理员 | ❌ 否 → `appverif.exe` 直接被拒 |
| `Procmon64.exe` / `procexp64.exe` / `VMMap.exe` | ❌ 均不存在（需先跑 `tools\setup\fetch_tools.ps1`） |
| `c:\Windows\System32\appverif.exe` 能否列出帮助 | ❌ 未实测（非管理员启动即被拒） |

---

## 3. 操作步骤

### 3.1 封装脚本

```powershell
# 启用验证层 (下次启动目标程序时生效)
powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Enable Heaps,Locks

# 查询当前设置
powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Show

# 关闭某一层
powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Disable Heaps

# 一次性验证运行
powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Verify

# ProcMon 采内存事件流 (需要管理员)
powershell -ExecutionPolicy Bypass -File scripts\tools\06_appverifier_pmm.ps1 -ProcMon -DurationSec 20
```

> ⚠️ **脚本没有任何“清理全部设置”的动作**。用完必须手工执行 `appverif /n <exe>`（见 3.3）。

### 3.2 底层原始命令（cmd）

```cmd
:: 启用基础概念测试 (官方示例, 一次性)
appverif /verify MyApp.exe

:: 为两个应用启用两个验证层 (官方示例)
appverif -enable Heaps Locks -for notepad.exe iexplore.exe

:: 低资源模拟 (故障注入)
appverif /verify mytest.exe /faults 50000 1000 d3d9.dll

:: 查询当前设置
appverif -query Heaps -for notepad.exe

:: 只关闭某一层
appverif -disable Heaps -for notepad.exe

:: 删除全部设置 (官方推荐的"用完清理")
appverif /n MyApp.exe
```

### 3.3 底层原始命令（PowerShell）

```powershell
$appverif = 'C:\Windows\System32\appverif.exe'
$exe      = 'D:\test\Shining_QT\build\bin\multipage_harness.exe'

# 1) 启用 Heaps + Locks (必须先配置, 再启动程序)
& $appverif -enable Heaps Locks -for $exe

# 2) 确认设置
& $appverif -query Heaps -for $exe

# 3) 在调试器下跑目标程序 (出错会断到调试器并给出分配栈)
& 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe' -y "C:\Symbols\App;C:\Symbols\Win" $exe

# 4) 测完清理 (务必!)
& $appverif -n $exe
```

### 3.4 官方完整命令行（核对用）

```text
appverif /verify TARGET [/faults [PROBABILITY [TIMEOUT [DLL ...]]]]
appverif -enable LAYER ... -for TARGET ... [-with [LAYER].PROPERTY=[VALUE] ...]
appverif -disable LAYER ... -for TARGET ...
appverif -query LAYER ... -for TARGET ...
appverif -configure STOP ... -for TARGET ... [-with STOPPROPERTY=[VALUE] ...]
appverif -logtofile {enable|disable}
```

> `-configure STOP ... -for TARGET` 是配置“发现错误时怎么办”（断到调试器 / 终止等）；`-with` 用于给层或 STOP 加属性。

### 3.5 ProcMon 路线（内存分配事件流）

脚本用到的 ProcMon 命令（源码原文）：

```powershell
# 开始采集, 落 .pmc
& $pm /AcceptEula /Quiet /Minimized /BackingFile $pmLog

# 停止采集
& $pm /Terminate
```

```cmd
procmon64.exe /AcceptEula /Quiet /Minimized /BackingFile C:\out\procmon.pmc
:: ...复现问题...
procmon64.exe /Terminate
```

产出的 `.pmc` 用 `procmon.exe` 打开，**过滤“操作 = VirtualAlloc”**，就能看到分配事件与调用栈。

### 3.6 “PMM” 的准确定义

> ❌ **微软官方工具清单里没有名为 “PMM” 的内存调试工具。** Microsoft Learn 的《Event Tracing Tools》《Tools Included in Debugging Tools for Windows》《Application Verifier》均查不到 “PMM” 这个工具名；“Private Memory Manager” / “Process Memory Manager” 也不是任何微软官方可执行工具的名字。

本工程把 **PMM 理解为“进程内存监控家族”的统称**，对照表如下：

| 若 PMM 指的是 | 本工程对应工具 | 官方路径 / 来源 |
| --- | --- | --- |
| 页面堆监控 | AppVerifier 的 Page Heap（Full / Light）+ `gflags` 页堆 | `appverif.exe` / `gflags.exe`（见第 08 篇） |
| 进程内存监控 | `procexp64.exe` | Sysinternals Process Explorer |
| 进程行为监控 | `procmon64.exe` | Sysinternals Process Monitor |
| 地址视角内存分布 | `VMMap.exe` | Sysinternals VMMap（见 `03_vmmap_diff.ps1`） |
| 真正的“私有内存”视图 | `memvad.exe`（自研） | `src/tools/memvad` |

> ⚠️ 若 “PMM” 是贵司或某三方文档的**内部缩写**，请回溯其出处再定性——本工程不臆测其含义。

---

## 4. 输出判读

### 4.1 AppVerifier 日志在哪、怎么读

- 官方原文：“All data created during AppVerifier analysis is stored in the **%USERPROFILE%\AppVerifierLogs** folder in a **binary format**. These logs can then be converted to XML via the user interface or command line for further analysis.”
- 典型路径：**`C:\Users\<用户名>\AppVerifierLogs\`**
- 转 XML：官方说可用 UI 或命令行；⚠️ **具体命令行开关名需以 `appverif.exe /?` 输出为准**（本机非管理员无法列出完整帮助）。
- 查看 XML 的官方建议：用任意 XML 工具查看，例如导入 Microsoft Excel 后用筛选 / 数据透视表重组分析。

### 4.2 判读清单

| 看到什么 | 结论 |
| --- | --- |
| 目标程序启动后**在调试器里断下**，且栈里有分配点 | ✅ Heaps 层抓到了越界/误用 → 直接看断点处的栈 |
| 目标程序**正常运行到结束，日志目录里没有新文件** | ⚠️ 可能是层没生效（配置时目标程序已在运行）/ 目标不匹配 / 日志没开 |
| `appverif -query Heaps -for <exe>` 没有任何输出 | ❌ 该目标没有启用任何设置 |
| 报 “The requested operation requires elevation” | ❌ 非管理员（本机已实测到此提示） |
| Full Page Heap 下进程内存暴涨数倍 | ⚠️ **正常现象**（每个堆块多占一整页），不是泄漏 |

### 4.3 从输出落到“哪个函数在分配”

1. AppVerifier 报的越界会给出**分配点的调用栈**（不是写入点的栈）。
2. 在调试器里用 `kb` 看当前栈（写入者），用 `!heap -p -a <地址>` 看分配者。
3. 栈里的模块名直接归类：`Qt6Gui!` → Qt 侧；自己 exe 的符号 → 自己的代码。
4. 若堆被写坏导致 1 GB 异常增长：**“谁写坏了”**（AppVerifier）与**“谁申请了 1 GB”**（UMDH / ETW）是两个问题，要分别回答。

### 4.4 ProcMon 判读

- 打开 `.pmc` → **Tools → Filter** → `Operation is VirtualAlloc` → 看调用栈列。
- 关注 `VirtualAlloc` 事件的 `Size` 与调用栈，排序后就是分配点排名。
- ProcMon 的堆栈需要符号才能显示函数名；离线时把 PDB 放好再用 Options → Configure Symbols。

---

## 5. 局限与坑

### 官方文档明确写的限制

- 需要**管理员**。
- **不能对运行中的进程启用**；设置会一直留存直到显式删除（官方推荐 `appverif /n <target>`）。
- **Full Page Heap 在大内存进程上会显著放大内存占用**（每次分配多占一整页）→ 1 GB 级进程要预估。
- AppVerifier 只能查**原生（unmanaged）**代码；Qt/QML 是原生的，可用。
- **Full / Light 两种 Page Heap**：**Full 是默认**；Full 会在检测到损坏时**立即强制中断到调试器**（**必须在调试器下运行**，也最耗资源）；Light 在进程退出前不会崩，但会给出分配点的**栈回溯**，诊断耗时明显更长。官方建议：先用 Full（崩得早、栈全），出现计时问题再退到 Light。
- 官方声明**不支持 ARM64EC**。

### ❌ 与常见说法不符（本篇已逐条核对官方文档）

| 流传写法 | 官方事实 |
| --- | --- |
| `appverifier.exe -enable ...` | 官方可执行文件名是 **`appverif.exe`**（官方页面写 `AppVerif.exe`），**没有** `appverifier.exe` |
| `appverif -enable Heaps -enable Locks -for x.exe` | 动词是 **一次一个**：`-enable LAYER ... -for TARGET ...`，多个层写在**同一个** `-enable` 后面（`-enable Heaps Locks -for x.exe`） |
| `appverif -enable Heaps -for x.exe --disable` 之类 | 关闭用 `-disable LAYER ... -for TARGET ...`；删除全部用 `/n TARGET` |
| “PMM” 是微软的内存调试工具 | **查无此名**（见 3.6） |

### 本工程预研时实际踩到的坑

1. **非管理员下 `appverif.exe` 连帮助都打不开**：启动即报 “The requested operation requires elevation”。所以**本机无法列出完整的验证层清单**（参考文档附录 B11 仍是未核实项）。
2. **封装脚本没有“删除全部设置”的分支**：`06_appverifier_pmm.ps1` 只有 `-Enable` / `-Disable` / `-Show` / `-Verify` / `-ProcMon`，**没有** `-RemoveAll`。脚本结尾只是把 `appverif /n <exe>` 打印成提示。→ **必须手工执行**，否则验证层会一直挂着拖慢程序。
3. **脚本里的 `Find-Tool 'appverifier.exe'` 回退是多余的**：`appverif.exe` 在 `C:\Windows\System32` 里（PATH 可见），`appverifier.exe` 这个名字本来就不存在。这条回退无害，但**不要**据此以为存在 `appverifier.exe`。
4. **AppVerifier 的 `Heaps` 层与 `gflags` 的页堆是两套入口**：前者用 `-enable Heaps -for <exe>`，后者用 `gflags /i <exe> +hpa`（见第 08 篇）。两者都写 IFEO，**不要混着记**。
5. **`-Enable Heaps,Locks` 的参数写法**：脚本用 `[string[]]$Enable`，PowerShell 里要写成 `-Enable Heaps,Locks`（逗号分隔成一个参数）或 `-Enable Heaps,Locks`（逗号分隔成数组）。写成 `-Enable Heaps -Enable Locks` 会被 PowerShell 解析成重复参数而报错。

---

## 6. 本次预研的验证结果

### ✅【已实测】—— 本轮（2026-12-06，管理员）

> 第 2 节"本机现状"是上一轮非管理员环境下的只读核实结果, 本轮已变(管理员权限, 并已安装 Debugging Tools for Windows)。
> 本轮新增的行标 **（本轮）**。

| 验证项 | 方法 | 结果 |
| --- | --- | --- |
| `appverif.exe` 是否存在及路径 | `Get-Command appverif.exe` | ✅ `C:\Windows\system32\appverif.exe` |
| 文件版本 | `Get-Item ... .VersionInfo` | ✅ `FileVersion 10.0.26100.9457 (WinBuild.160101.0800)` |
| `appverifier.exe` 是否存在 | `Get-Command appverifier.exe` | ❌ 不存在（文件名本身错误） |
| 非管理员下能否运行（上一轮） | `appverif.exe /?` | ❌ 报 “The requested operation requires elevation”（与既有方案文档 A7 一致） |
| 管理员权限（上一轮） | `WindowsPrincipal.IsInRole(Administrator)` | ❌ False；**本轮已是管理员** |
| ProcMon / Process Explorer / VMMap | `Get-Command` | ❌ 三者均不存在 |
| 封装脚本的动词用法 | 读 `06_appverifier_pmm.ps1` 源码 | ✅ 使用 `-enable <LAYERS> -for <exe>` / `-disable <LAYERS> -for <exe>` / `-query Heaps -for <exe>` / `/verify <exe>`，与官方语法一致 |
| 封装脚本的 ProcMon 命令 | 读脚本源码 | ✅ `/AcceptEula /Quiet /Minimized /BackingFile <pmc>` + `/Terminate` |
| **启用 Heaps 层（本轮）** | `appverif.exe -enable Heaps -for <exe>` | ✅ **rc=0** |
| **查询当前设置（本轮）** | `appverif.exe -query Heaps -for <exe>` | ✅ 显示 `Test [Heaps] enabled. Full = true, Traces = true` |
| **验证层是否真的加载（本轮）** | cdb 下跑目标程序 | ✅ `AVRF: heapbug.exe: pid 0x83C8: flags 0x80000001: application verifier enabled` |
| **越界写是否真的中断到调试器（本轮）** | cdb 下跑 heapbug `overflow` | ✅ **已复现**: `Access violation - code c0000005` + 栈帧 `heapbug!do_overflow+0x68` |
| **重复释放（本轮）** | cdb 下跑 heapbug `doublefree` | ✅ `VERIFIER STOP 0000000000000007: Heap block already freed. This verifier stop is not continuable. Process will be terminated` + 栈 `vrfcore!VerifierStopMessageEx+0x858` → `verifier!VerifierStopMessage+0xbc` |
| **导出 XML 日志（本轮）** | `appverif -export log -for <exe> -with To=<xml>` | ⚠️ 命令可用, 但本次因弹窗被强杀, 只写出 **204 字节空壳** → XML 内容结构**仍未实测** |
| **清理（本轮）** | `appverif -disable Heaps -for <exe>` | ✅ 正常 |
| **堆违规触发器（本轮）** | `src\tools\heapbug\heapbug.cpp` | ✅ 新增, 模式 `overflow` / `doublefree` / `uaf` / `leak` / `loop <ms>` / `--list`, 已接入 CMakeLists(`/MT` 静态 CRT、`/utf-8 /W4 /permissive- /Zi` + `/DEBUG`)。**坑**: 必须用 `GetProcessHeap()` 的**默认进程堆**, `HeapCreate` 私有堆 AppVerifier 不覆盖; 另一个坑是漏 `#include <stdlib.h>` 导致 `atoi` 未声明、编译失败, 跑起来的还是旧二进制 |

证据: `results\appverifier\{av_overflow.txt, av_doublefree.txt, avlog.xml}`

### 📄【依据官方文档，未在本机实测】

- `appverif -enable Heaps Locks -for <exe>` 的**多验证层一次性启用**行为（本轮只测了单个 `Heaps`）。
- `appverif /n <exe>` 的清理效果（IFEO 项是否消失）—— 本轮用的是 `-disable Heaps -for <exe>`。
- `appverif /verify <exe> /faults 50000 1000 d3d9.dll` 的故障注入效果。
- `appverif -configure STOP ... -for <exe>` 的 STOP 行为配置。
- `%USERPROFILE%\AppVerifierLogs` 下二进制日志的实际结构与转 XML 的命令行开关。
- **完整验证层清单**（官方正文点名 Basics / Heaps / Locks / LuaPriv / Low Resource Simulation；完整清单需 `appverif.exe /?`）。
- ProcMon 的 VirtualAlloc 事件过滤与调用栈显示效果。

### ⚠️【仍需…验证】

1. `appverif.exe /?` 的**完整输出** → 补齐验证层清单与 XML 转换开关（参考文档 B11 / B12 至今未核实）。
2. **在 Qt/QML 目标程序上**跑同样的验证（本轮用的是本工程的 `heapbug.exe` 小程序, 不是 Qt/QML 主程序）。
3. Full Page Heap 下的**内存放大倍率**实测（官方只说“显著放大”，没给数字）→ 1 GB 级进程能不能跑得起来。
4. `-disable Heaps -for <exe>` / `appverif /n <exe>` 之后，确认 IFEO 里该目标的项被彻底移除。
5. ProcMon 采到的 VirtualAlloc 事件里，调用栈能否在本工程符号下解析成函数名。
6. AppVerifier 与第 08 篇 `gflags` 页堆的**结论一致性**（同一个越界 bug，两套工具是否都报出来）—— 本轮两边各自复现了越界与重复释放, 但**没有做逐条对照**。

---

## 7. 离线复用清单

### A. 文件准备

- [ ] Windows SDK（提供 `appverif.exe`）；目标机确认 `C:\Windows\System32\appverif.exe` 存在
- [ ] Debugging Tools for Windows（`cdb.exe`，Full Page Heap 必需）
- [ ] Sysinternals Process Monitor（`Procmon64.exe` + `Procmon.exe`）
- [ ] Sysinternals Process Explorer（`procexp64.exe`）
- [ ] Sysinternals VMMap（`VMMap.exe`，见 `03_vmmap_diff.ps1`）
- [ ] 被测应用的 PDB
- [ ] 本仓库的 `scripts\tools\06_appverifier_pmm.ps1`、`scripts\tools\03_vmmap_diff.ps1`

### B. 目录准备

- [ ] `C:\Symbols\App`、`C:\Symbols\Win`（符号目录；离线**不写 `srv*`**）
- [ ] `%USERPROFILE%\AppVerifierLogs`（自动生成；**离线前确认这个路径所在盘有空间**）
- [ ] `C:\out`（ProcMon 的 `.pmc` 落盘）

### C. 环境变量

- [ ] `_NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win`
- [ ] ProcMon 的符号目录在 GUI 里配置（Options → Configure Symbols → 指向 `C:\Symbols\App`）

### D. 执行前检查

- [ ] 会话是**管理员**
- [ ] **目标程序当前没有运行**（不能对运行中的进程启用）
- [ ] 磁盘空间足够（Full Page Heap 会把内存占用放大数倍）
- [ ] 调试器已就位（`cdb.exe` 路径确认）

### E. 执行后清理（必做）

- [ ] `appverif /n <exe>` —— **删除全部设置**（脚本不做，必须手工）
- [ ] `appverif -query Heaps -for <exe>` 复核已无设置
- [ ] 确认 IFEO 下该目标没有残留项
- [ ] 归档 `%USERPROFILE%\AppVerifierLogs` 下本次的日志（二进制，可转 XML 后再分析）

### F. 结果归档

- [ ] AppVerifier 原始日志（`%USERPROFILE%\AppVerifierLogs\*.xml` 或二进制原件）
- [ ] 调试器断点处的栈（`kb` 输出）
- [ ] ProcMon 的 `.pmc`（**过滤 VirtualAlloc 后的 CSV 导出**）
- [ ] 结论：AppVerifier **是否证明了“存在堆损坏”**（是/否），以及损坏点的分配栈
