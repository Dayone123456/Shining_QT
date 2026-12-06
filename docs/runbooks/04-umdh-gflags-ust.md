# 04. UMDH 堆快照 + gflags /i +ust  (P1)

> **定位**：官方“分配点归因”的主力手段。给出 Windows 用户态堆上每一次分配的大小、次数与**分配调用栈**，并用两次快照差分找出“这段时间里涨得最多的分配点”。
> **配套封装脚本**：`scripts/tools/04_umdh_diff.ps1`
> **命令依据**：[docs/reference/official-tool-commands.md](../reference/official-tool-commands.md) 第 2 节（UMDH）、第 3 节（gflags）。
> **本机环境**：Windows 11 家庭版 10.0.26300 x64（参考文档正文记作 “Windows 10 10.0.26300”，Build 号一致），**非管理员**。

---

## 1. 这一招能回答什么问题

### 能回答

- **“这 1 GB 里，属于 Windows 用户态堆的那部分，是从哪个函数分配出去的？”**
  UMDH 在 `+ust` 栈回溯数据库开启后，能对目标进程里**所有走 ntdll 堆的分配**给出调用栈：
  `ntdll!RtlAllocateHeap` / `ntdll!RtlAllocateHeapSlowly` / `ntdll!RtlDebugAllocateHeap`。
- **“这轮操作期间新增的、没被释放的内存，是谁申请的？”**
  这是 UMDH 的官方推荐用法：抓操作前快照 → 复现 → 抓操作后快照 → `umdh log1.txt log2.txt` 差分，输出按增长量降序排列的 `BackTrace`。
- **“某个分配点的总量是多少？”** 单份日志按 `BackTrace` 聚合，给出每个分配点的累计字节数与分配次数。
- **“有哪些堆块已经没人引用了？”** `umdh -p:PID -g -f:garbage.txt` 会记录进程不再引用的堆块（“垃圾回收”视角）。

### 不能回答

- ❌ **看不到裸 `VirtualAlloc`。** UMDH 只跟踪**堆**分配，不跟踪 `VirtualAlloc`。
  （`RtlVirtualAlloc` 也不是 UMDH 跟踪的函数；`!heap -p` 是 page heap，与 UMDH 无关。）
  Qt RHI / D3D / 自定义分配器的大块走的是 `VirtualAlloc` → **这一类必须转 ETW（第 05 篇）或自研 hook（第 07 篇）**。
- ❌ **不做地址级归因。** UMDH 给出的是“分配点”，不是“哪个虚拟地址涨了”。地址视角由本工程的 `memvad` 负责。
- ❌ **不区分类型分桶。** 映像 / 私有 / 映射文件不是 UMDH 的输出维度。
- ❌ **不做可达性分析。** 泄漏堆块的判定要靠 `!heap -l`（调试器）或 ETW 内存快照。

### 与自研主线的分工

| 视角 | 工具 | 回答 |
| --- | --- | --- |
| **地址视角** | `memvad`（自研，`src/tools/memvad`） | 哪些地址区间是已提交的、属于什么类别（堆/映像/映射/保留）、两次快照之间哪块涨了 |
| **调用栈归因** | `memtrack`（自研，`src/tools/memtrack`） | 注入 DLL，改写 IAT，hook 选定的 API，拿到分配栈 |
| **调用栈归因（官方版）** | **UMDH（本篇）** | 同上，但由系统内核侧记录，**覆盖所有 ntdll 堆分配**，不依赖我们预先挑 hook 点 |

> 三者不是替代关系：`memvad` 先划出“可疑地址区间”，UMDH 回答“那块是堆吗、谁分配的”，`memtrack` 回答“裸 VirtualAlloc 是谁调的”。
> UMDH 的独特价值是**它不挑 hook 点**——只要走 ntdll 堆，CRT 内部的、第三方库内部的、对齐后的分配都能抓到。

---

## 2. 前置条件

### 工具（精确到文件名与默认安装路径）

