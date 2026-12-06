# 08. PageHeap 与完整页堆（越界写取证）  (P3)

> **定位**：回答“这块内存**有没有被写坏**”，**不**回答“这 1 GB 去了哪”。它是第 04 / 05 / 06 篇的**对照手段**：如果页堆验证干净，就可以排除“堆损坏导致内存膨胀”这一支。
> **配套封装脚本**：`scripts/tools/08_pageheap.ps1`
> **命令依据**：[docs/reference/official-tool-commands.md](../reference/official-tool-commands.md) 第 3 节（gflags 与 PageHeap）、第 1 节（`!heap`）。
> **本机环境**：Windows 11 家庭版 10.0.26300 x64，**非管理员**。

---

## 1. 这一招能回答什么问题

### 能回答

- **“是谁把堆块写坏了？”** 完整页堆会在每个堆块前后加**不可访问的哨兵页**，越界写**立刻**变成访问违例，崩溃信息里带**分配点调用栈**。
- **“标准页堆有没有被破坏？”** 标准（Light）页堆在**释放时**才发现尾部填充模式被破坏 → 通常表现为 free 时崩溃或被终止。
- **“1 GB 的增长是不是内存损坏导致的？”** 页堆验证干净 → 排除这一支；页堆报错 → 找到真正的 bug，1 GB 增长很可能只是它的**后果**。
- **“完整页堆开着时内存涨了多少？”** 页堆会让提交量放大（Full 模式每个块多占一整页）→ 顺带量化“放大倍率”。
- **“这个 exe 身上挂了哪些调试标志？”** `gflags /i <exe>`（不带标志）会显示该映像当前的标志位。

### 不能回答

- ❌ **不回答“内存多了”。** 页堆是**正确性**工具，不是**容量**工具。
- ❌ **对裸 `VirtualAlloc` 无效。** PageHeap 只作用于 **Windows 堆（ntdll heap）**。
- ❌ **运行中开启不生效。** 必须在映像**启动前**开启；运行中关闭也要等进程重启才真正停止。
- ❌ **重启系统不能用来关闭它。** 官方明确：重启系统只能重新初始化，不能关闭页堆验证。

### 与自研主线的分工

| 问题 | 工具 |
| --- | --- |
| 这 1 GB 是堆还是裸分配 | `memvad`（地址视角） |
| 谁分配的 | UMDH（第 04 篇）/ ETW（第 05 篇）/ `memtrack` |
| **是不是被写坏了** | **PageHeap（本篇）** / AppVerifier（第 06 篇） |

---

## 2. 前置条件

### 工具

| 工具 | 路径 | 说明 |
| --- | --- | --- |
| `gflags.exe` | `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe`（另有 `...\Debuggers\x64\gflags\`） | Debugging Tools for Windows 组件；**PageHeap 的功能已并入 GFlags**，没有独立的 `pageheap.exe` |
| `cdb.exe` / `windbg.exe` | `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\` | 用来看 `VERIFIER STOP` 中断与 `!heap -p` 信息 |
| 调试器（看事件日志） | 任意 | 无调试器时页堆违规表现为**应用崩溃** |

### 权限

- 官方《GFlags》原文：“To use most GFlags features, such as setting flags in the registry or in kernel mode, or enabling page heap verification, you must be a member of the **Administrators** group” → **需要管理员**。
- `scripts/tools/08_pageheap.ps1` 里有硬检查：`if (-not (Test-Admin)) { exit 2 }`。

### 官方警告

> 官方：“Incorrect use of the GFlags tool can degrade system performance or prevent Windows from starting.”
> 官方对 Full page heap 的警告：“can cause system memory shortages”。

### 其他前置条件

- **必须在目标映像启动前开启**（`/i` 与 `/p /enable` 都一样）。
- 完整页堆**必须在调试器下运行**才能拿到中断与分配栈。
- 目标程序架构不限（gflags 是注册表级设置），但调试器必须与目标同架构。

### 本机现状（✅ 只读核实，2026-12-06）

| 项 | 结果 |
| --- | --- |
| `gflags.exe` | ❌ 不存在 |
| `cdb.exe` / `windbg.exe` | ❌ 不存在 |
| `C:\Program Files (x86)\Windows Kits\10\Debuggers` | ❌ 目录不存在 |
| 管理员 | ❌ 否 |
| `appverif.exe` | ✅ 存在（第 06 篇用） |

→ **本机无法实测任何一条 `gflags` 命令**（工具缺失 + 非管理员）。

---

## 3. 操作步骤

### 3.1 封装脚本

```powershell
# 开启标准页堆 (Light)
powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe

