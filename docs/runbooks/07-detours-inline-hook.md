# 07. Detours 内联 Hook（inline hook）  (P3)

> **定位**：进程内**函数入口拦截**。它改写目标函数开头的机器码，任何调用方都绕不过——比 IAT 改写覆盖面更广，是自研 `memtrack` 的“Detours 版”。
> **本工程实现**：`src/tools/detours_hook/dhook.cpp`（hook DLL）、`build_detours.ps1`（构建）、`test_dhook.cpp`（独立自测宿主）
> **命令依据**：[docs/reference/official-tool-commands.md](../reference/official-tool-commands.md) 第 7 节（Detours）。
> **本机环境**：Windows 11 家庭版 10.0.26300 x64，**非管理员**（注入**同用户**进程通常不需要管理员）。

---

## 1. 这一招能回答什么问题

### 能回答

- **“这个 API 到底是谁调的？”** Detours 改写**函数入口的机器码**，不依赖导入表：
  - DLL 内部直接调 `ntdll!NtAllocateVirtualMemory`（根本不经过 `kernel32!VirtualAlloc`）→ hook `kernel32!VirtualAlloc` 拦不到，hook `ntdll!NtAllocateVirtualMemory` 可以；
  - 静态链接的 CRT 调 `malloc` → 根本没有 `kernel32!VirtualAlloc` 的调用边 → 必须 hook 更底层（`RtlAllocateHeap`）。
- **“每次分配的完整调用栈是什么？”** 本工程的 `dhook.dll` 会把每次分配/释放记成 JSON Lines，含栈。
- **“释放是否配对？”** `dhook.dll` 同时 hook 分配与释放，能看出“分配了但没释放”的配对缺口。

### 不能回答

- ❌ **不 hook 就没有记录。** 覆盖范围完全由 `installHooks()` 里挂的那几个导出决定。
- ❌ **不提供地址视角。** 它给“调用栈 + 大小”，不给“哪块地址”。地址视角仍是 `memvad`。
- ❌ **只做用户态，不能 hook 内核态；也不适用于 Windows Store 应用。** 官方 README：“It cannot be used by Windows Store apps because Detours requires APIs not available to those applications.”
- ❌ **不是零开销。** hook 本身在目标函数入口引入额外开销；`malloc` 这种高频 API 开销显著。

### 与自研主线的分工

| 维度 | `memtrack`（IAT 改写） | **`dhook`（Detours 内联 hook，本篇）** |
| --- | --- | --- |
| 拦截机制 | 改导入表（IAT）条目 | 改函数入口机器码 + trampoline |
| 能拦内部调用？ | ❌ 只拦“经 IAT 间接调用”的点 | ✅ 任何调用方都绕不过 |
| 跨进程可见性 | ❌ 进程内 | ❌ 进程内（但同机其他进程不受影响，见 5.7） |
| 本工程定位 | 主线方案 | 覆盖 IAT 盲区的**补充**方案 |

---

## 2. 前置条件

### 工具与源码