| 工具 | 官方路径 | 说明 |
| --- | --- | --- |
| `umdh.exe` | `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\umdh.exe` | 64 位目标用这个；32 位目标用 `...\Debuggers\x86\umdh.exe` |
| `gflags.exe` | `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe` | 同目录另有 `Debuggers\x64\gflags\`（部分版本把 gflags 放在子目录） |

两者都来自 **Debugging Tools for Windows**（Windows SDK / WDK 组件）。仓库里 `scripts/tools/_common.ps1` 的 `Find-Tool` 已经把这两个目录写进搜索路径：

```powershell
$dirs += 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64'
$dirs += 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags'
```

### 权限

- **管理员**。官方《GFlags》原文：使用大多数 GFlags 功能（写注册表、内核标志、开启 page heap 验证）“you must be a member of the **Administrators** group”。
- 官方 UMDH 文档在 `-f` 参数下写明：若 UMDH 不是以管理员模式启动，或试图写入受保护路径，会被拒绝访问。
- `scripts/tools/04_umdh_diff.ps1` 里有硬检查：`if (-not (Test-Admin)) { exit 2 }`。

### 符号

- `_NT_SYMBOL_PATH` 必须指向**被测应用的符号目录**，且要有 `ntdll.pdb`（堆段 / entry / free list 的结构定义在 ntdll 里）。
- 官方《Using UMDH to Find a User-Mode Memory Leak》示例：`set _NT_SYMBOL_PATH=c:\mysymbols;srv*c:\mycache*https://msdl.microsoft.com/download/symbols`
- **完全离线**写法（不写任何 `srv*` 元素）：

  ```cmd
  set _NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win
  ```
  ```powershell
  $env:_NT_SYMBOL_PATH = "C:\Symbols\App;C:\Symbols\Win"
  ```

- ⚠️ **官方重要警告**：若“抓日志机”与“分析日志机”不是同一台，**分析机的符号路径必须指向与抓日志机相同 Windows 版本**的符号，**不要指向符号服务器**（否则会拉到分析机自己的版本，结果无意义）。

### 环境变量

- **`OANOCACHE=1`**：抓取前必须设置，且**必须在启动被测程序之前**（追踪服务场景要设为系统环境变量并重启）。
  作用是关掉 BSTR 缓存，否则 UMDH 的堆记录会被 BSTR 内部分配淹没。

### 目标程序架构

- UMDH 与目标进程**同架构**（依据官方《Choosing the 32-bit or 64-bit debugging tools》的通用原则：调试器与被调试程序同架构）。
- 本工程的 harness `build\bin\multipage_harness.exe` 是 x64 → 用 `Debuggers\x64\umdh.exe`。

### 本机现状（✅ 只读核实，2026-12-06）

| 项 | 结果 |
| --- | --- |
| `umdh.exe` | ❌ **不存在**（`Get-Command` 未命中） |
| `gflags.exe` | ❌ **不存在** |
| `C:\Program Files (x86)\Windows Kits\10\Debuggers` | ❌ 目录不存在（未安装 Debugging Tools for Windows） |
| `C:\Program Files (x86)\Windows Kits\10` | ✅ 存在 |
| 管理员 | ❌ 否（`IsInRole(Administrator) = False`） |
| `appverif.exe` | ✅ 存在（`C:\Windows\System32\appverif.exe`） |

→ **本机无法完整实测本篇的任何一条 UMDH / gflags 命令**，原因有二：工具缺失 + 非管理员。

---

## 3. 操作步骤

### 3.1 封装脚本：一条命令跑完“注册 +ust → 重启 → 抓两次 → 官方差分 → 本地栈聚合 → 自动清理”

```powershell
# 启动目标程序、注册 +ust、重启、抓两次日志、做官方差分、做本地栈聚合、自动清理
powershell -ExecutionPolicy Bypass -File scripts\tools\04_umdh_diff.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
```

参数（取自脚本 `param` 块）：

