# Windows 官方内存调试工具命令行速查（离线复用版）

> **生成日期**：2026-12-06
> **目标场景**：在**离线 Windows 电脑**上定位"某进程约 1 GB 无法定位的提交内存（Commit / PrivateUsage）"的排查流程。
> **配套文档**：[docs/windows-memory-investigation-plan.md](../windows-memory-investigation-plan.md)（总体方法论）、[docs/qml-memory-report.md](../qml-memory-report.md)（阶段一结论）。
> **本文件只收录可直接粘贴执行的命令**，不含伪代码占位。

## 标记约定

| 标记 | 含义 |
| --- | --- |
| ✅【本机实测】 | 2026-12-06 在本机（Windows 10 10.0.26300 x64，**非管理员**）实际执行过，证据见附录 A |
| 📄【官方文档】 | 依据 Microsoft Learn / microsoft 官方仓库逐字核对过原文，**未在本机实测**（本机缺工具或缺权限） |
| ⚠️【需实测确认】 | 官方文档未明确、或不同版本行为可能有差异，执行前先小步验证 |
| ❌【与常见说法不符】 | 流传的写法在官方文档中不存在或语义不同，本文给出正确写法 |

---

## 0. 最小可用组合

| 组合 | 需要安装 | 能回答的问题 | 回答不了的问题 | 管理员 |
| --- | --- | --- | --- | --- |
| **只装 WPT**（WPR + WPA） | Windows Performance Toolkit（随 Windows ADK）<br>`C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\` | ①进程提交量随操作序列的曲线<br>②`VirtualAlloc` 的**调用栈**（谁在申请大块内存）<br>③堆分配统计（`Heap`）、驻留集引用（`ResidentSet`/`ReferenceSet`） | ①单个虚拟地址 → 分配点（需再查）<br>②两次快照自动差分（ETL 不自带 diff，要外部脚本） | 采集要；分析不要 |
| **只装 WPT + WinDbg** | 上面 + Debugging Tools for Windows<br>`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\` | ①上面全部<br>②`!heap -x <地址>`：**地址 → 堆块**（所属堆、tag、填充模式）<br>③`!heap -stat` / `!heap -s`：堆使用统计<br>④`!heap -p -a <地址>`：完整页堆下的块详情<br>⑤离线 dump 分析 | UMDH 风格的"两次快照按栈差分"（那是 UMDH 的活） | 附加提权进程要；同用户进程通常不要 |
| **只装 Sysinternals** | VMMap / Process Explorer / RAMMap（绿色 ZIP，免安装） | ①**类型分桶**：Image / Private Data / Mapped Files / Heap / Stack<br>②进程树 + 哪个子进程吃了 1 GB<br>③系统级构成：文件缓存 / 分页池 / 非分页池 | ①**分配调用栈**（完全没有）<br>②地址级归因 | VMMap/PE 读本用户进程免管理员；RAMMap 要管理员 |
| **只装 PerfView** | `PerfView.exe`（单文件，免安装） | ①一个 EXE 的 ETW 采集 + 离线分析一体化<br>②`VirtualAlloc` 分配调用栈（原生）<br>③.NET GC 分配栈 | ①多进程同时监控弱<br>②要 PDB 才能解析到函数 | 采集要；分析已有 ETL 不要 |

> **本机现状（✅ 实测，2026-12-06）**：`wpr.exe` 在 `C:\Windows\System32\wpr.exe`；`tracerpt.exe` 在 `C:\Windows\System32\tracerpt.exe`；`tracelog.exe` / `tracefmt.exe` 在 `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`；**缺** `cdb.exe` / `windbg.exe` / `umdh.exe` / `gflags.exe` / `wpa.exe` / `xperf.exe` / `PerfView.exe`；正确文件名的 `appverif.exe` 在 `C:\Windows\System32\`。

---

## 1. WinDbg / cdb 的 `!heap` 扩展

### 1.1 用途

`!heap` 是调试器扩展（Windows XP 及以后由 `Ext.dll` / `Exts.dll` 提供），用于：显示堆使用信息（segment heap 与 NT heap 两种）、在堆管理器里下/删条件断点、检测泄漏堆块、查找"包含某个地址"的堆块、显示 page heap（完整页堆）信息。

### 1.2 前置条件

- **工具**：`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe`（64 位调试器）/ `...\x86\cdb.exe`。安装 SDK 时只勾选 "Debugging Tools for Windows" 即可。
- **符号**：
  - **`ntdll.pdb` 是必需的** —— 堆的段（segment）、entry、free list、tag 等结构定义都在 `ntdll.dll` 内，没有 ntdll 符号时 `!heap` 只能给出非常有限的信息（大量字段显示为 `????????`）。
  - 被测应用自己的 `.pdb` —— 把分配栈解析到函数名。
  - 需要看导出/包装层时才需要 `kernel32.pdb` 等。
  - 官方没有"必须哪些 DLL 的 PDB"的穷举清单；上面三类是实践上的最小集。
- **被跟踪的导出函数**：官方 UMDH 示例栈中出现的是 `ntdll!RtlDebugAllocateHeap`、`ntdll!RtlAllocateHeapSlowly`、`ntdll!RtlAllocateHeap`，以及 `ntdll!RtlFreeHeap`、`ntdll!RtlSizeHeap`。
  - ❌ **`RtlVirtualAlloc` 不是 UMDH 跟踪的函数**；UMDH 只跟踪**堆**分配，不跟踪 `VirtualAlloc`（`!heap -p` 是 page heap，与之无关）。
  - 因此 `VirtualAlloc` 类泄漏必须走 ETW（第 4 节）或自研 hook。

### 1.3 命令

**在 cdb / WinDbg 交互窗口内执行：**

| 命令 | 作用 |
| --- | --- |
| `!heap` | 列出当前进程的所有堆及其类型 |
| `!heap -s` | 摘要信息（省略参数时对所有堆）；对 NT heap 也是 "summary information" |
| `!heap -stat` | **堆使用统计** |
| `!heap -stat -h <Handle>` | 只显示指定堆的统计 |
| `!heap -stat -grp A` / `-grp B` / `-grp S` `[MaxDisplay]` | 分别按 分配大小 / 块数 / 每块总大小 排序；`MaxDisplay` 限制输出行数 |
| `!heap -a` | NT heap：显示全部信息（等价 `-h -f -m`，很慢） |
| `!heap -x [-v] <Address>` | 查找包含 `<Address>` 的堆块；`-v` 会额外扫描整个进程虚拟内存空间，找出指向该块的指针 |
| `!heap -l` | 用 GC 算法检测"进程里已无任何指针引用的忙块"（泄漏堆块）；大应用可能跑几分钟 |
| `!heap -triage [Handle\|Address]` | 自动搜索堆错误；**这是唯一能校验 LFH（低碎片堆）损坏的方式** |
| `!heap -p` | **page heap** 信息（不带选项时列出所有 page heap） |
| `!heap -p -h <Handle>` | 指定 page heap 句柄的详细信息 |
| `!heap -p -a <Address>` | 找到包含该地址的 page heap 块，给出它在块内的偏移、是否已分配/已释放，并附带可用时的栈回溯 |
| `!heap -p -t[c\|s] [Traces]` | heavy heap users 的栈（**仅 Windows XP 支持**；之后的系统改用 UMDH） |
| `!heap -p -fi [Traces]` | 最近的 fault injection 栈 |
| `!heap -p -all` | 所有 page heap 的详细信息 |
| `!heap -p -?` | page heap 帮助（含堆块示意图） |
| `!heap -srch [Size] Pattern` | 在所有堆里搜索内容；`-b/-w/-d/-q` 指定 1/2/4/8 字节大小 |
| `!heap -flt s <Size>` | 只显示指定大小的堆分配 |
| `!heap -flt r <SizeMin> <SizeMax>` | 只显示该大小区间内的堆分配 |
| `!heap -b {alloc\|realloc\|free} [Tag] [Heap\|BreakAddress]` | 在堆管理器里下条件断点 |
| `!heap -B {alloc\|realloc\|free} [Heap\|BreakAddress]` | 删除上述条件断点（类型必须与 `-b` 一致） |
| `!heap -i <HeapAddress>` / `!heap -h <HeapAddress>` | 显示指定堆的信息 |
| `!heap -?` | 通用帮助 |

NT heap 专属选项（**大小写敏感**）：`-v` 校验堆、`-a` 全部信息、`-h` 非 LFH 条目、`-hl` 含 LFH 条目、`-f` free list、`-m` 段、`-t` tag、`-T` pseudo-tag、`-g` 全局 tag、`-s` 摘要、`-k`（仅 x86）显示每个 entry 的栈回溯。
校验选项（**大小写敏感**）：`-D` 关闭 validate-on-call、`-E` 开启、`-d` 关闭堆检查、`-e` 开启。

> ❌【与常见说法不符】**`!heap -p -stats` 不是有效写法。**
> `-p` 是 **page heap** 选项组，**不是**"用户态分配点跟踪"；统计要用 `!heap -stat`（或 `!heap -s`）。
> 正确：`!heap -stat`；要 page heap 详情用 `!heap -p -a <地址>`。

### 1.4 离线符号路径

```cmd
:: 只查本地符号目录（完全离线，不带任何 srv*）
set _NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win
```
```powershell
$env:_NT_SYMBOL_PATH = "C:\Symbols\App;C:\Symbols\Win"
```

官方《Symbol Path》文档给出的元素（**当前版本**）：

| 写法 | 含义 |
| --- | --- |
| `C:\Dir` | 本地目录。调试器依次查找 `C:\Dir\symbols\dll`、`C:\Dir\dll`、`C:\Dir` |
| `srv*` | 使用默认符号存储的符号服务器，**不落地缓存** |
| `srv*symbolstore` | 使用名为 `symbolstore` 的存储 |
| `srv*C:\MyServerSymbols*https://msdl.microsoft.com/download/symbols` | 从微软公共符号服务器取，并缓存到 `C:\MyServerSymbols` |
| `cache*;` | 把右侧元素的符号缓存到**默认本地缓存目录** |
| `cache*C:\MySymbols;` | 把右侧元素的符号缓存到 `C:\MySymbols` |
| `cache*;srv*https://msdl.microsoft.com/download/symbols` | 组合：在线取 + 缓存到默认目录 |
| `cache*C:\MySymbols;srv*https://msdl.microsoft.com/download/symbols` | 组合：在线取 + 缓存到指定目录 |

> ⚠️【需实测确认】**`srvCache*` 前缀在当前 Microsoft Learn 的 Symbol Path 文档中已不存在**，它只出现在很老的调试器文档里（含义≈"用符号服务器并缓存"）。当前推荐写法就是上表的 `srv*<缓存目录>*<URL>`。