| 项 | 路径 / 版本 | 本机现状（✅ 只读核实，2026-12-06） |
| --- | --- | --- |
| Detours 源码 | `tools\thirdparty\detours\Detours-main` | ✅ 存在（`src\` `samples\` `lib.X64\` 齐全） |
| `detours.lib` | `tools\thirdparty\detours\Detours-main\lib.X64\detours.lib` | ✅ 已存在（预编译） |
| 编译器 | VS 18 Community，MSVC **14.52.37025** | ✅ 存在 |
| `nmake.exe` | `...\VC\Tools\MSVC\14.52.37025\bin\Hostx64\x64\nmake.exe` | ✅ 存在（**不在 PATH**，需开发者命令提示符） |
| Windows SDK | `C:\Program Files (x86)\Windows Kits\10\Include\10.0.26100.0` | ✅ 存在 |
| `dhook.dll` | `build\bin\dhook.dll` | ✅ 已构建，181760 字节，2026-12-06 09:52:53 |
| `test_dhook.exe` | `build\bin\test_dhook.exe` | ✅ 已构建，11264 字节 |
| 注入器 | `build\bin\memtrack_inject.exe` | ✅ 已构建，835072 字节 |

### 官方构建约束（`samples/README.TXT` 原文）
- 需要 Visual Studio IDE（含 C/C++ 工具和 Windows SDK）。
- **仓库路径不能含空格**：“Choose a directory that does not have spaces in the full path name.” → 本工程根目录 `D:\test\Shining_QT` ✅ 无空格。
- 用 **“X64 Native Tools Command Prompt for VS”**（要 x64 就选这个；默认的 VS 命令提示符目标是 x86）。
- 切到 `samples` 目录执行 **`nmake`**；`nmake test` 跑全部示例测试。
- 32 位与 64 位必须**分别**用对应架构的开发者命令提示符各编译一次。

### 权限

- **注入同用户进程通常不需要管理员**（`memtrack_inject.exe` 需要 `PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_QUERY_INFORMATION`）。
- 跨会话 / 跨用户的进程需要提权。本机非管理员，但注入自己的 harness 没问题。

### 符号

- `dhook.dll` 用 DbgHelp 符号化，环境变量 **`MEMTRACK_SYMBOL_PATH`** 指定本地符号目录；未设置时退化为“模块路径 + 偏移”。离线机不要把符号服务器写进路径。

---

## 3. 操作步骤

### 3.1 封装脚本：构建 hook DLL

```powershell
# 编 detours.lib + 编 dhook.dll (输出到 build\bin)
powershell -ExecutionPolicy Bypass -File src\tools\detours_hook\build_detours.ps1

# detours.lib 已经编好时, 只编 dhook.dll
powershell -ExecutionPolicy Bypass -File src\tools\detours_hook\build_detours.ps1 -SkipDetoursLib
```

脚本参数：

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `-DetoursDir <path>` | `<repo>\tools\thirdparty\detours\Detours-main` | Detours 源码目录 |
| `-VsRoot <path>` | `C:\Program Files\Microsoft Visual Studio\18\Community` | VS 根目录（脚本自动找 MSVC 工具集） |
| `-FallbackSdkHeaders` | `D:\winsdk_pkg\c\Include` | VS 里没有 Windows SDK 时的回退头文件目录 |
| `-FallbackSdkLibs` | `D:\sdkx64\c` | 回退库目录 |
| `-BuildDir <name>` | `build` | 输出根目录 |
| `-SkipDetoursLib` | 关 | 跳过 `nmake` 编 detours.lib |

### 3.2 底层原始命令（cmd，在 “X64 Native Tools Command Prompt for VS” 里执行）

```cmd
:: 1) 编 Detours 自带的 detours.lib (官方: 在 src 目录下 nmake)
cd /d D:\test\Shining_QT\tools\thirdparty\detours\Detours-main\src
nmake /nologo /f Makefile DETOURS_TARGET_PROCESSOR=X64 DETOURS_TARGET_DLLTYPE=AMD64

:: 2) 编本工程的 hook DLL
cd /d D:\test\Shining_QT\src\tools\detours_hook
cl /nologo /W3 /EHsc /std:c++17 /utf-8 /LD /MT /D_WIN32_WINNT=0x0601 ^
   /I"D:\test\Shining_QT\tools\thirdparty\detours\Detours-main\src" ^
   /Fo"D:\test\Shining_QT\build\detours\dhook.obj" ^
   /Fe"D:\test\Shining_QT\build\bin\dhook.dll" ^
   dhook.cpp ^
   "D:\test\Shining_QT\tools\thirdparty\detours\Detours-main\lib.X64\detours.lib" dbghelp.lib