| 参数 | 含义 |
| --- | --- |
| `-TargetExe <path>` | 要测的程序；脚本自己启动它（**推荐**，因为脚本要重启它让 `+ust` 生效） |
| `-TargetPid <n>` | 附加到已运行的进程（⚠️ 此时脚本**无法重启**，`+ust` 不生效） |
| `-ProcessName <name>` | 按进程名解析 PID |
| `-DurationSec <n>` | 两次快照之间的等待秒数（默认 20） |
| `-OutDir <dir>` | 输出目录（默认 `results\umdh`） |
| `-KeepUst` | 采完**不清除** `+ust`（调试时用） |
| `-SkipUst` | 跳过 `+ust` 注册（只想要裸分配统计、不想要栈时用） |

> ⚠️ **务必用 `-TargetExe` 而不是 `-TargetPid`**：`+ust` 只对**新启动**的进程实例生效，脚本只有在能自己重启目标程序时才会让它真正起作用。用 `-TargetPid` 时脚本会打印告警：
> `附加已有进程时无法重启, +ust 不会生效; 请改用 -TargetExe 让脚本自己启动`

### 3.2 底层原始命令（cmd 写法）

**Step 1 — 开启用户模式栈回溯数据库**

```cmd
:: 开启 (只对新启动的进程实例生效)
gflags /i C:\path\to\multipage_harness.exe +ust

:: 关闭
gflags /i C:\path\to\multipage_harness.exe -ust

:: 调整栈回溯数据库大小 (MB, 十进制整数, 必须先 +ust)
gflags /i C:\path\to\multipage_harness.exe /tracedb 128
```

**Step 2 — 关闭 BSTR 缓存（必须在启动被测程序之前）**

```cmd
set OANOCACHE=1
```

**Step 3 — 抓两份日志（操作前 / 操作后）**

```cmd
umdh -p:2230 -f:C:\out\log1.txt
umdh -p:2230 -f:C:\out\log2.txt
```

**Step 4 — 官方自带差分**

```cmd
umdh C:\out\log1.txt C:\out\log2.txt > C:\out\logcompare.txt
```

**Step 5 / 6 — 符号化输出 / 记录无人引用的堆块**

```cmd
umdh -v C:\out\log1.txt > C:\out\result.txt
umdh -p:2230 -g -f:C:\out\garbage.txt
```

### 3.3 底层原始命令（PowerShell 写法）

```powershell
$gflags = 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe'
$umdh   = 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\umdh.exe'
$exe    = 'D:\test\Shining_QT\build\bin\multipage_harness.exe'

# 1) 注册 +ust
& $gflags /i $exe +ust

# 2) 关闭 BSTR 缓存 (必须在启动目标程序之前)
$env:OANOCACHE = '1'

# 3) 启动目标程序, 拿到 PID
$p = Start-Process -FilePath $exe -PassThru
Start-Sleep -Seconds 3

# 4) 抓第一份日志
& $umdh ("-p:" + $p.Id) "-f:C:\out\log1.txt"

# 5) 复现问题 (切页面 / 加载大图等), 等 20 秒
Start-Sleep -Seconds 20

# 6) 抓第二份日志
& $umdh ("-p:" + $p.Id) "-f:C:\out\log2.txt"

# 7) 官方差分
& $umdh 'C:\out\log1.txt' 'C:\out\log2.txt' | Tee-Object -FilePath 'C:\out\logcompare.txt'

# 8) 收尾: 清掉 +ust (务必!)
& $gflags /i $exe -ust
```

### 3.4 本地“按调用栈聚合”（UMDH 不提供，必须外部脚本）

UMDH 自己只做“逐个 BackTraceID 两两相减”。要把它归并成“按模块 / 按函数”的排名，用本工程的聚合器：

```powershell
python scripts\tools\umdh_stack_diff.py C:\out\log1.txt C:\out\log2.txt `
  --md C:\out\umdh_diff.md --top 40