# 开启完整页堆 (Full)
powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Full

# 查看该 exe 当前的 IFEO 值 / 已开启的页堆
powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Show

# 关闭 (两种页堆都清)
powershell -ExecutionPolicy Bypass -File scripts\tools\08_pageheap.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -Disable
```

脚本读写的注册表位置（源码原文）：

```text
HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\<exe 文件名>
```

### 3.2 底层原始命令（cmd）—— 官方《GFlags Commands》完整语法

```text
gflags /r [{+ | -}Flag [{+ | -}Flag...]]
gflags /k [{+ | -}Flag [{+ | -}Flag...]]
gflags /i ImageFile [{+ | -}Flag [{+ | -}Flag...]]
gflags /i ImageFile /tracedb SizeInMB
gflags {/r | /k} {+ | -}spp {PoolTag | 0xSize}
gflags {/ro | /ko} [/p] [/i ImageFile | /t PoolTag;[PoolTag...]]
gflags {/ro | /ko} /d
gflags /p /enable ImageFile  [ /full [/backwards] | /random Probability | /size SizeStart SizeEnd | /address AddressStart AddressEnd | /dlls DLL [DLL...] ]
     [/debug ["DebuggerCommand"] | /kdebug] [/unaligned] [/notraces] [/fault Rate [TimeOut]] [/leaks] [/protect] [/no_sync] [/no_lock_checks]
gflags /p [/disable ImageFile]  [/?]
gflags /?
```

### 3.3 开关页堆（官方原文写法）

```cmd
:: 标准 page heap (所有进程)
gflags /r +hpa
gflags /k +hpa

:: 标准 page heap (单个进程)
gflags /p /enable myapp.exe

:: 完整页堆 Full page heap (单个进程) —— 三种等价写法
gflags /p /enable myapp.exe /full
gflags /i myapp.exe +hpa
gflags /i myapp.exe +02000000

:: 关闭 (三种等价写法)
gflags /p /disable myapp.exe
gflags /i myapp.exe -hpa
gflags /i myapp.exe -02000000
```

### 3.4 底层原始命令（PowerShell）

```powershell
$gflags = 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\gflags.exe'
$exe    = 'D:\test\Shining_QT\build\bin\multipage_harness.exe'

# 1) 标准页堆
& $gflags /i $exe +hpa

# 2) 完整页堆
& $gflags /p /enable $exe /full

# 3) 查看已开启页堆的映像列表
& $gflags /p

# 4) 查看该映像当前标志
& $gflags /i $exe

# 5) 关闭 (最彻底)
& $gflags /p /disable $exe
& $gflags /i $exe -hpa

# 6) 读 IFEO 注册表项 (与 08_pageheap.ps1 -Show 同样的路径)
$ifeo = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\' + [IO.Path]::GetFileName($exe)
Get-ItemProperty $ifeo | Format-List
```

### 3.5 调试器侧：看页堆违规

```cmd
:: 在调试器下跑目标程序, 页堆违规会中断
cdb -y "C:\Symbols\App;C:\Symbols\Win" -c "!heap -p -all; q" C:\path\to\app.exe
```

调试器内常用命令（依据官方《!heap》）：

```text
!heap -p                    :: 列出所有 page heap
!heap -p -h <Handle>       :: 指定 page heap 句柄的详细信息
!heap -p -a <Address>     :: 找包含该地址的 page heap 块 (偏移 / 是否已分配 / 附带栈回溯)
!heap -p -all             :: 所有 page heap 的详细信息
!heap -p -?                :: page heap 帮助 (含堆块示意图)
!heap -p -fi [Traces]     :: 最近的 fault injection 栈
!heap -stat                :: 堆使用统计 (Allocated / Free)
```

> ❌ **`!heap -p -stats` 不是有效写法。** `-p` 是 **page heap** 选项组，**不是**“用户态分配点跟踪”；统计要用 `!heap -stat`（或 `!heap -s`）。

### 3.6 无调试器时：查事件日志

```cmd
:: 应用程序日志里的崩溃条目
wevtutil qe Application /c:50 /rd:true /f:text