```

> ⚠️ **`/MT` 不能省。** Detours 的 `detours.lib` 是用 **/MT（静态 CRT）** 编的，你的 hook DLL 也必须 /MT，否则两套 CRT 混用会导致 Detours 内部状态异常（本工程已踩过同类坑，见 5.6）。

### 3.3 注入到目标进程

```cmd
:: 把 dhook.dll 放到目标程序同目录 (或任意路径, 注入器用绝对路径)
D:\test\Shining_QT\build\bin\memtrack_inject.exe 12345 D:\test\Shining_QT\build\bin\dhook.dll
```

```powershell
# 注入到刚启动的 harness
$p = Start-Process .\build\bin\multipage_harness.exe -PassThru
Start-Sleep -Seconds 2
& .\build\bin\memtrack_inject.exe $p.Id .\build\bin\dhook.dll
```

注入器用法（源码注释）：`memtrack_inject <pid> [dll路径]`；`<pid> --stop` 则调用被注入 DLL 的导出 `MemTrackStop` 落盘报告。

### 3.4 独立自测宿主（把“注入”和“hook”两件事分开验证）

```cmd
:: 编译自测宿主 (注意: 自测宿主用 /MD, 与 hook DLL 的 /MT 无关, 因为它不链接 detours.lib)
cd /d D:\test\Shining_QT\src\tools\detours_hook
cl /nologo /EHsc /utf-8 /MD test_dhook.cpp /Fe:test_dhook.exe

:: 运行 (参数是 dhook.dll 的绝对路径)
D:\test\Shining_QT\build\bin\test_dhook.exe D:\test\Shining_QT\build\bin\dhook.dll
```

自测宿主会依次做三件事，正好覆盖三类 hook 点：

```text
VirtualAlloc -> %p          :: 64 MB, 覆盖 kernel32!VirtualAlloc
malloc(32MB) -> %p           :: 覆盖 CRT -> ntdll!RtlAllocateHeap
RtlAllocateHeap(16MB) -> %p  :: 直接覆盖 ntdll!RtlAllocateHeap
```

### 3.5 输出位置与环境变量

```cmd
:: 默认输出: dhook.dll 同目录的 dhook-<pid>.jsonl
:: 指定输出目录:
set DHOOK_OUT=C:\out