```

可选 `--json C:\out\umdh_diff.json` 输出机器可读结果。

> ⚠️ **本工程聚合器的文件头 docstring 与官方语法矛盾，以本节命令为准。**
> `scripts/tools/umdh_stack_diff.py` 开头写的是
> `"UMDH 的 .ump 是二进制, 必须先转成文本: umdh.exe -f snapshot.ump -o snapshot.txt"`——
> 这条**是错的**：官方没有 `.ump` 格式，也没有 `-o` 选项。
> 脚本**代码本身是对的**：它直接解析 `-f:` 产出的**文本**日志（`04_umdh_diff.ps1` 传给它的正是 logA / logB 两个文本文件）。
> 照 docstring 去敲 `umdh -f x.ump -o x.txt` 一定会失败。

---

## 4. 输出判读

### 4.1 单份日志（官方示例原文）

```text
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

- 栈帧格式是 `模块名!函数名+0x偏移`，**不是** `0x00007ffd... module!function (source)`（那是 WPA / ETL 栈的格式）。
- `00005320 bytes in 0x14 allocations (@ 0x00000428)` = 该栈累计字节 / 分配次数 / 单次分配大小。
- `BackTrace00B53` 是该调用栈的唯一 ID。

### 4.2 两次日志比较（官方示例原文）

```text
+ 5320 ( f110 - 9df0) 3a allocs BackTrace00B53
Total increase == 5320
```

含义：`BackTrace00B53` 这个栈在两次快照之间**多分配了 5320 字节**（第二次 `0xF110` − 第一次 `0x9DF0`），共 3 次分配。

**官方推荐流程**（《Using UMDH to Find a User-Mode Memory Leak》）：
1. `umdh -p:124 -f:log1.txt`（操作前）
2. 复现问题
3. `umdh -p:124 -f:log2.txt`（操作后）
4. `umdh log1.txt log2.txt > logcompare.txt`
5. 在 `logcompare.txt` 里找 `+ <字节数> ... <BackTraceID>`，**回 log2.txt 搜该 ID 看完整栈**

### 4.3 判读清单

| 看到什么 | 结论 |
| --- | --- |
| `logcompare.txt` 里 `Total increase == <字节>` 且数值接近你观察到的内存增长 | ✅ 本篇有效，继续往下追栈 |
| 两次日志里**没有** `BackTrace` 行 | ❌ `+ust` 没生效（进程没重启，或 gflags 没注册成功）→ 重做 Step 1 + 重启 |
| `Total increase` 远小于实际增长量 | ⚠️ 增长不在 ntdll 堆上 → **转第 05 篇 ETW / PerfView 抓 `VirtualAlloc`** |
| 栈顶是 `ntdll!RtlAllocateHeap` / `_nh_malloc` / `operator new` | 正常，这是分配器内部帧，**不是**业务代码 |
| 栈里只有模块名 + 偏移、没有函数名 | 符号没解析出来 → 检查 `_NT_SYMBOL_PATH`，或用本工程 `symaddr` 工具按偏移反查 |

### 4.4 从输出落到“哪个函数在分配”

1. 在 `logcompare.txt` 里按 `+` 行**降序**看增长量。
2. 复制 `BackTrace` ID，回 `log2.txt` 搜这个 ID，取出完整栈。
3. **跳过栈顶的分配器帧**（`RtlAllocateHeap` / `_nh_malloc` / `operator new` / `_heap_alloc_base`），看**第 2 层往下**第一帧属于自己代码的函数——那才是“谁在分配”。
4. 用本工程的 `umdh_stack_diff.py` 可以一步拿到“按整条栈聚合”的 Markdown 表：表头是 `| 分配点调用栈 | 增长量 | 次数 |`，直接看排名。
5. 把栈里出现的模块名 `MyApp!` / `Qt6Core!` / `d3d11!` 归类，判断责任方（本工程判定阈值：单模块占比 > 50% → 责任明确）。

### 4.5 交叉验证（可选，需 WinDbg）

UMDH 告诉你“谁分配的”，`!heap` 告诉你“地址属于哪个堆块”。注意统计命令：