完全离线（连符号服务器地址都不写）的推荐调用：

```cmd
cdb -sins -y "C:\Symbols\App;C:\Symbols\Win" -c "!heap -stat; q"
```
- `-sins`：忽略符号路径**环境变量**（不影响 `-y`）。
- `-y SymbolPath`：命令行直接指定符号路径，**优先于**环境变量。

调试器内设置：

```
.sympath C:\Symbols\App;C:\Symbols\Win
.sympath+ C:\Symbols\Extra
.symfix C:\Symbols\Cache
lmvm ntdll
```

### 1.5 列出模块导出/符号，确认符号已加载

```
x ntdll!*RtlAllocateHeap*
x ntdll!RtlAllocateHeap
x ntdll!*Heap*
x kernel32!*VirtualAlloc*
x ntdll!*start*
```

- `x`（Examine Symbols）语法：`x [Options] Module!Symbol`。`Symbol` 支持通配符，匹配**不区分大小写**，单个前导下划线 `_` 代表任意多个前导下划线；`Module` 也支持通配符。
- 常用选项：`/0` 只显示地址、`/1` 只显示名字、`/2` 地址+名字、`/t` 数据类型、`/v` 符号类型+大小、`/s <Size>` 只显示该大小的符号、`/f` 函数数据大小、`/d` 数据大小；排序：`/a` `/A` 按地址升/降、`/n` `/N` 按名字升/降、`/z` `/Z` 按大小升/降。
- `x ntdll!*` 会**强制调试器从 ntdll 重新加载符号信息**；输出太长时用 `x ntdll!*start*` 缩小范围。
- **`x` 什么都不输出 = 该模块符号没加载上**（路径没生效 / PDB 不匹配 / 被 `-sins` 忽略）。这是离线排查的第一检查点。

### 1.6 cdb 批处理模式

```cmd
:: 跑完一条命令串并退出，日志写文件
cdb -y "C:\Symbols\App;C:\Symbols\Win" ^
    -c "!heap -stat; !heap -x 0x000001F4A2C3000; .echo ===END===; q" ^
    -logo "C:\out\heap.txt" ^
    -c "C:\Windows\System32\notepad.exe"
```

```powershell
# PowerShell 版（注意引号转义）
& "C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe" `
  -y "C:\Symbols\App;C:\Symbols\Win" `
  -c "!heap -stat; !heap -x 0x000001F4A2C3000; .echo ===END===; q" `
  -logo "C:\out\heap.txt" `
  -c "C:\Windows\System32\notepad.exe"
```

官方《CDB Command-Line Options》节选（全部逐字核对）：

| 选项 | 作用 |
| --- | --- |
| `-c "command"` | 启动时执行的调试器命令串，**必须加引号**，多个命令用 `;` 分隔。命令很多时建议写脚本再用 `-c "$<script.txt"` |
| `-cf "filename"` | 启动时立即执行该脚本文件（省略路径则当前目录；文件不存在也不报错） |
| `-cfr "filename"` | 启动时以及目标每次重启时都执行该脚本 |
| **`-logo LogFile`** | 开始把信息写到日志文件。**文件已存在会被覆盖**（等价 `-log LogFile`） |
| `-loga LogFile` | 同上但写全部输出；**文件已存在会追加** |
| `-logau LogFile` / `-logou LogFile` | `-loga` / `-logo` 的 Unicode 版本 |
| `-y SymbolPath` | 命令行设置符号路径 |
| `-sins` | 忽略符号路径环境变量 |
| `-g` | 忽略初始断点 |
| `-G` | 忽略进程结束断点 |
| `-p PID` / `-pn Name` / `-z DumpFile` / `executable` | 附加 PID / 按名附加 / 打开 dump / 启动程序 |
| `-x` | 第一次异常就中断 |
| `-lines` / `-clines <lines>` | 加载行号信息 / 命令历史条数 |
| `-cf` / `-cfr` | 见上 |

规则：只有 `-remote` / `-server` / `-g` / `-G` **区分大小写**；开头的 `-` 可换成 `/`；不带参数的选项可连写（`cdb -odGg winmine`）；`-remote`/`-server` 必须第一个；`executable` 必须放最后，其后文本作为被调试程序的参数。

### 1.7 输出判读

- `!heap -stat`：`Allocated` 列是当前占用，`Free` 是空闲。
- `!heap -x <地址>` 命中时给出：块地址、所属堆句柄、块大小、entry flags（`HEAP_ENTRY_BUSY` / `HEAP_ENTRY_EXTRA_PRESENT` / `HEAP_ENTRY_FILL_PATTERN` / `HEAP_ENTRY_VIRTUAL_ALLOC`）。
- **`!heap -x` 没命中本身就是重要结论**：该地址不在堆上 → 大概率是裸 `VirtualAlloc` 或映射，必须转 `!vad` / ETW VirtualAlloc 栈。
- `!heap -l` 报出"进程内已无任何指针引用"的忙块，是泄漏的强候选。

### 1.8 限制与坑

- `!heap` 只看**用户态堆**；内核池用 `!pool`。
- `!heap -a` 等价 `-h -f -m`，在 1 GB 级进程上可能跑到分钟级。
- `!heap -l` 是可达性分析，Qt/QML 复杂引用环场景易误报/漏报。
- **不区分裸 `VirtualAlloc`** —— 必须与 ETW VirtualAlloc 栈交叉验证。
- `!heap -p ...` 要求目标进程**启动前**就开启了 page heap，运行中开不生效。
- `!heap -p -t/-tc/-ts` 仅 Windows XP 可用；现代系统用 UMDH。

---

## 2. UMDH（User-Mode Dump Heap）

### 2.1 用途

分析某进程的 Windows 堆分配：每个分配的大小、开销、指针和**分配调用栈**。两种模式：

- **模式 1**「分析运行中的进程」：捕获并分析堆分配。
- **模式 2**「分析 UMDH 日志」：比较同一进程在不同时刻的两个日志，显示增长最多的分配来源 —— **这是官方推荐的找内存泄漏的方法**。

### 2.2 前置条件

- **工具**：`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\umdh.exe`。
- **必须先为该映像开启"用户模式栈回溯数据库"**：

  ```cmd
  gflags /i MyApp.exe +ust          :: 开启
  gflags /i MyApp.exe -ust          :: 清除
  gflags /i MyApp.exe /tracedb 128   :: 调整栈回溯数据库大小（MB）
  ```

  - ❌ **没有单独的 `ust.exe` 命令行工具**。官方《Tools Included in Debugging Tools for Windows》清单只有：Breakin、DumpChk、GFlags、Kill、List、Logger、PLMDebug、TList、UMDH、USBView、USBView2，以及符号类 AgeStore、DBH、PDBCopy、SrcSrv、SymChk、SymProxy、SymSrv、SymStore。**创建用户模式栈回溯数据库的官方方式就是 `gflags /i <映像名> +ust`**（或 GFlags 图形界面 Image File 选项卡 → "Create user mode stack trace database"）。
  - 栈回溯数据库默认大小：x86 **32 MB** / x64 **64 MB**。`/tracedb` 设为 0 可回到默认。
  - 该设置**只对新启动的进程实例生效**。
- **符号**：`_NT_SYMBOL_PATH` 必须指向应用符号目录。官方示例：`set _NT_SYMBOL_PATH=c:\mysymbols;srv*c:\mycache*https://msdl.microsoft.com/download/symbols`。
  - ⚠️ **官方重要警告**：若"抓日志机"与"分析日志机"不是同一台，**分析机的符号路径必须指向与抓日志机相同 Windows 版本**的符号，**不要指向符号服务器**（否则会拉到分析机自己的版本，结果无意义）。
- **关闭 BSTR 缓存**：抓取前设 `OANOCACHE=1`，**必须在启动被测程序之前**；追踪服务则要设为系统环境变量并重启。
- **权限**：官方在 `-f` 参数下写明"若 UMDH 不是以管理员模式启动，或试图写入受保护路径，会被拒绝访问" → **建议以管理员运行**。

### 2.3 命令

**模式 1 官方语法**：

```
umdh -p:PID [-f:LogFile] [-v[:MsgFile]] | [-g] | [-h]
```

```cmd
umdh -?
umdh -p:2230 -f:dump_allocations.txt
umdh -p:2230 -f:c:\Log1.txt -v:c:\Msg1.txt
umdh -p:2230 -g -f:garbage.txt
```

```powershell
& "C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\umdh.exe" -p:2230 -f:"C:\out\log1.txt"
```

**模式 2 官方语法**：

```
umdh [-d] [-v] [-l] File1 [File2] [-h | ?]
```

```cmd
umdh dump.txt
umdh -d -v dump.txt
umdh dump1.txt dump2.txt
umdh log1.txt log2.txt > logcompare.txt
```

> ❌【与常见说法不符】官方文档中 **没有** `umdh -p <pid> -f <out.ump>` 的空格写法、**没有** `.ump` 二进制转储格式、**也没有** `-o` 选项。`-f` 产生的是**文本**日志（官方示例叫 `log1.txt`；Example 10 里叫 `notepad.dmp` 但内容仍是文本）。

参数说明：

| 参数 | 含义 |
| --- | --- |
| `-p:PID` | **必需**，要分析的进程 ID |
| `-f:LogFile` | 日志保存到文本文件；默认写 stdout（控制台）。文件已存在会被覆盖 |
| `-v[:MsgFile]` | 详细模式；详细/错误信息写 `MsgFile`（默认 stderr） |
| `-g` | 记录进程不再引用的堆块（"垃圾回收"） |
| `-h` | 显示帮助 |
| `-d` | 数字以十进制显示（默认十六进制） |
| `-l` | 日志包含文件名和行号（**是小写字母 L，不是数字 1**） |

### 2.4 输出判读

**单日志**（`umdh -v log1.txt > result.txt`）中每个栈的格式（官方示例原文）：

```
00005320 bytes in 0x14 allocations (@ 0x00000428) by: BackTrace00B53
ntdll!RtlDebugAllocateHeap+0x000000FD
ntdll!RtlAllocateHeapSlowly+0x0000005A
ntdll!RtlAllocateHeap+0x00000808
MyApp!_heap_alloc_base+0x00000069
MyApp!_heap_alloc_dbg+0x000001A2
MyApp!_nh_malloc_dbg+0x00000023
MyApp!_nh_malloc+0x00000016
MyApp!operator new+0x0000000E
MyApp!DisplayMyGraphics+0x0000001E
MyApp!main+0x0000002C
MyApp!mainCRTStartup+0x000000FC
KERNEL32!BaseProcessStart+0x0000003D
```