:: 只看 Application Error 来源
wevtutil qe Application /q:"*[System[Provider[@Name='Application Error']]]" /c:20 /rd:true /f:text
```

```powershell
Get-WinEvent -FilterHashtable @{ LogName='Application'; ProviderName='Application Error' } -MaxEvents 20 |
  Select-Object TimeCreated, Id, Message | Format-List
```


---

## 4. 输出判读

### 4.1 在调试器下：VERIFIER STOP（官方 Example 12 原文）

```text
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

- `VERIFIER STOP 00000008` = **尾部填充模式被破坏**（corrupted suffix pattern）—— 这正是“越界写”的签名。
- 四个字段的含义：**Heap handle**（堆句柄）/ **Heap block**（出问题的块地址）/ **Block size**（块大小）/ 第四行是偏移。
- 之后用 `kb` 看栈 → **写入者**；用 `!heap -p -a <Heap block>` 看**分配点**。

### 4.2 应用自身的确认行（官方 Example 12 原文）

```text
pheap-buggy.exe: page heap enabled with flags (traces )
```

- `traces` = **标准**页堆已开启；`full traces` = **完整**页堆已开启。
- **这行是“页堆真的生效了”的自证**——看到它才说明该 exe 确实带着页堆标志在跑。

### 4.3 验证是否生效

```cmd
gflags /p
```

官方示例输出中，`traces` 表示**标准**页堆已开启，`full traces` 表示**完整**页堆已开启。
### 4.4 判读清单

| 看到什么 | 结论 |
| --- | --- |
| 调试器在 `ntdll!DbgBreakPoint` 停下，且打印 `VERIFIER STOP ... corrupted suffix pattern` | ✅ **抓到越界写** → 看 `kb` 找写入者，看 `!heap -p -a` 找分配者 |
| stdout 出现 `page heap enabled with flags (traces )` / `(full traces )` | ✅ 页堆已生效 |
| stdout **没有**这行 | ❌ 页堆没生效 → 确认 gflags 是否写成功、程序是否在开启**之后**才启动 |
| `gflags /p` 列表里没有该 exe | ❌ 页堆没挂上，或已经被 `/p /disable` 清掉 |
| 进程跑完没崩、事件日志也没有 Application Error | ✅ （标准页堆**不代表**没越界——它只在**释放时**才发现） |
| 提交量比平时大很多 | ⚠️ **正常现象**（完整页堆每个块多占一整页），不是泄漏 |

### 4.5 从输出落到“哪个函数在分配 / 哪个函数写坏了”

1. `VERIFIER STOP` 给出 **Heap block** 地址。
2. 调试器里 `!heap -p -a <Heap block>` → 给出该块的偏移、是否已分配/已释放，并**附带分配点栈回溯**（可用时）。
3. `kb` → **写入者**的栈。
4. 归类模块名：`Qt6Gui!` → Qt 侧；自己 exe 的符号 → 自己的代码。
5. 修复后重测 1 GB 增长：**如果增长随之消失**，说明 1 GB 是损坏的后果而不是原因。

---

## 5. 局限与坑

### 官方文档明确写的限制