```text
!heap -stat          :: 堆使用统计 (Allocated / Free)
!heap -x <地址>      :: 找包含该地址的堆块
```

> ❌ **`!heap -p -stats` 不是有效写法。** `-p` 是 **page heap** 选项组，统计要用 `!heap -stat`（或 `!heap -s`）。

---

## 5. 局限与坑

### 官方文档明确写的限制

- **UMDH 只管堆，不管 `VirtualAlloc`。** 1 GB 若来自裸 `VirtualAlloc`（Qt RHI / D3D / 自定义分配器），UMDH 可能给不出任何东西 → 必须与 ETW VirtualAlloc 栈交叉验证。
- 开 `+ust` 后**性能开销明显**（每次堆分配都抓栈），且栈回溯数据库有大小上限（**默认 x64 = 64 MB / x86 = 32 MB**），超限会丢数据。可用 `gflags /i <映像> /tracedb <MB>` 调整。
- `OANOCACHE=1` 会改变被测程序的 BSTR 行为，影响性能测量。
- 必须**重启被测进程**才能让 `+ust` 生效。
- 分析机不能指向符号服务器（见第 2 节警告）。
- 官方未直接写“64 位目标必须用 64 位 umdh”，但依据官方通用原则（调试器与被调试程序同架构），**实践中应使用与目标同架构的 `umdh.exe`**。

### ❌ 与常见说法不符（本篇已逐条核对官方文档）

| 流传写法 | 官方事实 |
| --- | --- |
| `umdh -p 1234 -f out.ump` | 参数是**冒号形式** `-p:1234 -f:out.txt`；**没有** `.ump` 二进制转储格式；**没有** `-o` 选项。`-f` 产出的是**文本**日志 |
| `ust.exe` | **不存在**这个工具。官方《Tools Included in Debugging Tools for Windows》清单里只有 Breakin、DumpChk、GFlags、Kill、List、Logger、PLMDebug、TList、UMDH、USBView、USBView2 与符号类工具。**创建用户模式栈回溯数据库的官方方式就是 `gflags /i <映像> +ust`** |
| `!heap -p -stats` | 无效。统计用 `!heap -stat`（或 `!heap -s`） |

### 本工程预研时实际踩到的坑

1. **`umdh_stack_diff.py` 的 docstring 与官方语法矛盾**（详见 3.4 的警示框）。脚本代码没问题，docstring 里的 `.ump` / `-o` 是错的。
2. **`04_umdh_diff.ps1` 的 `-TargetPid` 模式会让 `+ust` 失效。** 脚本已经会打印告警，但第一次用容易忽略 → 表现为“日志里没有 BackTrace”。
3. **聚合器是容错解析**，匹配不上调用栈的分配行会被归到 `<未能匹配调用栈>` 一栏，**总量仍然正确**。如果报表里“总量”明显不对，说明这个版本的 UMDH 文本格式与解析器预期不同，必须回原始日志人工核对，不能直接拿报表下结论。
4. **`+ust` 必须清理。** 脚本默认在结束时执行 `gflags /i <exe> -ust`；手工跑命令时忘了清，目标程序会一直背着抓栈开销慢下去。

---

## 6. 本次预研的验证结果

> **本轮换了环境**: 管理员权限 + 已安装 Debugging Tools for Windows(Windows 11 26300)。
> 第 2 节"本机现状"是上一轮非管理员环境下的只读核实结果, 本轮已全部改变。
>
> **一句话结论: UMDH 在本机只能拿到"堆块 + 大小", 拿不到调用栈 —— 这不是配置问题, 是现代 Windows 上 UST 数据库机制对本机不可用。**
> **调用栈要走 WPA / PerfView GUI 或本工程的 `etlstack`(见 02 / 05 篇)。**

### ✅【已实测】—— 本轮（2026-12-06，管理员）