- 栈帧格式：`模块名!函数名+0x偏移`（**不是** `0x00007ffd... module!function (source)` —— 那是 WPA/ETL 栈的格式）。
- `BackTrace00B53` 是该调用栈的唯一 ID；`00005320 bytes in 0x14 allocations (@ 0x00000428)` = 该栈累计字节 / 分配次数 / 单次分配大小。

**两次日志比较**（`umdh log1.txt log2.txt > logcompare.txt`）输出（官方示例原文）：

```
+ 5320 ( f110 - 9df0) 3a allocs BackTrace00B53
Total increase == 5320
```

含义：`BackTrace00B53` 这个栈在两次快照之间**多分配了 5320 字节**（第二次 0xF110 − 第一次 0x9DF0）。

### 2.5 两次快照差分与"按调用栈聚合"

- **UMDH 自己不做 diff 以外的聚合**。它做的是"逐个 BackTraceID 两两相减"并按增长量降序排列 —— 这**已经就是**"按调用栈聚合"的官方形态（每个 BackTrace 就是一条调用栈）。
- 官方推荐流程（《Using UMDH to Find a User-Mode Memory Leak》）：
  1. `umdh -p:124 -f:log1.txt`（操作前）
  2. 复现问题
  3. `umdh -p:124 -f:log2.txt`（操作后）
  4. `umdh log1.txt log2.txt > logcompare.txt`
  5. 在 logcompare.txt 里找 `+ <字节数> ... <BackTraceID>`，再回 log2.txt 搜该 ID 看完整栈
- **再做一层"按模块/按函数聚合"**（把 500 个 BackTrace 归并成 20 个模块）**UMDH 不提供，必须外部脚本**：从 logcompare.txt 取 BackTraceID → 回查 log2.txt 得到栈 → 按"栈上第一个属于自己代码的帧"或模块名分组求和。UMDH 日志是纯文本，脚本化很容易（PowerShell/Python 均可）。
- **符号解析发生在"分析"阶段**：`-f` 抓下来的日志本身**没有符号**（只有模块名+偏移）；要函数名必须再跑 `umdh -v log1.txt > result.txt`。

### 2.6 限制与坑

- **UMDH 只管堆，不管 `VirtualAlloc`**。1 GB 若来自裸 `VirtualAlloc`（Qt RHI / D3D / 自定义分配器），UMDH 可能给不出任何东西 —— 必须与 ETW VirtualAlloc 栈交叉验证。
- 开 `+ust` 后**性能开销明显**（每次堆分配都抓栈），且栈回溯数据库有大小上限（默认 x64 64 MB），超限会丢数据。
- `OANOCACHE=1` 会改变被测程序的 BSTR 行为，影响性能测量。
- 必须**重启被测进程**才能让 `+ust` 生效。
- 分析机不能指向符号服务器（见 2.2）。
- ⚠️【需实测确认】官方未直接写"64 位目标必须用 64 位 umdh"，但依据官方《Choosing the 32-bit or 64-bit debugging tools》的通用原则（调试器与被调试程序同架构），**实践中应使用与目标同架构的 umdh.exe**（`Debuggers\x64\umdh.exe` 对 64 位目标，`Debuggers\x86\umdh.exe` 对 32 位目标）。

---

## 3. gflags 与 PageHeap

### 3.1 用途

GFlags（Global Flags Editor）是注册表级调试开关编辑器，也是 **PageHeap（`pageheap.exe` 的功能已并入 GFlags）** 的入口：开关 page heap 验证、创建用户模式栈回溯数据库（`+ust`）、设置系统级/内核级全局标志、Special Pool、对象引用跟踪。

### 3.2 前置条件

- **工具**：`C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe`（安装 Debugging Tools for Windows 时 64 位版默认安装）。
- **权限**：官方写明 "To use most GFlags features, such as setting flags in the registry or in kernel mode, or enabling page heap verification, you must be a member of the **Administrators** group" → **需要管理员**。
- ⚠️ 官方警告："Incorrect use of the GFlags tool can degrade system performance or prevent Windows from starting."
- 不带任何参数运行 `gflags` 会打开图形界面。

### 3.3 命令

官方《GFlags Commands》完整语法：

```
gflags /r [{+ | -}Flag [{+ | -}Flag...]]
gflags /k [{+ | -}Flag [{+ | -}Flag...]]
gflags /i ImageFile [{+ | -}Flag [{+ | -}Flag...}]
gflags /i ImageFile /tracedb SizeInMB
gflags {/r | /k} {+ | -}spp {PoolTag | 0xSize}
gflags {/ro | /ko} [/p] [/i ImageFile | /t PoolTag;[PoolTag...]]
gflags {/ro | /ko} /d
gflags /p /enable ImageFile  [ /full [/backwards] | /random Probability | /size SizeStart SizeEnd | /address AddressStart AddressEnd | /dlls DLL [DLL...] ]
     [/debug ["DebuggerCommand"] | /kdebug] [/unaligned] [/notraces] [/fault Rate [TimeOut]] [/leaks] [/protect] [/no_sync] [/no_lock_checks]
gflags /p [/disable ImageFile] [/?]
gflags /?
```

| 参数 | 含义 |
| --- | --- |
| `/r` | 系统级（注册表）标志。**需重启 Windows 生效**，一直保留到被改掉。不带参数时显示当前系统级标志 |
| `/k` | 本次会话的内核标志。**立即生效**，关机后丢失；影响此命令完成后新启动的进程 |
| `/i ImageFile` | **映像文件级**标志（按 exe/dll 名）。存注册表，对该映像的**所有新实例**生效，进程重启后仍保留。不带参数时显示该映像当前标志 |
| `/tracedb SizeInMB` | 用户模式栈回溯数据库最大大小（MB，十进制整数）。必须先 `+ust`。默认值是最小值 8 MB；**无上限**；设 0 恢复默认 |
| `/p` | **page heap 验证**选项组。不带参数时 `gflags /p` 列出所有已开启 page heap 的映像 |

> ❌【与常见说法不符】**`/p` 与 `/i` 不是"进程内 vs 映像"的关系**，而是两个不同维度的开关：
> `/i <映像名>` = 设置该映像的**标志位**（`+hpa` / `+ust` 等）；
> `/p` = **page heap 验证**这一组选项的入口（`/enable` / `/disable` / `/full` / `/debug` 等）。
> 因此 **`gflags /p <exe> +hpa` 不是有效语法**（`/p` 后必须跟 `/enable` 或 `/disable`）。

**PageHeap 开关（官方原文）：**

```cmd
:: 标准 page heap（所有进程）
gflags /r +hpa
gflags /k +hpa

:: 标准 page heap（单个进程）
gflags /p /enable myapp.exe

:: 完整页堆 Full page heap（单个进程）—— 三种等价写法
gflags /p /enable myapp.exe /full
gflags /i myapp.exe +hpa
gflags /i myapp.exe +02000000

:: 关闭（三种等价写法）
gflags /p /disable myapp.exe
gflags /i myapp.exe -hpa
gflags /i myapp.exe -02000000
```

**验证是否生效：**

```cmd
gflags /p
```

官方示例输出中，`traces` 表示**标准** page heap 已开启，`full traces` 表示**完整** page heap 已开启。

**额外子参数**（来自 `/p /enable` 的完整语法）：`/full [/backwards]`、`/random Probability`、`/size SizeStart SizeEnd`、`/address AddressStart AddressEnd`、`/dlls DLL [DLL...]`、`/debug ["DebuggerCommand"]`、`/kdebug`、`/unaligned`、`/notraces`、`/fault Rate [TimeOut]`、`/leaks`、`/protect`、`/no_sync`、`/no_lock_checks`。

### 3.4 关闭 PageHeap 的正确做法

- 官方明确的三种关闭写法（见上），其中 **`gflags /p /disable <exe>` 最彻底**。
- 官方注释（Example 11 原文）："When using the **/debug** or **/kdebug** parameters, use the **/p /disable** parameters to turn off the page heap verification (not the **/i -hpa** parameters). The **/p /disable** parameters disable page heap verification and **delete registry entries that the debugger reads**."
  → **不要手工去删注册表值**：`/p /disable` 不只是清标志位，还会**删除调试器读取的注册表条目**；手工删除不完成这一步，会留下不一致的残留状态。
- 官方同时说明：PageHeap **必须在映像启动前**开启才生效；运行中开启不生效；**运行中关闭也要等进程重启**才真正停止；**重启系统不能用来关闭它**（只能重新初始化）。
- 官方对 `/p /disable` 的定义："This command is equivalent to turning off the Enable page heap (hpa) flag for a process (`gflags /i ImageFile -hpa`). You can use the commands interchangeably."

### 3.5 PageHeap 违规写在哪里？

- **在调试器下**：PageHeap 违规会**中断到调试器**。官方 Example 12 实测输出：

  ```
  ===========================================================
  VERIFIER STOP 00000008: pid 0xAA0: corrupted suffix pattern
  00C81000 : Heap handle
  00D81EB0 : Heap block
  00000100 : Block size
  # 00000000 :
  ===========================================================
  Break instruction exception - code 80000003 (first chance)
  ...
  ntdll!DbgBreakPoint:
  ```

  之后用 `kb` 看栈即可定位写入者。
- **不在调试器下**：
  - **标准（Light）page heap**：在**释放时**才发现尾部填充模式被破坏 → 通常表现为 free 时崩溃/被终止；
  - **完整（Full）page heap**：越界写立刻触碰尾部不可访问页 → 立即访问冲突。
  - 两种情况在没有调试器时都会以**应用崩溃**形式落到 **Windows 事件日志 → 应用程序（Application）**（"Application Error" / Windows Error Reporting 条目）。
  - ⚠️【需实测确认】**具体事件 ID 与是否一定写 Application 日志，本机未实测**；官方示例只覆盖"调试器下中断"这一条路径。
- 应用自身会在控制台/stderr 打印一行启用信息（官方 Example 12）：

  ```
  pheap-buggy.exe: page heap enabled with flags (traces )
  ```

  （`traces` = 标准，`full traces` = 完整）
- 另一条独立记录路径：**Application Verifier 日志**（`%USERPROFILE%\AppVerifierLogs`），见第 6 节。

### 3.6 `+ust` 与 PageHeap 能否共存

- 官方没有任何"互斥"说明：两者只是**不同的 GFlags 标志位**（`ust` 与 `hpa`），写进同一个映像的 IFEO 注册表项，**互不冲突**。
- ⚠️【需实测确认】但**同时开启会叠加开销**：page heap 让每次分配多占内存（Full 模式多占一整页），`ust` 让每次分配都抓一次栈。用于 1 GB 级排查时**建议分两次跑**（先 `+ust` 找"谁在分配"，再 `+hpa` 找"谁写坏了"），而不是同时开。
- PageHeap 只作用于 **Windows 堆（ntdll heap）**，对 `VirtualAlloc` 裸分配无效。