- **全部需要管理员。**
- `gflags /r +hpa` **全系统**生效，用完立刻 `gflags /r -hpa` 关掉（官方警告 Full page heap “can cause system memory shortages”）。
- `gflags /k` 只对**此命令之后新启动的进程**生效。
- `gflags /i` 只对**新实例**生效，必须重启被测程序。
- **PageHeap 必须在映像启动前开启才生效；运行中开启不生效；运行中关闭也要等进程重启才真正停止；重启系统不能用来关闭它。**
- PageHeap 只作用于 **Windows 堆（ntdll heap）**，对 `VirtualAlloc` 裸分配无效。
- ⚠️ 官方明确：**“不能在运行中的进程上启用”**（AppVerifier 同理）。
- `!heap -p ...` 要求目标进程**启动前**就开启了页堆，运行中开不生效。
- `!heap -p -t/-tc/-ts`（heavy heap users 的栈）**仅 Windows XP 支持**；之后的系统改用 UMDH（第 04 篇）。
- `!heap -a` 等价 `-h -f -m`，在 1 GB 级进程上可能跑到**分钟级**。

### ❌ 与常见说法不符（本篇已逐条核对官方文档）

| 流传写法 | 官方事实 |
| --- | --- |
| `gflags /p <exe> +hpa` | **无效语法**。`/p` 是“**page heap 验证选项组**”的入口，`/p` 后必须跟 `/enable` 或 `/disable`；`+hpa` 是**映像级标志**，要用 `/i` |
| `gflags /p /enable myapp.exe` = 完整页堆 | 这是**标准页堆**；完整页堆要加 `/full`：`gflags /p /enable myapp.exe /full` |
| `pageheap.exe` 是独立工具 | 没有独立可执行文件。**PageHeap 的功能已并入 GFlags** |
| `!heap -p -stats` | 无效。统计用 `!heap -stat`（或 `!heap -s`） |

### 本工程预研时实际踩到的坑

1. **不要手工去删注册表值。** 官方 Example 11 原文：“When using the **/debug** or **/kdebug** parameters, use the **/p /disable** parameters to turn off the page heap verification (not the **/i -hpa** parameters). The **/p /disable** parameters disable page heap verification and **delete registry entries that the debugger reads**.”
   → `/p /disable` 不只是清标志位，还会**删除调试器读取的注册表条目**；手工删除不完成这一步，会留下不一致的残留状态。
   → 官方对 `/p /disable` 的定义：“This command is equivalent to turning off the Enable page heap (hpa) flag for a process (`gflags /i ImageFile -hpa`). You can use the commands interchangeably.”
2. **`+ust` 与 `+hpa` 是两个不同的标志位，可以共存，但开销叠加。** 官方没有任何“互斥”说明；两者写进同一个映像的 IFEO 注册表项，互不冲突。但**同时开启会叠加开销**（页堆让每次分配多占内存，Full 模式多占一整页；`+ust` 让每次分配都抓一次栈）。用于 1 GB 级排查时**建议分两次跑**（先 `+ust` 找“谁在分配”，再 `+hpa` 找“谁写坏了”）。
3. **封装脚本 `-Disable` 同时执行了两条命令**（`gflags /p /disable <exe>` + `gflags /i <exe> -hpa`），这是**正确的**：前者清注册表项，后者清标志位，两者都做才干净。
4. **`gflags` 不带任何参数运行会打开图形界面**——在脚本里误用会**挂起**而不是报错。命令行一律带 `/i` / `/p` / `/r` / `/k`。
5. **没有调试器时，标准页堆的越界写不一定立刻崩**——它在**释放时**才检查尾部填充模式。表现为“free 的时候崩”，容易被误判成随机崩溃。
6. **AppVerifier 日志是页堆违规的另一条记录路径**（`%USERPROFILE%\AppVerifierLogs`），与事件日志并存，两边都要看（第 06 篇）。

---

## 6. 本次预研的验证结果


### ✅【已实测】—— 本轮（2026-12-06，管理员）

> 第 2 节"本机现状"是上一轮非管理员环境下的只读核实结果, 本轮已变(管理员权限, 并已安装 Debugging Tools for Windows)。
> 本轮新增的行标 **（本轮）**。