| 验证项 | 方法 | 结果 |
| --- | --- | --- |
| 封装脚本的权限门禁 | 读 `scripts/tools/04_umdh_diff.ps1` | ✅ 存在 `Test-Admin` 检查（退出码 2）与 `Find-Tool 'umdh.exe' / 'gflags.exe'` 检查（退出码 1 / 3） |
| 封装脚本调用的 UMDH 语法 | 读脚本源码 | ✅ `"-p:" + $pid0` / `"-f:" + $logA`（冒号形式，与官方一致）；差分用 `& $umdh $logA $logB`（两文件形式，与官方一致） |
| 聚合器接线 | 读 `04_umdh_diff.ps1` | ✅ 正确地传入**文本**日志路径 `logA` / `logB` 给 `umdh_stack_diff.py`，与 3.4 用法一致 |
| Debugging Tools for Windows 安装 | `winsdksetup.exe /q /features OptionId.WindowsDesktopDebuggers /ceip off /norestart` | ✅ **rc=0**; 落地 `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\`(`umdh.exe` / `gflags.exe` / `symchk.exe` / `cdb.exe` 等; gflags 在 `Debuggers\x64\gflags.exe`, 32 位 umdh 在 `Debuggers\x86`) |
| `gflags /i <exe> +ust` | 对目标 exe | ✅ **成功**, GlobalFlag 含 `ust=0x1000` |
| `umdh -p:<pid> -f:<log>` | 对目标进程 | ✅ **能打开进程、导出堆块记录**; 文本格式已确认(见下) |
| **UMDH 能不能拿到调用栈** | 同上 | ❌ **一律报** `UMDH didn't find any allocations that have stacks collected.` + `Traces could not be callected because the Stack Trace Database is full.` |
| `-tracedb <SizeInMb>` 是否生效 | `gflags /i <exe> /tracedb 128` | ❌ 在 Win11 26300 上**不写注册表**(`StackTraceDatabaseSize` 全注册表搜不到) |
| 手写注册表值是否生效 | IFEO 下 `StackTraceDatabaseSize`; `HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management` 与 `Control` 下的同名值 | ❌ **无效** |
| 换轻量目标是否仍 full | 分配量极小的 heapbug | ❌ 同样 full → **不是负载太大导致的** |
| 真实 UMDH 文本格式 | 看 `results\umdh\hbA.txt` | ✅ 见下方样例 |
| 解析脚本适配 | `scripts\tools\umdh_stack_diff.py` | ✅ 已改成同时支持**新版**(`N bytes + N at ADDR by BackTraceN`)与**旧版**(表头列位 / 行内 `Size=`)两套规则, 谁先命中用谁; 栈块缺失时优雅退化到 `<未能匹配调用栈>`, 不丢数据、总量仍然正确; 输出多一行 `[格式] A=新版 (...) \| B=新版 (...)`, 明说识别到哪套格式 |
| 解析脚本验证 | `tools\samples\umdh_sample_{A,B}.txt`(已改成真实格式) | ✅ A 解析出 **3 个分配点 / 5.81 KB**, 净增 **17.89 KB** |
| 清理 | `gflags /i <exe> 0xFFFFFFFF` | ✅ 官方方式删除该映像的 IFEO 项; 残留的 `StackTraceDatabaseSize` 用 `reg add` 覆盖为 0 |

证据文件: `results\umdh\{hbA.txt, hbB.txt, logA.txt, logB.txt}`

### 真实 UMDH 文本格式（本轮确认，解析器按此适配）

```text
// REQUESTED bytes + OVERHEAD at ADDRESS by BackTraceID
//      STACK if not already dumped.
*- - - - - - - - - - - Heap 28E12430000 Hogs - - - - - - - - - - -
3C bytes + 34 at 28E12430770 by BackTrace0
1000 bytes + 30 at 28E124308E0 by BackTrace0
```

- 三个十六进制数都**没有 `0x` 前缀**。
- `by BackTraceN` 是栈索引(N 是十进制序号), 不是十六进制。
- 因为本机拿不到栈, 这些 `BackTrace` 只有编号、没有对应的栈块 —— 解析器因此无法把分配行关联到调用栈, 只能归到 `<未能匹配调用栈>`。