### 3.7 限制与坑

- 全部需要**管理员**。
- `gflags /r +hpa` **全系统**生效，用完立刻 `gflags /r -hpa` 关掉（官方警告 Full page heap "can cause system memory shortages"）。
- `gflags /k` 只对**此命令之后新启动的进程**生效。
- `gflags /i` 只对**新实例**生效，必须重启被测程序。
- `+ust` 会让进程变慢并可能改变时序。

---

## 4. WPR（Windows Performance Recorder）与 WPA

### 4.1 用途

WPR 基于 ETW 采集系统/应用事件，WPA 图形化分析。内存排查相关 profile 提供 **VirtualAlloc 调用的调用栈**、堆分配统计、驻留集引用追踪。

### 4.2 前置条件

- **WPR.exe 随 Windows 8.1+ 自带**（本机 `C:\Windows\System32\wpr.exe` ✅）。
- **WPA（Windows Performance Analyzer）需单独安装**：随 Windows ADK 分发，路径 `C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\`（`WPRUI.exe` 同在此目录）。
- 采集需要**管理员**；纯分析不需要。
- 栈要解析成函数名，需要被测程序的 PDB 与系统符号。

### 4.3 内置 profile 名称（✅ 本机 `wpr -profiles` 实测，版本 `10.0.26100 (CoreSystem)`）

| Profile 名 | 官方描述 |
| --- | --- |
| `GeneralProfile` | First level triage（默认 profile） |
| `CPU` | CPU usage |
| `DiskIO` / `FileIO` / `Registry` / `Network` | 各类 I/O |
| **`Heap`** | **Heap usage（堆使用）** |
| `Pool` | Pool usage（内核池） |
| **`VirtualAllocation`** | **VirtualAlloc usage（VirtualAlloc 使用）← 抓 VirtualAlloc 调用栈用这个** |
| `Audio` / `Video` / `Power` | 音视频 / 电源 |
| `InternetExplorer` / `EdgeBrowser` | 浏览器 |
| `Minifilter` | Minifilter I/O activity |
| `GPU` | GPU activity |
| `Handle` | Handle usage（句柄使用） |
| `XAMLActivity` / `HTMLActivity` / `DesktopComposition` | — |
| `XAMLAppResponsiveness` / `HTMLResponsiveness` | 响应性 |
| `ReferenceSet` | Reference Set analysis（驻留集引用追踪） |
| **`ResidentSet`** | **Resident Set analysis（驻留集分析）** |
| `XAMLHTMLAppMemoryAnalysis` | — |
| `UTC` | UTC Scenarios |
| `DotNET` | .NET Activity |
| `WdfTraceLoggingProvider` | WDF Driver Activity |
| **`HeapSnapshot`** | **Heap snapshot（堆快照）** |
| `NeuralProcessing` / `Thermal` | — |
| `SPGO_Sampled` / `SPGO_LBR` | — |

> ❌【与常见说法不符】**没有名为 `Memory` 的内置 profile**。内存相关的是 `Heap` / `VirtualAllocation` / `HeapSnapshot` / `ResidentSet` / `ReferenceSet` / `Pool`。
> ✅ 实测：`wpr -start Heap -filemode` 与 `wpr -start GeneralProfile -filemode` 在**非管理员**会话下分别报 `0x80070005 Access is denied` / `0xc5585011 Failed to enable the policy to profile system performance` → **采集必须提权**。

### 4.4 命令

官方语法：

```
wpr -start <profile> [-start <profilen>]... [-filemode] [-recordtempto <temp folder path>] [-onoffscenario <type>] [-onoffresultspath <path>] [-onoffproblemdescription <desc>] [-numiterations <n>]
wpr -stop <file> <problem description> -[skipPdbGen] [-force] [-compress]
wpr -merge <trace files ...> <merged file> -[skipPdbGen] [-compress] [-supresspii] [-mergeonly] [-injectonly]
wpr -status [profiles] [collectors [-details]]
wpr -cancel
wpr -providers
wpr -exportprofile <profile1>+<profile2>+...+<profilen> <ExportedFileName.wprp> [-filemode]
wpr -profiles [<path>]
wpr -help [start | stop | status | profiles | providers | tracing | boottrace | heap | hardwarecounter | advanced]
```

实操：

```cmd
:: 抓 VirtualAlloc 调用栈（文件模式）
wpr -start VirtualAllocation -filemode

:: 复现问题后停止保存
wpr -stop C:\out\valloc.etl "1GB commit leak repro" -compress

:: 合并多个 ETL
wpr -merge C:\out\valloc1.etl C:\out\valloc2.etl C:\out\valloc_merged.etl -compress

:: 查看状态 / 放弃本次录制
wpr -status
wpr -cancel

:: 导出内置 profile 为 .wprp 以便改造
wpr -exportprofile VirtualAllocation C:\out\VirtualAllocation.wprp -filemode
```

官方示例：`wpr -start CPU`（内存模式 verbose）、`wpr -start CPU.light -filemode`、`wpr -start filename.wprp!ProfileName.Verbose`、`wpr -exportprofile GeneralProfile d:\profiles\GeneralProfileVerboseFile.wprp -filemode`。

profile 命名规则：`<profile name>.{light|verbose}`；不带则用 verbose（profile 只有 light 时用 light）。一条命令最多 64 个 profile。引用自定义 profile 写成 `<filename.wprp>!<profile name>.{light|verbose}`。

### 4.5 自定义 .wprp（最小可用示例）

**本机实测导出** `wpr -exportprofile VirtualAllocation ... -filemode` 得到的**真实 XML**（已剔除与内存无关的 EventProvider）：

```xml
<WindowsPerformanceRecorder Version="1.0">
  <Profiles>
    <SystemCollector Id="WPR_initiated_WprApp_WPR_System_Collector" Name="WPR_initiated_WprApp_WPR System Collector">
      <BufferSize Value="1024" />
      <Buffers Value="1603" />
    </SystemCollector>
    <SystemProvider Id="WPR_initiated_WprApp_WPR_System_Collector_Provider">
      <Keywords>
        <Keyword Value="CpuConfig" />
        <Keyword Value="IdealProcessor" />
        <Keyword Value="Loader" />
        <Keyword Value="MemoryInfo" />
        <Keyword Value="MemoryInfoWS" />
        <Keyword Value="ProcessThread" />
        <Keyword Value="ThreadPriority" />
        <Keyword Value="VirtualAllocation" />
      </Keywords>
      <Stacks>
        <Stack Value="VirtualAllocation" />
        <Stack Value="ProcessCreate" />
        <Stack Value="ThreadCreate" />
        <Stack Value="ThreadDCEnd" />
        <Stack Value="CSwitch" />
      </Stacks>
    </SystemProvider>
    <Profile Id="VirtualAllocation.Verbose.Memory" Name="VirtualAllocation"
             Description="RunningProfile:VirtualAllocation.Verbose.Memory"
             LoggingMode="Memory" DetailLevel="Verbose">
      <ProblemCategories>
        <ProblemCategory Value="Resource Analysis" />
      </ProblemCategories>
      <Collectors>
        <SystemCollectorId Value="WPR_initiated_WprApp_WPR_System_Collector">
          <SystemProviderId Value="WPR_initiated_WprApp_WPR_System_Collector_Provider" />
        </SystemCollectorId>
      </Collectors>
    </Profile>
  </Profiles>
</WindowsPerformanceRecorder>
```

**自己写一个最小 profile（VirtualAlloc/VirtualFree 调用栈 + 进程元数据）：**

```xml
<?xml version="1.0" encoding="utf-8"?>
<WindowsPerformanceRecorder Version="1.0">
  <Profiles>
    <SystemCollector Id="MyKernelCollector" Name="MyKernelCollector">
      <BufferSize Value="1024" />
      <Buffers Value="200" />
    </SystemCollector>

    <SystemProvider Id="MyKernelProvider">
      <Keywords>
        <!-- 关键：内核 provider 的 VirtualAlloc 关键字 -->
        <Keyword Value="VirtualAllocation" />
        <!-- 进程/线程元数据，让 WPA 能按 Process 聚合 -->
        <Keyword Value="ProcessThread" />
        <Keyword Value="Loader" />
      </Keywords>
      <Stacks>
        <!-- 关键：对 VirtualAlloc 事件抓调用栈 -->
        <Stack Value="VirtualAllocation" />
        <Stack Value="ProcessCreate" />
        <Stack Value="ThreadCreate" />
      </Stacks>
    </SystemProvider>

    <Profile Id="MyVAlloc.Verbose.File" Name="MyVAlloc"
             Description="VirtualAlloc stacks"
             LoggingMode="File" DetailLevel="Verbose">
      <Collectors>
        <SystemCollectorId Value="MyKernelCollector">
          <SystemProviderId Value="MyKernelProvider" />
        </SystemCollectorId>
      </Collectors>
    </Profile>
  </Profiles>