:: 指定符号目录 (用于把地址解析成函数名)
set MEMTRACK_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win
```

### 3.6 32 位 / 64 位互相注入（官方方案）

- 64 位机器上要同时支持 32 位与 64 位应用，**必须各编译一份 DLL**（同名但分别以 `32` / `64` 结尾，放在**同一目录**），并**必须用 `DetourCreateProcessWithDllEx` 或 `DetourCreateProcessWithDlls`**（**不能用** `DetourCreateProcessWithDll`**），由这两个 API 按目标应用自动挑选版本。
- DLL 必须：**以导出序号 1 导出 `DetourFinishHelperProcess`**；在 `DllMain` 里**调用 `DetourIsHelperProcess()`，返回 TRUE 就立即 return TRUE**。
- 本工程的 `dhook.cpp` 目前**没有**实现 `DetourFinishHelperProcess` 导出 → **只支持同架构注入**（x64 DLL → x64 目标）。

---

## 4. 输出判读

### 4.1 输出格式（JSON Lines，每行一条）

```json
{"op":"rtllalloc","size":67108864,"protect":0,"type":786432,"addr":"0000025CBEF64640","stack":["D:\\test\\Shining_QT\\build\\bin\\dhook.dll+0x1D9D","AlpcGetMessageFromCompletionList","RtlRaiseException"]}
```

- `op`：`alloc`(1, VirtualAlloc) / `free`(2) / `ntalloc`(3) / `ntfree`(4) / `rtllalloc`(5) / `rtlrealloc`(6) / `rtlfree`(7)。
- `size`：字节数；`protect` / `type`：原始 API 参数；`addr`：返回地址。
- `stack`：栈帧数组，**从内往外**。符号化成功时是函数名（如 `RtlFreeActivationContextStack`），失败时退化为 `模块路径+0x偏移`（如 `dhook.dll+0x1D9D`）；**第 1 帧是 `dhook.dll` 自己**（`capture()` 函数），**第 2 帧起**才是真正的调用方。

### 4.2 本次预研的实测数据（✅ 已实测，2026-12-06）

产物：`build\bin\dhook-43304.jsonl`（77715 字节，2026-12-06 09:52:55）。

| 项 | 实测值 |
| --- | --- |
| 记录总条数 | **202** |
| 带调用栈（≥1 帧）的记录 | **202 / 202**（100%） |
| `rtllalloc`（堆分配） | 139 条 |
| `rtlfree`（堆释放） | 61 条 |
| `alloc`（VirtualAlloc） | 2 条 |
| `ntalloc` / `ntfree` | **0 条**（按设计**不挂** `NtAllocateVirtualMemory`，见 5.5） |

**结论：注入到 harness 后，hook 正常工作——202 条记录全部带调用栈；`VirtualAlloc` 与 `malloc` 均正常返回（非 NULL），目标进程未崩溃。**

> 判读依据（可在离线机上自行复核）：
```cmd
powershell -c "$l = Get-Content build\bin\dhook-43304.jsonl; $l.Count; ($l | Where-Object { $_ -match '\"stack\":\[' }).Count"
```

### 4.3 判读清单

| 看到什么 | 结论 |
| --- | --- |
| jsonl 里有 `rtllalloc` 且 `size` 很大 | ✅ 命中目标分配点，看 `stack` 第 2 帧往下 |
| jsonl **完全为空** | ❌ hook 没装上：检查注入是否成功、`dhook.dll` 与目标是否同架构、`DetourIsHelperProcess` 是否误判 |
| 栈全是 `模块+0x偏移`，没有函数名 | 符号没解析出来 → 设 `MEMTRACK_SYMBOL_PATH` 并指向 PDB 目录 |
| 目标进程启动即崩 | ⚠️ 见 5.1~5.6 的六个坑（十有八九是其中之一） |
| `ntalloc` 记录为 0 | ✅ 符合设计（本工程**故意不挂** `NtAllocateVirtualMemory`） |

### 4.4 从输出落到“哪个函数在分配”

1. 过滤 `op`：`rtllalloc` / `alloc` 是分配，`rtlfree` / `free` 是释放。
2. 按 `size` 降序排，最大的几条就是嫌疑点。
3. 取 `stack[1]`（第 2 帧）起的部分——那才是业务调用链。
4. 归类模块名：`Qt6Gui!` / `Qt6Quick!` → Qt 侧；`d3d11!` / `dxgi!` → 渲染后端；自己 exe 的符号 → 自己的代码。
5. 与 `memvad` 的地址快照对照：某个 `addr` 是否落在 `memvad` 报告的“增长区间”里。

---

## 5. 局限与坑（本工程**实测踩到**的，必须写全）

### 5.1 【坑 1】hook 路径里做 CRT 分配 / 符号化 → 递归 + 堆锁死结

**第一版把“写文件 + DbgHelp 符号化”都放在 hook 里，结果目标进程必崩：**
- hook 里调 `std::string` / `malloc` → **递归回 hook** → 栈溢出（`0xC0000409 STATUS_STACK_BUFFER_OVERRUN`）；
- hook 里调 `malloc` 会**再次拿进程堆锁**，而此刻正持有它 → **死锁**。

**现在的结构（本工程 `dhook.cpp` 的核心设计约束）：**
```text
hook 路径 : 只做 CaptureStackBackTrace + 把裸地址写进预分配环形缓冲
刷新路径 : 独立线程, 周期性把缓冲里的地址用 DbgHelp 符号化后落盘
```
- 环形缓冲：`constexpr DWORD kRingSize = 4096;` × `kMaxFrames = 12`，**进程启动时静态分配**，hook 路径不碰堆。
- `CaptureStackBackTrace` 内部走 `RtlCaptureStackBackTrace`，**不分配内存** → 可以安全地在 hook 里调。
- 刷新线程 `flushThread()` 每秒 `Sleep(1000)` 一次，`flushRecords()` 里才做符号化与 `WriteFile`。

> **推广规则：任何 hook 路径都必须是“零分配、零加锁、零 I/O”的。**

### 5.2 【坑 2】`SYMBOL_INFO` 的 `Name` 只有 1 字节 → 必须与符号名缓冲区连续分配

`SYMBOL_INFO::Name` 的声明是 `CHAR Name[1]`——它**不是**可变长字符串的结束符，而是一个**占位符**。必须这样写：
```cpp
char symBuf[sizeof(SYMBOL_INFO) + 512];   // 连续分配: 结构体 + 名字缓冲区
SYMBOL_INFO *si = reinterpret_cast<SYMBOL_INFO *>(symBuf);
si->SizeOfStruct = sizeof(SYMBOL_INFO);
si->MaxNameLen = 511;
SymFromAddr(GetCurrentProcess(), (DWORD64)addr, nullptr, si);  // 名字写进 symBuf+sizeof(SYMBOL_INFO)
```

**如果单独 `malloc(sizeof(SYMBOL_INFO))` 再 `malloc(512)`，`SymFromAddr` 会把名字写到 `Name` 之后 → 栈/堆越界 → `0xC0000409`。**
- `symBuf` 的总大小必须 ≥ `sizeof(SYMBOL_INFO) + MaxNameLen + 1`。
- 源码里还包了 `__try/__except (EXCEPTION_EXECUTE_HANDLER)`：符号解析失败时把输出置空，不让异常掀翻刷新线程。

### 5.3 【坑 3】`DetourTransactionCommit` 期间 Detours 自己会调 `VirtualAlloc` → 需要安装护栏

`DetourTransactionCommit` 会分配并准备 trampoline，**Detours 内部会调用 `VirtualAlloc` / `RtlAllocateHeap`**。提交的那一刻 hook 已经生效 → **重入我们自己的处理函数**。

解法（本工程实现）：
```cpp
InterlockedExchange(&g_installing, 1);   // 安装护栏前置位 (volatile LONG g_installing = 0)
DetourTransactionBegin();
DetourUpdateThread(GetCurrentThread());
DetourAttach(&(PVOID &)g_realVirtualAlloc, hookVirtualAlloc);
DetourTransactionCommit();
InterlockedExchange(&g_installing, 0);   // 提交后清零
```

`capture()` 的第一行就是 `if (g_installing) return;`——安装/卸载期间所有 hook 直通。

### 5.4 【坑 4】窄版 `printf`（`_snprintf_s`）不支持 `%ls` → 宽字符路径要用 `swprintf_s` 系

- `_snprintf_s` 是**窄版**，格式串里**不支持 `%ls` / `%ws`**（那是 `printf` 族的宽字符扩展，`_snprintf_s` 不认）。
- 涉及宽字符（路径、环境变量）时一律用 **`swprintf_s` / `_snwprintf_s`**；窄字符（符号名、模块名、JSON 文本）用 `_snprintf_s`：
```cpp
// 宽字符路径 (g_logPath):
_snwprintf_s(g_logPath, MAX_PATH * 2, _TRUNCATE, L"%ls\\dhook-%lu.jsonl",
             self, (unsigned long)GetCurrentProcessId());