| 验证项 | 方法 | 结果 |
| --- | --- | --- |
| `gflags.exe` 是否可用（上一轮） | `Get-Command gflags.exe` | ❌ 不在 PATH；**本轮已安装**，见下 |
| Debugging Tools 是否安装（上一轮） | `Test-Path '...\Windows Kits\10\Debuggers'` | ❌ 目录不存在；**本轮已安装**，见下 |
| `cdb.exe` / `windbg.exe`（上一轮） | `Get-Command` | ❌ 不存在；**本轮已安装**，见下 |
| 管理员（上一轮） | `WindowsPrincipal.IsInRole(Administrator)` | ❌ False；**本轮已是管理员** |
| 封装脚本的权限门禁 | 读 `08_pageheap.ps1` 源码 | ✅ `Test-Admin` 检查（退出码 2）；`Find-Tool 'gflags.exe'` 检查（退出码 1） |
| 封装脚本的命令拼装 | 读源码 | ✅ 标准页堆用 `& $gflags /i $exe +hpa`；完整页堆用 `& $gflags /p /enable $exe /full`；关闭用 `/p /disable` + `/i -hpa` —— **与官方写法一致** |
| 封装脚本的 IFEO 读取路径 | 读源码 | ✅ `HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\<exe 文件名>` |
| **Debugging Tools 安装（本轮）** | `winsdksetup.exe /q /features OptionId.WindowsDesktopDebuggers /ceip off /norestart` | ✅ **rc=0**; 落地 `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\`(`gflags.exe` / `cdb.exe` / `windbg.exe` 等) |
| **`gflags /i heapbug.exe +hpa`（本轮）** | — | ✅ 输出 `hpa - Enable page heap`, GlobalFlag = **0x02000000** |
| **越界写是否复现（本轮）** | cdb 下跑 heapbug `overflow` | ✅ **已复现**, 抓到栈 `heapbug!do_overflow+0x68` |
| **重复释放（本轮）** | cdb 下跑 heapbug `doublefree` | ✅ `VERIFIER STOP 0000000000000007: pid 0x93E8: block already freed` + `000002490B771000 : Heap handle` / `000002490B77ABC8 : Heap block` / `0000000000000080 : Block size` / `This verifier stop is not continuable. Process will be terminated` + 栈 `ntdll!RtlDebugFreeHeap+0x37` → `heapbug!do_doublefree+0xa3` |
| **use-after-free（本轮）** | cdb 下跑 heapbug `uaf` | ✅ 抓到栈 `heapbug!do_uaf+0xa0` |
| **坑: cdb 首次断点不在违规处（本轮）** | — | ⚠️ cdb 启动时先断在 `ntdll!LdrpDoDebuggerBreak`(verifier.dll 初始化), **必须先 `g`** 才能到违规点 → `-c "g; .echo ===BREAK_HERE===; k; .echo ===END===; q"` |
| **堆违规触发器（本轮）** | `src\tools\heapbug\heapbug.cpp` | ✅ 新增, 模式 `overflow` / `doublefree` / `uaf` / `leak` / `loop <ms>` / `--list`, 已接入 CMakeLists(`/MT` 静态 CRT、`/utf-8 /W4 /permissive- /Zi` + `/DEBUG`)。**坑**: 必须用 `GetProcessHeap()` 的**默认进程堆** —— PageHeap 只接管默认堆, 用 `HeapCreate` 私有堆时 **PageHeap 明明 enabled 但越界写完全没被检测**; 另一个坑是漏 `#include <stdlib.h>` 导致 `atoi` 未声明、编译失败, 跑起来的还是旧二进制 |

证据: `results\pageheap\{ph_overflow.txt, ph_doublefree.txt, ph_uaf.txt}`

### 📄【依据官方文档，未在本机实测】