</WindowsPerformanceRecorder>
```

启动：

```cmd
wpr -start C:\out\MyVAlloc.wprp!MyVAlloc.Verbose.File -filemode
wpr -stop C:\out\myvalloc.etl "pid 1234 valloc stacks"
```

> ⚠️【需实测确认】`SystemProviderId` 上带 `ProcessId` 属性的**进程过滤**写法未在官方《Recording Profile XML Reference》正文中逐字核对（本机无法起内核会话验证）。
> **更稳妥的替代**：采全系统，在 WPA 的 `Memory > VirtualAlloc Commit LifeTimes` 图里按 **Process** 列过滤（官方《Troubleshoot processes and threads by using WPR and WPA》明确给出该用法）。

### 4.6 ETW 里 "VirtualAlloc 调用栈" 对应的 provider / keyword

- **内核（classic）provider**：**`VirtualAllocation` 关键字**（跑在 `Windows Kernel Logger` 系统会话上）+ `<Stack Value="VirtualAllocation" />` 指定抓栈。这就是上面 WPRP 里的写法。
- 容易混淆的相关关键字：
  - `MemoryInfo` / `MemoryInfoWS` —— 内存 / 工作集快照信息；
  - `ReferenceSet` —— 驻留集引用追踪；
  - `HeapSnapshot` —— 堆快照机制，**没有对应的内核关键字**，需要独立捕获流程（对应 profile `HeapSnapshot`）。
- **manifest provider**：`Microsoft-Windows-Kernel-Memory` —— 按 GUID 启用的用户态 provider，发的是**周期性内存信息 / 工作集快照**，**不是**逐次分配事件，**不能替代** VirtualAlloc 栈。⚠️【需实测确认】精确事件语义建议以 `wpr -providers` 输出为准。
- ⚠️【需实测确认 / 二手来源】有技术博客指出：`Profile`、`ReferenceSet` 等经典关键字**只在 NT Kernel Logger 会话上生效**，在自定义名字的会话上启用会"静默无事件"。该说法来自第三方博客（etducky.com），**非 Microsoft 官方文档**，本机未实测。若栈为空，这是首要怀疑点 → 改用 `wpr -start VirtualAllocation -filemode`（走官方 profile，走内核会话）。

### 4.7 没有 WPA 时的离线替代

**`tracerpt.exe`**（系统自带 `C:\Windows\System32\tracerpt.exe` ✅）—— 官方《tracerpt》命令参考，语法：

```
tracerpt <[-l] <value [value [...]]>|-rt <session_name [session_name [...]]>> [options]
```

| 参数 | 含义 |
| --- | --- |
| `-l <value...>` | 要处理的 ETL 文件列表 |
| `-rt <session_name...>` | 实时 ETW 会话 |
| `-of <CSV \| EVTX \| XML>` | dump 文件格式，默认 **XML** |
| `-o [filename]` | 文本输出文件，默认 `dumpfile.xml` |
| `-report [filename]` | 文本输出报告文件，默认 `workload.xml` |
| `-summary [filename]` | 摘要报告文本文件，默认 `summary.txt` |
| `-df <filename>` | 生成微软特有的计数/报告 schema 文件 |
| `-int <filename>` | 把解释后的事件结构 dump 到文件 |
| `-lr` | 放宽限制，对不匹配 schema 的事件尽力解析 |
| `-y` | 所有提问自动回答 Yes（**批处理必加**） |
| `-tmf <filename>` / `-tp <value>` | 指定 / 搜索 Trace Message Format 文件 |
| `-i <value>` / `-pdb <value>` | 提供程序映像路径 / 符号服务器路径（多个用 `;` 分隔） |
| `-gmt` | WPP 载荷时间戳转 GMT |
| `-rl <1..5>` | System Report Level，默认 1 |
| `-rts` | 报告头里加原始时间戳（只能与 `-o` 同用） |
| `-export [filename]` | 导出事件 schema，默认 `schema.man` |
| `-config <filename>` | 加载配置文件 |
| `-?` | 帮助 |

官方示例：

```cmd
tracerpt logfile1.etl logfile2.etl -o logdump.xml -of XML
tracerpt logfile.etl -o logdmp.xml -of XML -lr -summary logdmp.txt -report logrpt.xml
tracerpt logfile.etl logfile2.etl -o -report
tracerpt logfile.etl counterfile.blg -report logrpt.xml -df schema.xml
tracerpt -rt NT Kernel Logger -o logfile.csv -of CSV
```

本项目推荐（ETL → CSV，便于外部脚本聚合）：

```cmd
tracerpt C:\out\valloc.etl -o C:\out\valloc.csv -of CSV -y -lr
```

⚠️ 局限：CSV 是**逐事件平铺表**，**没有"按调用栈聚合"**；调用栈在 CSV 里通常以不可读的 ID/地址形式出现。**要做栈聚合，仍然需要 WPA 或 PerfView。**

**`tracelog.exe` / `tracefmt.exe`**（本机 ✅ 存在于 `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`）：

- 官方《Event Tracing Tools》的定位：**Tracelog —— 控制 ETW 会话**；**Tracefmt —— 把追踪日志里的信息格式化成人类可读形式**（主要供 WPP 使用）；**Tracepdb —— 生成 Tracefmt 用的 .tmf 文件**；**Tracerpt —— 处理 ETL / 实时事件并生成分析报告与 CSV**。
- ⚠️【需实测确认】微软 Learn **没有** tracelog / tracefmt 的独立命令参考页。下面语法来自《Sync Framework 组件跟踪》一篇 Learn 文章（`previous-versions` 归档）与 ETW 工具总览，**未在本机实测**：

```cmd
:: 启动 ETW 会话并写 ETL
tracelog.exe -start "Sync" -paged -b 32 -max 100 -cir 20 -ls -f %TEMP%\SyncFramework.etl

:: 给某个 provider 打开跟踪
tracelog.exe -enable "Sync" -guid {5978339c-8ab2-467e-bb85-8832659d5ed0} -flags 0xffff -level 4

:: 刷新 / 停止
tracelog.exe -flush "Sync"
tracelog.exe -stop "Sync"

:: 用 .tmf 把 ETL 格式化成文本
tracefmt.exe %TEMP%\SyncFramework.etl -p %TEMP%\TMF -o %TEMP%\SyncFrameworkTrace.txt
```

- 结论：离线替代优先级 = **`tracerpt`**（有正式命令参考）> **`tracefmt`**（需 .tmf，只对 WPP 型事件友好）> **`tracelog`**（建会话）。

**WPA 侧的官方用法**（《Troubleshoot processes and threads by using WPR and WPA》）：

| 场景 | WPR profile | WPA 图与参数 |
| --- | --- | --- |
| **Virtual allocation leak** | **VirtualAlloc usage** | **Memory > VirtualAlloc Commit LifeTimes**；Keys: **Type**, **Process**, **Stack**；Data: **Count (Sort by)**, **Impacting Size (MB)** |
| Pool leak | Pool usage | Memory > Pool；Keys: Type, Paged, Pool Tag, Stack；Data: Count (Sum), Impacting Size (MB) |
| Handle leak | Handle usage | Memory > Handles |
| High CPU usage | GeneralProfile / CPU | Computation > CPU Usage (Sampled) |

→ **"VirtualAlloc 调用栈 + 进程过滤"在 WPA 里的确切操作**：`Memory > VirtualAlloc Commit LifeTimes` 表，把 **Stack** 拉进 Keys，按 **Process** 过滤。

### 4.8 限制与坑

- 采集需要管理员（实测非管理员失败：`0x80070005` / `0xc5585011`）。
- **文件模式会把磁盘写满**（官方："the data is recorded to an unbounded file, which can grow in size until it fills the disk"）→ 先确认磁盘余量，用 `-recordtempto` 换盘。
- ETL 体积大；`-compress` 只能在 stop/merge 时用。
- `wpr -stop` 后的 merge 阶段会生成 PDB，可能很慢 → `-skipPdbGen`。
- WPA 才有栈聚合；`tracerpt` 只给平铺事件。
- ⚠️ WPA 的 "Issues" 窗口只对 Assessment Platform 录制有效。

---

## 5. PerfView

### 5.1 用途

Microsoft 开源的 .NET + 原生性能分析工具（单文件 EXE，基于 ETW）。可采集 CPU 采样、GC 堆、**内存分配调用栈**、阻塞时间，并离线分析 ETL。

### 5.2 前置条件

- `PerfView.exe` 单文件、免安装（https://github.com/microsoft/perfview 的 Releases）。
- 官方站点 perfview.net 原文："PerfView works without administrator privileges for **analyzing existing trace files**, but it **requires administrator rights to collect new ETW traces**." → **采集要管理员，分析已有 ETL 不要**。
- 符号：PerfView 内置符号下载（走 msdl 公共符号服务器）；离线需关闭（见 5.5）。

### 5.3 命令

✅【本机已实测，2026-12-06 —— 已安装 PerfView.exe（23,360,352 字节），采集跑通】
下列开关依据官方源码 `src/PerfView/CommandLineArgs.cs` / `CommandProcessor.cs` / `App.cs` 的字段、语义与其中出现过的字面量 `"/noGui"`、`"/logFile"`；**PerfView 的完整帮助以 `PerfView.exe /?` 为准**。

| 开关（源码字段） | 语义 |
| --- | --- |
| `/MaxCollectSec:<n>` | 采集最多 n 秒后自动停止 |
| `/NoGui` | 无 GUI 模式（源码字面量 `"/noGui"`） |
| `/LogFile:<path>` | 日志文本文件路径（源码字面量 `"/logFile"`） |
| `/DataFile:<path>` | **ETL 输出文件**（默认 `PerfViewData.etl`） |
| `/OSHeapProcess:<pid>` | 采集指定 PID 的**原生（OS）堆分配** |
| `/OSHeapExe:<exe>` | 采集指定 EXE 的原生堆分配 |
| `/OSHeapMaxMB:<n>` | 原生堆采集的内存上限 |
| `/DotNetAlloc` / `/DotNetAllocSampled` | 采集 .NET 分配栈（后者为采样版） |
| `/KernelEvents:<list>` | 指定内核关键字 |
| `/Providers:<list>` | 指定 ETW provider |
| `/CpuCounters:<list>` / `/CpuSampleMSec:<n>` | CPU 性能计数器 / 采样间隔 |
| `/Merge` / `/Zip` | 合并 / 压缩 |
| `/NoView` | 采完不打开 GUI |
| `/RundownTimeout:<n>` / `/MaxEventCount:<n>` / `/KeepAllEvents` | rundown 超时 / 事件数上限 / 保留全部事件 |
| `/FocusProcess:<name>` | 只关注某进程 |
| `/Wpr` | 走 WPR 采集路径 |
| `/SafeMode` / `/AcceptEULA` / `/TrustPdbs` | 安全模式 / 接受 EULA / 信任 PDB |
| `/DumpData` / `/SaveETL` | 数据导出相关 |
| `/Message:<text>` | 给事件打标记 |
| `/CollectMultiple` | 多次采集，文件名递增 |

**关键源码事实（✅ 已核对 microsoft/perfview `main` 分支源码）**，`src/PerfView/CommandProcessor.cs`：

```csharp
// If these are on, turn on Virtual Allocs as well.
if (parsedArgs.OSHeapProcess != 0 || parsedArgs.OSHeapExe != null ||
    parsedArgs.DotNetAlloc || parsedArgs.DotNetAllocSampled) {
    parsedArgs.KernelEvents |= KernelTraceEventParser.Keywords.VirtualAlloc;
}
```

→ **要抓 VirtualAlloc 调用栈，PerfView 会自动打开内核 `VirtualAlloc` 关键字**；触发条件是 `OSHeapProcess` / `OSHeapExe` / `DotNetAlloc` / `DotNetAllocSampled`。

> ❌【与常见说法不符】**在当前 PerfView 源码（`CommandLineArgs.cs` / `CommandProcessor.cs` / `App.cs`）中检索不到 `HeapCollect`、`OpenEtl`、`SaveAs`、`NoDownloadSymbols`、`CollectEvents` 这几个字符串。**
> - `/HeapCollect` 很可能已被 `/OSHeapProcess` / `/OSHeapExe` 取代；
> - `/OpenEtl` / `/SaveAs` 在当前源码里也不存在 —— 开 ETL 的入口可能是**直接给 .etl 路径作为参数**（GUI 打开），导出 CSV 走 GUI 的 Export 或 `PerfView /SaveAs:...`（⚠️【需实测确认】）。
>
> 因此**本节所有 PerfView 命令行均标注为"未在本机实测"**。落地前请先在目标机器执行：
>
> ```cmd
> "C:\Tools\PerfView.exe" /?
> ```

### 5.4 离线分析 ETL → 导出"按分配调用栈聚合"的表

- **结论：PerfView 能做**（内置堆/分配事件的栈聚合表，可导出 CSV），但**具体命令行开关名未核实**（见上）。
- GUI 等价路径（可靠）：PerfView 打开 ETL → Memory 视图 → "Heap Allocations" / "GC Allocs" 表 → 右键 Export to CSV / Save As Text File。
- ⚠️【未核实】命令行一键导出（`/OpenEtl:` + `/SaveAs:`）的具体拼写。

#### ⚠️【本机实测纠正】启动被测程序必须用 `run` 子命令，不能用 `collect <exe> <args>`

PerfView 的参数解析器（源码 `src/PerfView/Utilities/commandLine.cs` → `ParseWordsIntoQualifiers`）
把**以 `-` 或 `/` 开头的参数一律当成 PerfView 自己的 qualifier**。因此：

```cmd
:: ❌ 失败: 参数被当成 qualifier
"C:\Tools\PerfView.exe" /LogFile:c.log /AcceptEula /MaxCollectSec:30 collect app.exe --leak-mode image
::   Error: Unexpected qualifier: --leak-mode.