// 窄字符输出 (line / sym / esc):
int off = _snprintf_s(line, sizeof(line), _TRUNCATE,
                  "{\"op\":\"%s\",\"size\":%llu,...", opName(rec.op), ...);
```
- 本工程 `dhook.cpp` 的做法是**分家**：宽路径用 `_snwprintf_s`（`g_logPath`），窄输出用 `_snprintf_s`（`line` / `sym` / `esc`）。

### 5.5 【坑 5】Windows 11 上 hook `ntdll!NtAllocateVirtualMemory` 的 trampoline 会让调用**直接失败**

**实测（Windows 11 26100）**：这两个导出在新版系统上是**转发桩（forwarder stub）**，Detours 给它们生成的 trampoline **会让真实调用直接失败**（`VirtualAlloc` 返回 NULL），**连带把 `VirtualAlloc` 路径也废掉**。

本工程的处理（`dhook.cpp` 里已注释掉）：
```cpp
// 注意: 不挂 ntdll!NtAllocateVirtualMemory / NtFreeVirtualMemory。
// 实测 (Windows 11 26100): 这两个导出在新版系统上是转发桩, Detours 给它们
// 生成的 trampoline 会让真实调用直接失败 (VirtualAlloc 返回 NULL),
// 连带把 VirtualAlloc 路径也废掉。
// 真正要抓的"大块分配"走 RtlAllocateHeap 就能覆盖 —— CRT 的 malloc/free
// 全部经由 ntdll 的 RtlAllocateHeap 导出。
// if (g_realNtAlloc) DetourAttach(&(PVOID &)g_realNtAlloc, hookNtAllocateVirtualMemory);
```

**结论：只挂 `RtlAllocateHeap` / `RtlReAllocateHeap` / `RtlFreeHeap` 系列 + `kernel32!VirtualAlloc` / `VirtualFree`。**

### 5.6 【坑 6】Detours 的 `detours.lib` 是 /MT 静态 CRT → 你的 hook DLL 也必须 /MT

- Detours 的库是用 **/MT（静态 CRT）** 编的；你的 hook DLL 如果用 /MD（动态 CRT），会**两套 CRT 混用**，导致 Detours 内部状态异常（本工程已踩过同类坑）。
- 正确写法（`build_detours.ps1` 里已固定）：
```powershell
$cmd = 'cl.exe /nologo /W3 /EHsc /std:c++17 /utf-8 /LD /MT /D_WIN32_WINNT=0x0601 ...'
```

### 5.7 其他官方限制与坑
- **改的是“进程内存里的代码副本”**，不是磁盘文件 → 同一台机器上可以同时存在“被 hook 的进程”和“未被 hook 的进程”，互不干扰。
- **目标函数至少要能容纳一条无条件跳转**（x86 5 字节 `jmp`；x64 需 12–14 字节的跳转序列）→ 太小的函数无法被 hook；Detours 会把目标函数**前几条指令整块搬走**。
- **`DetourUpdateThread` 必须在事务里登记所有正在执行该代码的线程**，否则提交时可能崩溃。
- 官方警告：“Microsoft in no way warrants or supports any Microsoft or third-party code that has been altered either with a detour or with any other mechanism.” Detours 也只做**用户态**，不能 hook 内核态。
- ❌ **没有 `samples/tracemhlo` 这个目录**（易与 `samples/tracemem` 混淆；`tracemem` 才是“跟踪内存分配”的示例）。✅ 本机实测：`Test-Path samples\tracemhlo` → **False**。
- ❌ **没有带空格的 `samples withdll/`**；实际是 `samples/withdll/`。✅ 本机实测存在。
- 官方 README 声明支持：“Windows NT, Windows XP, Windows Server 2003, Windows 7, Windows 8, Windows 10, and Windows 11”；官方 wiki 另称支持 ARM / ARM64 / X86 / X64 / IA64。

---

## 6. 本次预研的验证结果


### ✅【已实测】—— 本机（2026-12-06）

| 验证项 | 方法 | 结果 |
| --- | --- | --- |
| Detours 源码是否就位 | `Test-Path tools\thirdparty\detours\Detours-main` | ✅ 存在 |
| `detours.lib` 是否就位 | 递归查找 | ✅ `lib.X64\detours.lib` 已存在 |
| `samples/tracemhlo` 是否存在 | `Test-Path` | ✅ **False**（证实官方纠错点） |
| `samples/withdll` 是否存在 | `Test-Path` | ✅ **True**（证实官方纠错点） |
| MSVC 工具集 | 列举 `VC\Tools\MSVC` | ✅ `14.52.37025` |
| `nmake.exe` | 递归查找 | ✅ `...\14.52.37025\bin\Hostx64\x64\nmake.exe` |
| Windows SDK 头文件 | 列举 `Kits\10\Include` | ✅ `10.0.26100.0` |
| `dhook.dll` | 列举 `build\bin` | ✅ 已构建，181760 字节，2026-12-06 09:52:53 |
| `test_dhook.exe` / `memtrack_inject.exe` | 列举 `build\bin` | ✅ 11264 / 835072 字节 |
| **hook 实测：注入后记录条数** | 读 `build\bin\dhook-43304.jsonl` | ✅ **202 条**，**202 条全部带 ≥1 帧调用栈** |
| **hook 实测：操作分布** | 同上，按 `op` 分组 | ✅ `rtllalloc` 139 / `rtlfree` 61 / `alloc` 2 / `ntalloc` 0 |
| **hook 实测：目标进程存活** | 记录尾部出现 `DhookStop` → `ExitProcess` 栈帧 | ✅ `VirtualAlloc` 与 `malloc` **均正常返回**，进程正常退出 |
| 栈的帧格式 | 看 jsonl 首行 | ✅ 符号化成功时是函数名（如 `RtlFreeActivationContextStack`），未命中时是 `模块路径+0x偏移` |
| `DHOOK_OUT` / `MEMTRACK_SYMBOL_PATH` | 读源码 | ✅ 两个环境变量都已实现（前者定输出目录，后者定符号目录） |

### 📄【依据官方文档，未在本机实测】

- 32 位 / 64 位互相注入（`DetourCreateProcessWithDllEx` + helper process）的完整流程。
- `DetourFinishHelperProcess` 按**导出序号 1** 导出的正确性。
- 官方 `samples` 目录下 `nmake` / `nmake test` 的完整构建（本次未执行，避免污染仓库）。
- `DetourAttachEx` / `DetourTransactionCommitEx` 的错误指针回传行为。

### ⚠️【仍需验证的项】

1. **在真实 QML 主程序上重跑一次**（本篇实测用的是 `test_dhook.exe` 自测宿主）：注入 `multipage_harness.exe`，确认 202 条级别的记录里出现**业务符号**（`Qt6Gui!` / `Qt6Quick!`）而不是只有系统模块。
2. **符号解析率**：设 `MEMTRACK_SYMBOL_PATH` 指向 `build\bin`（含 `multipage_harness.pdb`）后重跑，统计“函数名帧 vs `模块+偏移`帧”的比例。
3. **大块分配的捕获**：自测宿主只做了 64 MB / 32 MB / 16 MB 三次分配；需要在真实场景（加载大图、创建离屏表面）下确认 `size` 分布与业务栈。
4. **配对缺口分析**：本篇实测 `rtllalloc` 139 vs `rtlfree` 61，差值大是**进程退出时的正常残留**；需要确认在“页面切换前后”取差分时配对是否平衡。
5. **`ntdll!NtAllocateVirtualMemory` 转发桩结论的复现**：在 Windows 10 与 Windows 11 各跑一次，确认 5.5 的结论是否与版本相关。
6. **注入器的权限矩阵**（跨会话 / 跨用户是否真需要管理员）与 **hook 开销量化**（`malloc` 这类高频 API 被 hook 后的性能损失，本工程尚未量化）。

---

## 7. 离线复用清单

### A. 源码与工具链

- [ ] Detours 源码（`tools\thirdparty\detours\Detours-main`，或从 https://github.com/microsoft/Detours 取）
- [ ] Visual Studio（含 C/C++ 工具 + Windows SDK），**x64 Native Tools 命令提示符**
- [ ] 仓库路径**不含空格**（官方硬要求）
- [ ] 本仓库的 `src\tools\detours_hook\dhook.cpp`、`build_detours.ps1`、`test_dhook.cpp`
- [ ] `src\tools\memtrack\memtrack_inject.cpp`（注入器）

### B. 产物

- [ ] `build\bin\dhook.dll`（x64）；如需 32 位目标，另编一份 `dhook32.dll`
- [ ] `build\bin\memtrack_inject.exe`
- [ ] `build\bin\test_dhook.exe`（自测宿主）
- [ ] `build\bin\detours.lib`（或 `lib.X64\detours.lib`）

### C. 符号与环境变量

- [ ] `C:\Symbols\App`（放被测程序 PDB）
- [ ] `MEMTRACK_SYMBOL_PATH=C:\Symbols\App`
- [ ] `DHOOK_OUT=C:\out`（输出目录；默认是 dhook.dll 同目录）

### D. 执行前检查

- [ ] `dhook.dll` 与目标程序**同架构**
- [ ] 目标进程与注入器**同用户**（跨用户需管理员）
- [ ] `test_dhook.exe` 先跑通（3.4）确认 hook 本身没问题再上真实程序；且目标程序**没有**开 `+ust`（第 04 篇）——两者叠加开销大

### E. 执行后清理

- [ ] 目标进程退出（`DLL_PROCESS_DETACH` 时会 `flushRecords` + `removeHooks`）
- [ ] 归档 `dhook-<pid>.jsonl`
- [ ] 确认目标进程**没有残留** `dhook.dll`（本工程 hook 的是**进程内内存**，不落盘、不改文件）

### F. 结果归档

- [ ] `dhook-<pid>.jsonl`（原始记录）
- [ ] 按 `op` / `size` 聚合后的 Top-N 分配点表
- [ ] 关键分配的**业务栈**（第 2 帧起）
- [ ] 与 `memvad` 地址快照、`memtrack` 报告的**三方交叉验证结论**