- `gflags /i <exe> -hpa` / `+02000000` / `-02000000` 的实际输出（本轮只测了 `+hpa`）。
- `gflags /p /enable <exe> /full` 与 `gflags /p /disable <exe>` 的实际输出。
- `gflags /p` 列表里 `traces` / `full traces` 的确切排版（参考文档 B5 仍是未核实项）。
- 应用自身打印的 `page heap enabled with flags (traces )` / `(full traces )` 实际格式。
- `VERIFIER STOP 00000008: corrupted suffix pattern` 的实际输出格式（官方 Example 12 的原文格式）。
- **页堆违规在无调试器时具体写哪个事件日志 / 事件 ID**（参考文档 B4 仍未核实——官方示例只覆盖“调试器下中断”这一条路径）。
- `!heap -p -a <地址>` 的实际输出排版（参考文档 B1）。

### ⚠️【仍需…验证】

1. `gflags /p /enable <exe> /full` 写 IFEO 后，**重启目标程序**，确认 stdout 出现 `page heap enabled with flags (full traces )`。
2. `gflags /p` 的列表里该 exe 是否显示 `full traces`。
3. **本工程的目标程序在完整页堆下能不能跑起来**——Qt/QML 加载大图时的提交量会放大多少倍（官方只说“显著”，没给数字）。
4. **无调试器**时跑同一个越界，确认是否真的在 **Application 日志**留下 “Application Error” / WER 条目，并记录**具体事件 ID**（补齐参考文档 B4）。
5. `gflags /p /disable <exe>` 之后，确认 **IFEO 注册表项被删除**（不是只清了标志位）。
6. `+ust`（第 04 篇）与 `+hpa`（本篇）**分两次跑**的对比：各自的开销量级，以及哪一次先给出可行动结论。
7. 页堆与 AppVerifier（第 06 篇 `-enable Heaps`）在同一个 bug 上**结论是否一致**——本轮两边各自复现了越界与重复释放, 但**没有做逐条对照**。
8. `!heap -p -a <地址>` 在完整页堆下的实际输出排版。

---

## 7. 离线复用清单

### A. 工具

- [ ] Debugging Tools for Windows（提供 `gflags.exe` + `cdb.exe`）→ `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\`
- [ ] **32 位目标**另需 `Debuggers\x86\cdb.exe`（同架构原则）
- [ ] 被测应用的 PDB
- [ ] 本仓库的 `scripts\tools\08_pageheap.ps1`

### B. 目录

- [ ] `C:\Symbols\App`、`C:\Symbols\Win`（符号目录；离线**不写 `srv*`**）
- [ ] `C:\out`（调试器日志落盘：`-logo "C:\out\heap.txt"`）

### C. 环境变量

- [ ] `_NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win`

### D. 执行前检查

- [ ] 会话是**管理员**
- [ ] 磁盘/内存余量足够（Full 页堆会放大提交量，官方警告可能 “cause system memory shortages”）
- [ ] **目标程序当前没有运行**（页堆必须启动前开启）
- [ ] 调试器就位（`cdb.exe` 路径确认）
- [ ] 计划好顺序：**先 `+ust` 找“谁在分配”，再 `+hpa` 找“谁写坏了”**（不要同时开）
- [ ] 如果用了 `gflags /r +hpa`（全系统），**确认记得关**

### E. 执行后清理（必做）

- [ ] `gflags /p /disable <exe>`（最彻底：清标志 + 删注册表项）
- [ ] `gflags /i <exe> -hpa`（再清一次标志位，与上一步等价，互换即可）
- [ ] `gflags /r -hpa`（**如果**动过系统级开关）
- [ ] 用 `gflags /p` 复核列表里已经没有该 exe
- [ ] 检查 IFEO：`Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\<exe>'` → 应无残留

### F. 结果归档

- [ ] 调试器日志（`VERIFIER STOP` 段 + `kb` 栈 + `!heap -p -a` 输出）
- [ ] 应用 stdout/stderr 里 `page heap enabled with flags (...)` 那一行
- [ ] 事件日志查询结果（Application / Application Error / WER）
- [ ] `%USERPROFILE%\AppVerifierLogs`（若同时跑了 AppVerifier）
- [ ] 结论：**是否存在堆损坏**（是/否）+ 损坏点的分配栈与写入栈
- [ ] 页堆下的**提交量放大倍率**实测值（用于解释“为什么开页堆后内存涨了”）