:: ✅ 正确: qualifier 全放前面, 用 run 启动程序, run 之后的参数原样传给程序
"C:\Tools\PerfView.exe" /LogFile:c.log /AcceptEula /MaxCollectSec:30 /KernelEvents:VirtualAlloc run app.exe --leak-mode image
```

依据源码 `src/PerfView/CommandLineArgs.cs` → `SetupCommandLine()`：

```csharp
parser.ParameterSetsWhereQualifiersMustBeFirst = new string[] { "run", "UserCommand" };
parser.NoDashOnParameterSets = true;
```

→ 解析器遇到 `run` 之后**不再**把后面的参数按 qualifier 解析。

### 5.4.1 【本机实测纠正】另外两个必踩的坑

| 坑 | 现象 | 正解 |
|---|---|---|
| **PerfView.exe 是 GUI 子系统程序** | PowerShell 里 `& PerfView.exe ...` **立刻返回**，`$LASTEXITCODE` 为空，脚本在采集还没结束时就去找 ETL，永远找不到 | 用 `Start-Process -Wait -PassThru` |
| **合并后的 ETL 不写到 `/LogFile:` 指定的路径** | `/LogFile:` 收的是**文本日志**；ETL 写在**当前工作目录**下，文件名固定 `PerfViewData.etl.zip` | 设 `-WorkingDirectory <输出目录>` |

实测日志证据（`/LogFile:` 是日志，ETL 落在工作目录）：

```text
[Kernel Log: D:\test\Shining_QT\results\smoke_perfview2\PerfViewData.kernel.etl]
[User mode Log: D:\test\Shining_QT\results\smoke_perfview2\PerfViewData.etl]
...
Merge output file D:\test\Shining_QT\results\smoke_perfview2\PerfViewData.etl
[Zipping ETL file D:\test\Shining_QT\results\smoke_perfview2\PerfViewData.etl]
[Writing 0 PDBS to Zip file]
ZIP output file D:\test\Shining_QT\results\smoke_perfview2\PerfViewData.etl.zip
```

### 5.4.2 【本机实测】PerfView 会自动提权

非管理员会话下 PerfView 自己在日志里写：

```text
Need Elevation, but this process is not Elevated, Relaunching process as Elevated
[EXECUTING: PerfView /RestartingToElevelate:run /BufferSizeMB:256 /StackCompression /MaxCollectSec:8 /KernelEvents:VirtualAlloc /NoGui ...]
```

→ 采集内核事件（VirtualAlloc）本质上需要管理员，但**提权由 PerfView 自己完成**，
脚本只要能弹 UAC 并被确认即可，不必自己先提权。

### 5.4.3 【本机实测】tracerpt / tracefmt 解不开现代内核内存事件

把 PerfView 产出的 ETL（12,779,973 字节，398,416 条事件）转成 CSV 后：

- 事件名里**没有** `MemAlloc` / `MemFree`（经典 "Windows Kernel" provider 的
  `MemAlloc`(opcode 0x10) / `MemFree`(opcode 0x11) 在现代 Windows 上不再产生）；
- 现代内存事件（`Microsoft-Windows-Kernel-Memory`，GUID `{a669021c-c450-4609-a035-5af59af4df18}`）
  的 **User Data 只剩 `DataSize=N`**，字段与栈都解不开；
- `VirtualAlloc` 这个字符串只出现在 `PageFault` 事件的 `Type` 列里
  （软缺页，10,032 条 PageFault / 8,185 条 StackWalk）。

→ **结论：`tracerpt` / `tracefmt` 只能做"事件平铺", 做不了"按调用栈聚合"。**
要还原栈必须用 **PerfView GUI**、**WPA**，或自己用 `Microsoft.Diagnostics.Tracing.TraceEvent`
（⚠️ 该库在 .NET Framework 上依赖 `System.Memory` / `System.Text.Json`，需 .NET 6+ 或补齐依赖）。

### 5.5 符号

- PerfView 默认会下载符号（走 msdl 公共符号服务器）。
- 离线机器上必须禁用联网取符号：官方开关名 **`/NoDownloadSymbols`** ⚠️【未核实】（未在当前源码中检索到该字符串；可能属于 TraceEvent 库侧开关或已改名）。
- 离线替代：把符号放到 PerfView 已知位置，或用 `ConfigData.xml` 指定本地符号目录。

### 5.6 限制与坑

- 采集需要管理员。
- PerfView 的原生堆（`OSHeap*`）是**按 PID / EXE** 采集，不是全系统；多进程架构要分别采。
- .NET 采集依赖 EventPipe / CLR ETW；对**原生 C++（Qt）程序只能拿到 VirtualAlloc 级别的栈**，拿不到 `operator new` 的分配点 —— 这正是本项目需要 UMDH / 自研 hook 的原因。
- 版本差异大：**以本机 `PerfView.exe /?` 为准**。

---

## 6. Application Verifier 与 "PMM"

### 6.1 用途

AppVerifier 是**非托管（原生）代码**的运行时验证工具，能发现普通测试难以发现的细微编程错误、安全问题和权限问题。它监控对象、注册表、文件系统、Win32 API（堆、句柄、锁）的使用。

### 6.2 前置条件

- **工具**：官方名称 **`AppVerif.exe`**（官方页面写的是 `AppVerif.exe`，**不是** `appverifier.exe`）。本机 `C:\Windows\System32\appverif.exe` ✅（既有方案文档附录 A5 已记录该文件名）。
- 官方页面说明："Application Verifier is included in the Windows Software Development Kit (SDK). To install Application Verifier, select the checkbox for the tool during installation of the SDK."
- **权限**：官方写明 "The current user must be a member of the **Administrators** group on the computer." → **需要管理员**。本机非管理员实测 `appverif.exe /?` 启动即报 "The requested operation requires elevation" ✅（既有方案文档 A7）。
- **不能对运行中的进程启用**："Application Verifier cannot be enabled for a running process." → 必须先配置再启动程序；设置**一直保留直到显式删除**。
- 官方：不支持 ARM64EC。
- 建议在调试器下运行（出错时中断到调试器）。

### 6.3 命令

官方《Application Verifier — Testing Applications》给出的完整命令行：

```
appverif /verify TARGET [/faults [PROBABILITY [TIMEOUT [DLL …]]]]
appverif /verify notepad
appverif -enable LAYER … -for TARGET ... [-with [LAYER].PROPERTY=[VALUE] …]
appverif -disable LAYER ... -for TARGET ...
appverif -query LAYER ... -for TARGET ...
appverif -configure STOP ... -for TARGET ... [-with STOPPROPERTY=[VALUE] …]
appverif -logtofile {enable|disable}
```

```cmd
:: 启用基础概念测试（官方示例）
appverif /verify MyApp.exe

:: 为两个应用启用两个验证层（官方示例）
appverif -enable Heaps Locks -for notepad.exe iexplore.exe

:: 低资源模拟（故障注入）
appverif /verify mytest.exe /faults 50000 1000 d3d9.dll

:: 查询当前设置
appverif -query Heaps -for notepad.exe

:: 只关闭某一层
appverif -disable Heaps -for notepad.exe