### 📄【依据官方文档，未在本机实测】

- `umdh log1.txt log2.txt` 官方差分的实际输出格式（本轮因取不到栈，没跑出有意义的差分）。
- `umdh -v log1.txt` 的符号化输出。
- `umdh -p:PID -g -f:garbage.txt` 的“垃圾块”输出。
- UMDH 对本工程 Qt / QML 目标进程的**覆盖率**（有多少比例的分配被 UMDH 记录到）。
- `OANOCACHE=1` 对本工程 QML 程序的性能影响量级（决定是否值得在正式测量里开启）。

### ⚠️【仍需…验证】

1. **UST 数据库机制在现代 Windows 上对本机不可用**（已按“配置问题”逐条排查完）：`+ust` 成功、UMDH 能打开进程，但栈回溯数据库**恒为 full**；`-tracedb` **不写注册表**；手写 IFEO 与系统级同名值**无效**；换分配量极小的轻量目标**同样 full**。→ **本机 UMDH 只能给堆块与大小，栈要靠 WPA/PerfView GUI 或本工程 `etlstack`（见 02 / 05 篇）。**
2. 换其它 Windows 版本（例如 Win10）重跑，是否仍然 full —— 本轮只测了 Win11 26300。
3. 栈可用之后，两次日志差分的 `Total increase` 与 `Get-Process` 的 `PrivateMemorySize64` 增量做**定量对照**，量化“UMDH 能解释多少比例的 1 GB”。
4. `umdh -p:PID -f:log.txt` 在**非管理员**下是否被拒（官方说会拒绝访问）；确认脚本的退出码 4 / 5 分支能被正确触发。

---

## 7. 离线复用清单

### A. 文件准备

- [ ] `Debugging Tools for Windows` 安装包（或整包 Windows SDK）→ 目标机安装后确认 `Debuggers\x64\umdh.exe`、`Debuggers\x64\gflags.exe` 存在
- [ ] 被测应用的 **PDB**（`multipage_harness.pdb` 或你自己的 exe 的 pdb）
- [ ] **`ntdll.pdb`**（对应抓日志机器的 Windows 版本）
- [ ] 本仓库的 `scripts\tools\04_umdh_diff.ps1`、`scripts\tools\umdh_stack_diff.py`、`scripts\tools\_common.ps1`
- [ ] `python.exe`（跑聚合器用，3.10+ 即可）

### B. 目录准备

- [ ] `C:\Symbols\App`（放应用 PDB）
- [ ] `C:\Symbols\Win`（放 ntdll / kernel32 等系统 PDB，**版本必须与抓日志机一致**）
- [ ] `C:\out`（日志落盘；UMDH 日志可能很大，1 GB 进程的日志可达数百 MB）

### C. 环境变量

- [ ] `_NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win`（**不写任何 `srv*`**，保证完全不联网）
- [ ] `OANOCACHE=1`（**必须在启动被测程序之前**设置）

### D. 执行前检查

- [ ] 会话是**管理员**（`whoami /groups | findstr S-1-5-32-544`）
- [ ] `umdh.exe` 与目标程序**同架构**
- [ ] 磁盘剩余空间足够（两次日志 + 差分文件）
- [ ] 抓日志机与分析机**不是同一台**时，分析机的符号目录是**拷贝过来的、与抓日志机同版本**的

### E. 执行后清理（必做）

- [ ] `gflags /i <exe> -ust`（或 `04_umdh_diff.ps1` 默认已清）
- [ ] 确认 `HKLM\...\Image File Execution Options\<exe>` 下没有残留的 `GlobalFlag`

### F. 结果归档

- [ ] `logA_*.txt` / `logB_*.txt`（原始日志）
- [ ] `compare_*.txt`（官方差分）
- [ ] `umdh_diff_*.md` / `*.json`（本地按栈聚合）
- [ ] 记录当时的 `PrivateUsage` 数值，用于与 `Total increase` 对照