:: 删除全部设置（官方推荐的"用完清理"）
appverif /n MyApp.exe
```

### 6.4 验证层（verification layers）

官方原文："AppVerifier consists of sets of tests called 'verification layers.' The layers can be turned on or off for each application you check."

官方正文明确点名的层：**Basics（基础）**、**Heaps（堆）**、**Locks（锁）**、**LuaPriv**、**Low Resource Simulation（低资源模拟 / 故障注入）**。

⚠️【需实测确认】完整层清单请在本机执行 `appverif.exe /?`（需管理员）获取；不同 SDK 版本层数量不同。

### 6.5 AppVerifier 能给出什么结论

官方《Problems you can investigate with AppVerifier》列出的可查问题包括：

- 应用使用了**无效句柄**（handle）；
- **内存损坏或堆问题**（"Memory corruptions or issues in the heap"）；
- 注册表、文件系统、Win32 API 的误用；
- 以及"能否在受限（非管理员）环境下运行"的检查。

官方补充："Nearly 10% of application crashes on Windows systems are due to heap corruption."

**Page Heap 有两种口味**：**"Full" 与 "Light"**。**Full 是默认**；Full 会在检测到损坏时**立即强制中断到调试器**（**必须在调试器下运行**，也最耗资源）；Light 在进程退出前不会崩，但会给出分配点的**栈回溯**，诊断耗时明显更长。官方建议：先用 Full（崩得早、栈全），出现计时问题再退到 Light。

### 6.6 "PMM" 在这里的准确含义

- ❌【与常见说法不符】**微软官方工具清单里没有名为 "PMM" 的内存调试工具**。Microsoft Learn 的《Event Tracing Tools》《Tools Included in Debugging Tools for Windows》《Application Verifier》均查不到 "PMM" 这个工具名；"Private Memory Manager" / "Process Memory Manager" 也不是任何微软官方可执行工具的名字。
- 与 PMM 最接近的官方能力有三个（按本项目相关性排序）：
  1. **Application Verifier 的 Page Heap（Full / Light）** —— 官方内存验证能力的主入口，即上面 `-enable Heaps -for <exe>` 覆盖的部分；
  2. **Sysinternals Process Monitor（`procmon.exe`）** —— 进程/注册表/文件系统行为监控（"PM"），**不是**内存分配器；
  3. **Sysinternals VMMap / RAMMap** —— 内存构成分类工具。
- 如果 "PMM" 指的是 **Page Heap Monitoring**：官方对应物就是 AppVerifier / GFlags 的 Page Heap（命令见第 3 节与本节）。**没有叫 "PageHeapMonitor" 的独立工具。**
- ⚠️【未核实】若 PMM 是贵司/某三方文档的内部缩写，请回溯其出处再定性。

### 6.7 AppVerifier 日志在哪

- 官方原文："All data created during AppVerifier analysis is stored in the **%USERPROFILE%\AppVerifierLogs** folder in a **binary format**. These logs can then be converted to XML via the user interface or command line for further analysis."
- 典型路径：**`C:\Users\<用户名>\AppVerifierLogs\`**
- 转 XML：官方说可用 UI 或命令行。⚠️【需实测确认】具体 XML 转换开关名以 `appverif.exe /?` 输出为准（本机非管理员无法列出完整帮助）。
- 查看 XML 的官方建议：可用任意 XML 工具查看，例如导入 Microsoft Excel 后用筛选 / 数据透视表重组分析。

### 6.8 限制与坑

- 需要管理员；不能对运行中的进程启用；设置会一直留存直到显式删除（**测完务必 `appverif /n <target>`**）。
- Full Page Heap 在大内存进程上会显著放大内存占用（每次分配多占一整页）→ 1 GB 级进程要预估。
- AppVerifier 只能查**原生（unmanaged）**代码；Qt/QML 是原生的，可用。
- 它是**证伪工具**（证明"没有堆损坏"），不是"找 1 GB 去处"的主线工具；主线应是 ETW VirtualAlloc 栈 + UMDH。

---

## 7. Detours

### 7.1 用途

Microsoft Research 的二进制函数拦截库（MIT 开源，当前仓库版本 **4.0.1**）。它把目标函数开头的几条指令改写成一条无条件跳转到你的 detour 函数；原指令被搬到 **trampoline**（跳板）里，detour 函数可通过 **target pointer** 调回原函数。

### 7.2 仓库结构（microsoft/Detours，`main` 分支，已核对）

```
Detours/
├─ src/                     # 核心库
│  ├─ detours.cpp           # 实现（~100 KB）
│  ├─ detours.h             # 公共头（~43 KB）
│  ├─ creatwth.cpp          # 把 detour DLL 注入已存在进程的辅助代码
│  └─ Makefile
├─ samples/                 # 示例程序
│  ├─ README.TXT            # ★ 构建说明在这里
│  ├─ Makefile              # ★ 顶层构建清单（权威的示例目录列表）
│  ├─ common.mak
│  ├─ simple/  simple_safe/  slept/          # 最小 detour 示例
│  ├─ withdll/  setdll/  syelog/              # 注入式示例（withdll = 启动新进程并加载 DLL）
│  ├─ traceapi/  tracebld/  tracemem/  tracereg/  traceser/  tracesl/  tracetcp/  tracelnk/
│  ├─ findfunc/  tryman/  region/  member/  comeasy/  commem/  echo/  disas/  dumpi/  dumpe/
│  └─ dtest/  cping/  excep/  einst/  talloc/  impmunge/  payload/  dynamic_alloc/
└─ .github/  LICENSE  LICENSE.md  CREDITS.md  README.md
```

> ❌【与常见说法不符】
> - **没有 `samples/tracemhlo` 这个目录**（易与 `samples/tracemem` 混淆；`tracemem` 才是"跟踪内存分配"的示例）。
> - **没有 "samples withdll/" 这种带空格的目录**；实际是 `samples/withdll/`（另有 `samples/setdll/`、`samples/syelog/`）。
> - 公共头就是 `src/detours.h`，没有别的变体。
> - 官方 README 说技术文档在 **Detours Wiki**（https://github.com/microsoft/Detours/wiki），仓库内**没有 `docs/` 目录**。

### 7.3 在 Windows 上编译的准确命令

官方 `samples/README.TXT` 原文要点：

- 需要安装 Visual Studio IDE（含 C/C++ 工具和 Windows SDK）。
- **仓库路径不能含空格**："Choose a directory that does not have spaces in the full path name."
- 打开 **"X64 Native Tools Command Prompt for VS"**（要 x64 就选这个；默认的 VS 命令提示符目标是 x86）。
- **切换到 `samples` 目录**，执行 **`nmake`**。
- "Note that you must build **setdll** and **syelog** in order to use many of the other sample programs."
- 每个示例目录都有测试，**`nmake test`** 可运行；在 `samples` 目录执行 `nmake test` 跑全部。

```cmd
:: 1) 在 "X64 Native Tools Command Prompt for VS" 里执行
cd /d D:\dev\Detours\samples
nmake
:: 跑全部示例测试
nmake test
```

只编译核心库：

```cmd
cd /d D:\dev\Detours\src
nmake
```

32 位与 64 位必须**分别**用对应架构的开发者命令提示符各编译一次（产物不同）。

vcpkg 安装（官方 README.TXT 给出）：

```cmd
git clone https://github.com/Microsoft/vcpkg.git
cd vcpkg
bootstrap-vcpkg.bat
vcpkg integrate install
vcpkg install detours
```

> ⚠️【需实测确认】官方 README.TXT 原文写的是 `./bootstrap-vcpkg.sh`；Windows 上应为 `.bat`，但原文未改。

### 7.4 最小可用 hook 示例（hook `VirtualAlloc`）

基于官方 Wiki《Using Detours》Figure 5 改写。**签名与调用约定必须完
全一致**：

```cpp
// hook_virtualalloc.cpp
#include <windows.h>
#include <detours.h>
#include <cstdio>

// 1) target pointer：类型必须与被 hook 的函数完全一致
typedef LPVOID (WINAPI *PFN_VirtualAlloc)(
    LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect);

// 指向原始 VirtualAlloc；DetourAttach 会把它改写成 trampoline 的地址
static PFN_VirtualAlloc RealVirtualAlloc = ::VirtualAlloc;

// 2) detour 函数：签名必须与目标函数完全一致（参数个数 + 调用约定）
static LPVOID WINAPI MyVirtualAlloc(
    LPVOID lpAddress, SIZE_T dwSize, DWORD flAllocationType, DWORD flProtect)
{
    if (dwSize >= (SIZE_T)1024 * 1024) {   // 只关心大块
        fprintf(stderr, "[hook] VirtualAlloc size=%llu type=0x%08x prot=0x%08x\r\n",
                (unsigned long long)dwSize, flAllocationType, flProtect);
    }

    // 3) 通过 target pointer 调回原函数（此时它已指向 trampoline）
    LPVOID p = RealVirtualAlloc(lpAddress, dwSize, flAllocationType, flProtect);
    // 在这里回溯调用栈（见方案文档 2.4 节）
    return p;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD dwReason, LPVOID reserved)
{
    if (DetourIsHelperProcess()) {      // 32/64 位混合注入时必须先判
        return TRUE;
    }

    if (dwReason == DLL_PROCESS_ATTACH) {
        DetourRestoreAfterWith();       // 用 DetourCreateProcessWithDll* 注入时必须调用

        // ---- 最小事务写法 ----
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        DetourAttach(&(PVOID &)RealVirtualAlloc, MyVirtualAlloc);
        DetourTransactionCommit();
        // ------------------------
    } else if (dwReason == DLL_PROCESS_DETACH) {
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        DetourDetach(&(PVOID &)RealVirtualAlloc, MyVirtualAlloc);
        DetourTransactionCommit();
    }
    return TRUE;
}
```

要点（全部来自官方 Wiki《Using Detours》）：

- "the target function, detour function, and the target pointer must have exactly the same call signature including number of arguments and calling convention."
- `DetourAttach` 的两个参数是"**the address of the target pointer**"和"the pointer to the detour function"。目标函数本身**不作为参数**，因为它已存放在 target pointer 里。
- `DetourUpdateThread` 把线程登记进事务，使事务提交时它们的指令指针能被正确修正。
- `DetourAttach` 会**分配并准备 trampoline**；事务提交时目标函数与 trampoline 被改写，**target pointer 被更新为指向 trampoline**。
- `DetourDetach` 在事务提交时把目标函数恢复原状、删除 trampoline、target pointer 恢复指向原函数。

### 7.5 事务 API（`src/detours.h`，✅ 已核对官方头文件）

```
LONG WINAPI DetourTransactionBegin(VOID);
LONG WINAPI DetourTransactionAbort(VOID);
LONG WINAPI DetourTransactionCommit(VOID);
LONG WINAPI DetourTransactionCommitEx(_Out_opt_ PVOID **pppFailedPointer);
LONG WINAPI DetourUpdateThread(_In_ HANDLE hThread);
LONG WINAPI DetourAttach(_Inout_ PVOID *ppPointer, _In_ PVOID pDetour);
LONG WINAPI DetourAttachEx(_Inout_ PVOID *ppPointer, _In_ PVOID pDetour,
                            _Out_opt_ PDETOUR_TRAMPOLINE *ppRealTrampoline);
LONG WINAPI DetourDetach(_Inout_ PVOID *ppPointer, _In_ PVOID pDetour);
```

相关 API：`DetourIsHelperProcess`、`DetourRestoreAfterWith`、`DetourFinishHelperProcess`（**必须以导出序号 1 导出**）、`DetourCreateProcessWithDll`、`DetourCreateProcessWithDllEx`、`DetourCreateProcessWithDlls`。

### 7.6 trampoline 机制：为什么它能拦住 "IAT hook 拦不到的内部调用"

官方 Wiki《Home / Overview》原文：

> "Detours replaces the first few instructions of the *target function* with an unconditional jump to the user-provided *detour function*. Instructions from the target function are placed in a *trampoline*. The address of the trampoline is placed in a *target pointer*. The detour function can either replace the target function or extend its semantics by invoking the target function as a subroutine through the target pointer to the trampoline."
>
> "**Unlike DLL re-linking or static redirection, the interception techniques used in the Detours library are guaranteed to work regardless of the method used by application or system code to locate the target function.**"

拆解成可操作结论：

1. **改的是"函数入口的机器码"**，不是导入表（IAT）条目。所以：
   - DLL 内部直接调 `ntdll!NtAllocateVirtualMemory`（根本不经过 `kernel32!VirtualAlloc`）→ hook `kernel32!VirtualAlloc` 拦不到，但 hook `ntdll!NtAllocateVirtualMemory` 可以；
   - 静态链接的 CRT 调 `malloc` → 根本没有 `kernel32!VirtualAlloc` 的调用边，hook 上层 API 无效，必须 hook 更底层（`RtlAllocateHeap` / `NtAllocateVirtualMemory`）或改用 ETW / UMDH。
2. **改的是"进程内存里的代码副本"**，不是磁盘文件 → 同一台机器上可以同时存在"被 hook 的进程"和"未被 hook 的进程"，互不干扰（官方明确点出）。
3. **trampoline 保存被搬走的原指令**，detour 函数通过 target pointer 回调 → 语义完整，且回调走**原始指令**，不会递归。
4. **代价**：
   - 目标函数**至少要能容纳一条无条件跳转**（x86 5 字节 `jmp`；x64 需 12–14 字节的跳转序列）→ 太小的函数无法被 hook；Detours 会把目标函数**前几条指令整块搬走**（"the first few instructions"）。
   - `DetourUpdateThread` 必须在事务里登记所有正在执行该代码的线程，否则提交时可能崩溃。
   - hook 在目标函数入口引入额外开销；对 `VirtualAlloc` 这种低频 API 可忽略，对 `malloc` 这种高频 API 开销显著。
   - hook 自身若再分配内存 → 递归，必须用 TLS 标志位防重入。

### 7.7 32 位 / 64 位互相注入

官方 Wiki《Detouring 32-bit and 64-bit Processes》：

- 在 64 位机器上同时支持 32 位与 64 位应用，**必须各编译一份 DLL**（32 位与 64 位 DLL **同名但分别以 `32` / `64` 结尾**，例如 `foo32.dll` 与 `foo64.dll`，放在**同一目录**）。
- 必须用 `DetourCreateProcessWithDllEx` 或 `DetourCreateProcessWithDlls`（**不能用** `DetourCreateProcessWithDll`），由这两个 API 按目标应用自动挑选 32/64 位版本。
- DLL 必须：
  - **以导出序号 1 导出 `DetourFinishHelperProcess`**；
  - 在 `DllMain` 里**调用 `DetourIsHelperProcess()`，返回 TRUE 就立即 return TRUE**；
  - 用 `DetourCreateProcessWithDllEx` / `DetourCreateProcessWithDlls` 创建目标进程。
- 机制：当**父进程与目标进程架构不同**（32→64 或 64→32）时，`DetourCreateProcessWithDllEx` 会创建一个 **helper process**：把你的 DLL 加载进一个 `rundll32.exe` 进程，通过**导出序号 1** 调用 `DetourFinishHelperProcess`，由它用正确的 32/64 位代码去修补目标应用的导入表。
- → **结论：32 位进程注入 64 位目标、以及 64 位进程注入 32 位目标，官方都支持**（借助 helper process）。
- 官方建议：在 `samples\tryman` 目录下、64 位环境里执行 `nmake size64`，跑一组 32/64 位交替的递归进程来验证。
- `DetourCreateProcessWithDll` 的原理：它在**父进程**里调用，通过**给应用的内存副本插入一条导入表项**实现 —— 加载器会在应用代码运行前加载 detour DLL。

### 7.8 限制与坑

- Detours **不能用于 Windows Store 应用**（官方 README："It cannot be used by Windows Store apps because Detours requires APIs not available to those applications."）
- 官方警告："Microsoft in no way warrants or supports any Microsoft or third-party code that has been altered either with a detour or with any other mechanism."
- 仓库路径不能含空格。
- 编译需要 VS + Windows SDK + nmake（开发者命令提示符）。
- Detours **只做用户态**，不能 hook 内核态。
- 官方 README 声明支持："Windows NT, Windows XP, Windows Server 2003, Windows 7, Windows 8, Windows 10, and Windows 11"；官方 wiki 另称支持 ARM / ARM64 / X86 / X64 / IA64。

---

## 附录 A：本机实测证据台账（2026-12-06）

| # | 命令 | 结果 |
| --- | --- | --- |
| A1 | `wpr.exe -profiles` | 列出 33 个内置 profile，含 `Heap` / `VirtualAllocation` / `HeapSnapshot` / `ResidentSet` / `ReferenceSet`；**无** `Memory` profile。版本 `10.0.26100 (CoreSystem)` |
| A2 | `wpr.exe -exportprofile VirtualAllocation <temp>\VirtualAllocation.wprp` | 成功，5584 字节；内容见 4.5 |
| A3 | `wpr.exe -exportprofile Heap <temp>\Heap.wprp` | 成功，5918 字节 |
| A4 | `Get-Command wpr.exe` | `C:\Windows\System32\wpr.exe` |
| A5 | `Get-Command tracerpt.exe` | `C:\Windows\System32\tracerpt.exe` |
| A6 | `Get-Command tracelog.exe / tracefmt.exe / cdb.exe / windbg.exe / umdh.exe / gflags.exe / wpa.exe / xperf.exe / PerfView.exe / appverifier.exe / ust.exe` | 全部**不在 PATH**（注意：`appverifier.exe` / `ust.exe` 这两个名字本身就不存在，正确的是 `appverif.exe`；`ust` 由 `gflags /i +ust` 实现） |
| A7 | Windows Kits 根目录 | `C:\Program Files (x86)\Windows Kits\10` 存在；`C:\Program Files\Windows Kits\10` 不存在 |
| A8 | `tracelog.exe` / `tracefmt.exe` 实际路径 | `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`（既有方案文档 A6 已记录） |

## 附录 B：明确标注为"未核实"的条目

| # | 条目 | 小节 | 原因 |
| --- | --- | --- | --- |
| B1 | `!heap` 的实际输出排版、`!heap -p -t` 在 XP 之外的可用性 | 1 | 本机无 cdb/windbg |
| B2 | `umdh` 各开关在本机的实际输出 | 2 | 本机无 umdh.exe |
| B3 | `ust.exe` 是否存在于某些非公开构建 | 2 | 官方工具清单中不存在；文档与公开仓库均未找到 |
| B4 | PageHeap 违规在**无调试器**时具体写哪个事件日志 / 事件 ID | 3 | 官方示例只覆盖调试器下中断 |
| B5 | `gflags /p` 列表里 `traces` / `full traces` 的确切排版 | 3 | 本机无 gflags.exe |
| B6 | 自定义 `.wprp` 里 `SystemProviderId` 的 `ProcessId` 进程过滤写法 | 4 | 官方 XML Reference 正文未逐字核对；本机无法起内核会话验证 |
| B7 | `ReferenceSet` / `Profile` 等关键字在自定义名字 ETW 会话上是否生效 | 4 | 仅见第三方博客（etducky.com），非官方文档 |
| B8 | `Microsoft-Windows-Kernel-Memory` manifest provider 的精确事件语义 | 4 | 需 `wpr -providers` 现场确认 |
| B9 | `tracelog.exe` / `tracefmt.exe` 的完整参数集 | 4 | 微软 Learn 无独立命令参考页；引自 `previous-versions` 归档文章 |
| B10 | PerfView 全部命令行开关拼写（尤其 `/HeapCollect`、`/OpenEtl`、`/SaveAs`、`/NoDownloadSymbols`、`/CollectEvents`） | 5 | 本机未安装 PerfView；且这些字符串在当前 microsoft/perfview 源码中**未检索到** |
| B11 | AppVerifier 验证层的完整清单 | 6 | 需 `appverif.exe /?`（需管理员） |
| B12 | AppVerifier 日志转 XML 的具体命令行开关 | 6 | 需 `appverif.exe /?`（需管理员） |
| B13 | "PMM" 的准确所指 | 6 | 官方工具清单中查无此名；疑为内部缩写 |
| B14 | Detours 在本机的编译结果与 hook 实测 | 7 | 本机无 Detours 仓库；未执行 nmake |
| B15 | vcpkg 的 `bootstrap-vcpkg.bat` | 7 | 官方 README.TXT 写的是 `.sh` |
| B16 | `tracemhlo` 目录 | 7 | **已确认不存在**（此条为"证伪"结论，非未核实） |

## 附录 C：参考链接

### Microsoft Learn（官方）

- `!heap`：https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/-heap
- `x`（Examine Symbols）：https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/x--examine-symbols-
- Symbol Path：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/symbol-path
- CDB Command-Line Options：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/cdb-command-line-options
- UMDH：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/umdh
- UMDH · Analyze a Running Process：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/analyze-a-running-process
- UMDH · Analyze UMDH Logs：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/analyze-umdh-logs
- UMDH · Preparing to Use UMDH：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/preparing-to-use-umdh
- UMDH · Interpreting a UMDH Log：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/interpreting-a-umdh-log
- Using UMDH to Find a User-Mode Memory Leak：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/using-umdh-to-find-a-user-mode-memory-leak
- Tools Included in Debugging Tools for Windows：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/extra-tools
- GFlags：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/gflags
- GFlags Commands：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/gflags-commands
- GFlags and PageHeap：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/gflags-and-pageheap
- Example 11 · Enabling Page Heap Verification：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/example-11---enabling-page-heap-verification
- Example 12 · Using Page Heap Verification to Find a Bug：https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/example-12---using-page-heap-verification-to-find-a-bug
- WPR Command-Line Options：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options
- Recording Profile XML Reference：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/recording-profile-xml-reference
- Authoring Recording Profiles：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/authoring-recording-profiles
- WPR How-to-Topics：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-how-to-topics
- WPR Technical Reference：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-reference
- Windows Performance Recorder：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/windows-performance-recorder
- Windows Performance Analyzer：https://learn.microsoft.com/en-us/windows-hardware/test/wpt/windows-performance-analyzer
- Troubleshoot processes and threads by using WPR and WPA：https://learn.microsoft.com/en-us/troubleshoot/windows-server/support-tools/support-tools-xperf-wpa-wpr
- `tracerpt` 命令参考：https://learn.microsoft.com/en-us/windows-server/administration/windows-commands/tracerpt
- Event Tracing Tools：https://learn.microsoft.com/en-us/windows/win32/etw/event-tracing-tools
- Application Verifier：https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/application-verifier
- Application Verifier — Testing Applications：https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/application-verifier-testing-applications

### 官方仓库（GitHub）

- microsoft/Detours：https://github.com/microsoft/Detours （README.md、`src/detours.h`、`src/detours.cpp`、`src/creatwth.cpp`、`samples/README.TXT`、`samples/Makefile`）
- Detours Wiki：https://github.com/microsoft/Detours/wiki （Home / Using-Detours / Detouring 32-bit and 64-bit Processes / OverviewInterception / OverviewHelpers）
- microsoft/perfview：https://github.com/microsoft/perfview （`src/PerfView/CommandLineArgs.cs`、`src/PerfView/CommandProcessor.cs`、`src/PerfView/App.cs`）
- PerfView 官方站点：https://perfview.net/

### 二手来源（已标注，仅作补充）

- ETW 内存事件与内核关键字限制：https://etducky.com/blog/windows-memory-events-etw （第三方博客，非官方文档）
- `tracelog` / `tracefmt` 语法示例（Learn 归档文章）：https://learn.microsoft.com/en-us/previous-versions/sql/synchronization/sync-framework-2.0/ee617387(v=sql.105)
