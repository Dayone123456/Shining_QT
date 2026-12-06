# Windows 系统级提交内存定位技术预研方案

> **生成日期**：2026-12-04
> **适用范围**：D:\test\Shining_QT 预研工程（Qt6/QML 桌面应用内存释放预研）+ 用户真实的多 QML 页面桌面应用（存在约 1 GB 无法定位来源的提交内存）
> **文档定位**：可执行的技术预研方案，不是结论汇报。文中所有"结论"分为三类并逐条标注：
>
> | 标记 | 含义 |
> | --- | --- |
> | ✅【本机已验证】 | 在本机（Windows 10 10.0.26300 x64，非管理员）实际跑过，附实测证据与命令 |
> | 📄【官方文档】 | 依据 Microsoft/Qt 官方文档，**未在本机实测**（缺工具或缺权限） |
> | ⚠️【需实测确认】 | 语法或行为存在版本差异 / 本机未验证，执行前必须先小步验证 |
>
> **前置阅读**：[docs/qml-memory-report.md](qml-memory-report.md)（第一阶段结论：QML 页面销毁后提交量自动归还；工作集不归还；`EmptyWorkingSet` 可压工作集）
>
> **本机环境基线**（✅ 实测）：Windows 10 10.0.26300 x64；**非管理员**（Administrators 组为 "deny only"，`IsInRole(Administrator)=False`）；VS2026 Community（MSVC v14.52.37025）+ Qt 6.8.3 msvc2022_64 + Python 3.10.11（psutil 7.2.2）+ CMake/Ninja；**无** Sysinternals（VMMap/Process Explorer/RAMMap）、**无** WinDbg/cdb、**无** UMDH、**无** gflags、**无** WPA/xperf。

---

## 目录

1. [问题界定：把"1G 提交内存无法定位"拆成可判定的问题](#1-问题界定)
2. [手段清单（22 类）](#2-手段清单)
3. [本机工具可用性审计表](#3-本机工具可用性审计表)
4. ["按地址定位提交内存"的标准方法论](#4-按地址定位提交内存的标准方法论)
5. [分阶段预研计划](#5-分阶段预研计划)
6. [参考链接](#6-参考链接)
7. [附录 A：实测证据台账](#附录-a实测证据台账)
8. [附录 B：本方案未能覆盖的风险](#附录-b本方案未能覆盖的风险)

---

## 1. 问题界定

### 1.1 四个内存口径：定义、Win32 取值来源、常见混淆

用户口中的"1 GB 提交内存"对应的是 Task Manager 的**"提交大小"（Commit / Commit Size）**，它**不等于**工作集，也不等于虚拟地址空间大小。这四个口径在排查中必须严格分离，否则会得出完全错误的结论。

| 口径 | 物理含义 | Win32 取值来源 | 本项目实测值 / 行为 |
| --- | --- | --- | --- |
| **提交量 Commit / PrivateUsage** | 已向系统承诺的物理页（已提交但可能尚未驻留，也可能在页文件中） | `GetProcessMemoryInfo` → `PROCESS_MEMORY_COUNTERS_EX.PrivateUsage` | ✅ 已验证可用；Task Manager"提交大小"与之吻合 |
| **工作集 Working Set** | 真正驻留在物理内存中的页 | `GetProcessMemoryInfo` → `WorkingSetSize`；或 `QueryWorkingSetEx` 逐地址查属性 | ✅ 已验证；`EmptyWorkingSet` 后从 3.6 MB 降到 0.1 MB，提交量不变 |
| **保留 RESERVE** | 仅预留地址空间，未提交物理页 | `VirtualQueryEx` → `MEMORY_BASIC_INFORMATION.State == MEM_RESERVE` | ✅ 实测同用户子进程 reserve≈4139.8 MB / commit≈327.2 MB，**reserve 远大于 commit**，是 Qt/D3D 常见的预留行为 |
| **虚拟地址空间 Virtual Size** | 进程占用的地址空间总和（COMMIT+RESERVE） | `VirtualQueryEx` 遍历累加；`PROCESS_MEMORY_COUNTERS_EX` 无此字段，需自算 | ✅ 已验证（本仓库 `src/MemoryProbe.cpp` 已实现，见 `virtualTotal`） |

> **本仓库已具备的能力**：`src/MemoryProbe.cpp` 已经用 `GetProcessMemoryInfo` + `VirtualQueryEx` 实现了快照、差分、`topGrowingRegions`（区域增长 Top-N）。本方案不需要重写这部分，只需要在它之上补齐"地址级归因"能力（见第 4 章）。

**关键区分点（必须先澄清，否则后面全错）**：

- ✅ **提交量 = 私有提交 + 映像提交 + 映射文件提交**，但 Task Manager 的"提交大小"用的是 `PrivateUsage`，它**只统计私有提交**。所以 1 GB 的 PrivateUsage **必然**来自 `MEM_PRIVATE`（进程自己的堆 / 私有虚拟分配 / 线程栈 / TLS / CRT 堆），**不可能**是 `MEM_IMAGE`（DLL 映像）或 `MEM_MAPPED`（映射文件）——因为后两者不计入 PrivateUsage。
  - ⚠️ 例外：`MEM_MAPPED` 的**可写私有副本**（Copy-on-Write）会计入 PrivateUsage；如果应用自己用 `MapViewOfFile` + `VirtualAlloc` 建了私有可写视图，这部分会落到 PrivateUsage 里，看起来像"堆"，实际是映射。所以第 2 章的"按类型分桶"环节仍然必要。
- ✅ 驱动侧 / 内核侧的占用（分页池、锁定页、视频内存）**不在**进程 PrivateUsage 里，而在系统级提交量（`\Memory\Committed Bytes`）里。因此"进程 PrivateUsage 1 GB"和"系统 Committed 涨了 1 GB"是**两个独立问题**，排查路径不同。

### 1.2 把问题拆成 6 个可判定的问题

| # | 问题 | 判定方法 | 判定阈值（可量化） |
| --- | --- | --- | --- |
| Q1 | 这 1 GB 是**进程私有提交**还是**系统级**（内核池 / 驱动 / 页文件）？ | 比对 `GetProcessMemoryInfo.PrivateUsage` 与 `\Memory\Committed Bytes` | 进程增量 / 系统增量 > 0.8 → 进程内问题；< 0.2 → 系统级问题 |
| Q2 | 是**哪个进程**占的？（多进程架构：QML 引擎可能跑在子进程） | `Get-Counter '\Process(*)\Private Bytes'` 按实例名排序 | Top1 进程 > 800 MB 且与业务进程名匹配 |
| Q3 | 在目标进程内，是**堆（Heap）**、**私有虚拟分配（VirtualAlloc）**、**线程栈 / TLS**、还是**私有映射**？ | `VirtualQueryEx` 枚举按 `Type` 分桶 + `GetMappedFileNameW` 标注 | `MEM_PRIVATE` 且 `Protect` 为 `PAGE_READWRITE` 的单块 > 100 MB → 可疑大块分配 |
| Q4 | 大块是**谁分配的**（调用点）？ | 分配点归因：自研 hook（栈指纹）/ UMDH / WinDbg `!heap -a` | 单一栈指纹占比 > 30% → 可归因到单一模块 |
| Q5 | 是**自有代码 / Qt 框架 / 第三方库 / 驱动**的责任？ | 栈帧符号化后按模块聚合 | 单模块占比 > 50% → 责任明确；否则进入 Qt / 三方库排查 |
| Q6 | 是**稳定占用**还是**随页面切换累积**？ | 页面生命周期前后各取一次 VAD 快照做差分 | 切换 10 次后 commit 增量 > 100 MB → 累积型泄漏；≈0 → 常驻型固定开销 |

### 1.3 判定树（拿到数据后按此顺序走，不要跳步）

```text
                        ┌─ PrivateUsage 是否随页面切换累积？
                        │
              ┌─────────┴─────────┐
             是                    否
              │                    │
        累积型泄漏            常驻型固定开销
              │                    │
    ┌─────────┴─────────┐    ┌─────┴──────┐
    │                   │    │            │
 VirtualQueryEx      跨进程   堆 vs 私有   是否 GPU/
 分桶: MEM_PRIVATE?   多引擎?  虚拟分配?    显存?
    │                   │       │            │
   ┌┴──┐               │    ┌──┴──┐      ┌──┴──┐
  是   否              是    是    否     是    否
   │    │               │     │     │      │     │
 堆/私有  映射文件/    单一   分配  分配   DXGI   进 1.2
 分配点  私有映射      进程?  点?  点?  查询  分配
   │    │               │     │     │      │
 `4 归因 `4 归因      `2.18  `4.2  `4.2  `2.14
```

### 1.4 本机基线（✅ 实测，作为后续对比锚点）

采集时间：2026-12-04；来源：性能计数器 / CIM / 本仓库探针。

| 指标 | 实测值 | 备注 |
| --- | --- | --- |
| `\Memory\Committed Bytes` | ≈ 38.7 GB | 系统级提交量（含所有进程 + 内核池 + 驱动提交） |
| `\Memory\Commit Limit` | 52,492,627,968 B（48.9 GiB） | 页文件 + RAM 上限；与 `GetPerformanceInfo` 交叉吻合（见 2.17） |
| `\Memory\Pool Paged Bytes` | ≈ 1.17 GB | **本机异常偏高**，分页池泄漏排查见 2.8 |
| `\Memory\Pool Nonpaged Bytes` | ≈ 1.03 GB | **本机异常偏高** |
| `\Memory\Cache Bytes` | ≈ 364 MB | 系统文件缓存 |
| `\Memory\System Driver Resident Bytes` | ≈ 60 MB | 驱动常驻 |
| 单进程 `\Process(*)\Private Bytes` Top | chrome 1.60 GB、marvisknowledgebase 1.38 GB、dingtalk 1.16 GB | 证明"提交量按进程归因"可行 |
| `GetPerformanceInfo` 最小可用 `cb` | **104**（本机） | 传 56（官方文档结构大小）会返回 `ERROR_BAD_LENGTH` |
| `NtQuerySystemInformation(SPI)` 返回长度 | **376 B**（本机） | 公开偏移表不适用，见 2.17 |
| `MEMORY_BASIC_INFORMATION` 大小 | **48 B**（x64，含 `PartitionId`） | 结构体定义错会导致 `VirtualQueryEx` 失败 |

> **本机内核池 ≈ 2.2 GB 是重要背景**：如果后续发现系统级 `Committed Bytes` 增长，先排除本机既有的池占用，避免把历史遗留问题误判成新问题。

---

## 2. 手段清单

> 每条给出：**能回答什么** / **逐字可用命令或 API** / **前置条件与权限** / **输出物与解读** / **局限性与误判** / **适用优先级**。
> 优先级定义：**P0 = 本项目第一梯队（免管理员、能定位到地址 / 分配点）**；**P1 = 第二梯队（需提权或需装工具，但精度最高）**；**P2 = 辅助 / 交叉验证 / 架构层**。

---

### 2.1 【P0】VirtualQueryEx VAD 自行枚举 + 按类型分桶（自研探针，本仓库可扩展）

**能回答什么**
- "这 1 GB 是堆还是映射文件还是镜像？"（按 `Type` 分桶）
- "最大的那一块在哪个地址、多大、什么保护属性？"
- "两次快照之间，哪块区域长大了？"（跨快照差分）

**逐字可用的 API 调用（C++，已在本机编译运行验证）**

```cpp
#define WIN32_LEAN_AND_MEAN
#define PSAPI_VERSION 2
#include <windows.h>
#include <psapi.h>

// MEMORY_BASIC_INFORMATION 在 x64 上为 48 字节（含 PartitionId），必须用 SDK 结构体，不能手搓
MEMORY_BASIC_INFORMATION mbi{};
ULONG_PTR addr = 0;
unsigned long long commit = 0, reserve = 0, priv = 0, image = 0, mapped = 0;
while (VirtualQueryEx(hProcess, (LPCVOID)addr, &mbi, sizeof mbi) == sizeof mbi) {
    addr = (ULONG_PTR)mbi.BaseAddress + mbi.RegionSize;   // 注意：先取 next 再推进
    if (mbi.State == MEM_COMMIT) {
        commit += mbi.RegionSize;
        if      (mbi.Type == MEM_PRIVATE) priv   += mbi.RegionSize;
        else if (mbi.Type == MEM_IMAGE)   image  += mbi.RegionSize;
        else if (mbi.Type == MEM_MAPPED)  mapped += mbi.RegionSize;
    } else if (mbi.State == MEM_RESERVE) {
        reserve += mbi.RegionSize;
    }
}
```

**PowerShell 等价实现（免管理员、可直接跑）**

```powershell
# 枚举任意"同用户"进程的 VAD 视图并按类型分桶（无需管理员）
$ErrorActionPreference = 'Stop'
$sig = @'
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Vad {
  [StructLayout(LayoutKind.Sequential)]
  public struct MBI {
    public IntPtr BaseAddress; public IntPtr AllocationBase;
    public uint AllocationProtect; public ushort PartitionId;
    public IntPtr RegionSize; public uint State; public uint Protect; public uint Type;
  }
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern IntPtr VirtualQueryEx(IntPtr h, IntPtr a, out MBI b, IntPtr l);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern IntPtr OpenProcess(uint access, bool inherit, uint pid);
  [DllImport("psapi.dll", SetLastError=true, CharSet=CharSet.Unicode)]
  public static extern uint GetMappedFileNameW(IntPtr h, IntPtr a, StringBuilder s, int n);
  [DllImport("kernel32.dll", SetLastError=true)]
  public static extern bool CloseHandle(IntPtr h);
}
'@
Add-Type -TypeDefinition $sig -Language CSharp

function Get-VadView([int]$ProcessId) {
    $h = [Vad]::OpenProcess(0x0400 -bor 0x0010, $false, [uint32]$ProcessId)  # QUERY_INFORMATION|VM_READ
    if ($h -eq [IntPtr]::Zero) { throw "OpenProcess failed, err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    try {
        $size = [Runtime.InteropServices.Marshal]::SizeOf([type][Vad+MBI])
        $addr = [IntPtr]::Zero
        $rows = @()
        while ($true) {
            $mbi = New-Object 'Vad+MBI'
            $r = [Vad]::VirtualQueryEx($h, $addr, [ref]$mbi, [IntPtr]$size)
            if ($r -ne $size) { break }
            $path = ''
            if ($mbi.State -ne 0x1000 -and ($mbi.Type -eq 0x40000 -or $mbi.Type -eq 0x1000000)) {
                $sb = New-Object System.Text.StringBuilder 1024
                if ([Vad]::GetMappedFileNameW($h, $mbi.BaseAddress, $sb, 1024) -gt 0) { $path = $sb.ToString() }
            }
            $rows += [pscustomobject]@{
                Base    = ('0x{0:X}' -f $mbi.BaseAddress.ToInt64())
                SizeMB  = [math]::Round($mbi.RegionSize.ToInt64() / 1MB, 2)
                State   = switch ($mbi.State) { 0x1000 {'COMMIT'} 0x2000 {'RESERVE'} 0x10000 {'FREE'} default {"0x$('{0:X}' -f $mbi.State)"} }
                Type    = switch ($mbi.Type)   { 0x20000 {'PRIVATE'} 0x40000 {'MAPPED'} 0x1000000 {'IMAGE'} default {"0x$('{0:X}' -f $mbi.Type)"} }
                Protect = '0x{0:X}' -f $mbi.Protect
                Path    = $path
            }
            $addr = [IntPtr]::new($mbi.BaseAddress.ToInt64() + $mbi.RegionSize.ToInt64())
        }
        $rows
    } finally { [Vad]::CloseHandle($h) | Out-Null }
}

Get-VadView -ProcessId 1234 |
    Where-Object { $_.State -ne 'FREE' } |
    Sort-Object SizeMB -Descending |
    Select-Object -First 15 | Format-Table -AutoSize
```

**前置条件与权限**
- ✅ 实测：`OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)` 对**同用户**进程**无需管理员**即可成功，`VirtualQueryEx` 可正常遍历。
- ⚠️ 跨用户 / 提权进程需要管理员（或 `SeDebugPrivilege`）。
- 无需被测程序带符号，无需重启。

**输出物与解读**
- CSV / JSON 区域表：`Base`、`SizeMB`、`State`、`Type`、`Protect`、`Path`。
- 关键读法：
  - `Type=IMAGE` → DLL/EXE 映像；`Path` 是 `\Device\HarddiskVolumeX\...`（✅ 实测 `GetMappedFileNameW` 对 kernel32 返回 `\Device\HarddiskVolume3\Windows\System32\kernel32.dll`）。
  - `Type=MAPPED` → 映射文件；`Path` 指向被映射的文件（字体、DDS、模型、数据库 mmap 等）。
  - `Type=PRIVATE` + `Protect=0x04(PAGE_READWRITE)` → 匿名可写内存，**堆 / 私有 VirtualAlloc 的主要嫌疑区**。
  - `State=RESERVE` 且单个 > 1 GB → 典型的大块预留（Qt RHI / D3D / 第三方库为将来分配预留），**不占提交量**，不要误判为泄漏。
- **必须过滤 `MEM_FREE`**：MEM_FREE 区域的 `RegionSize` 动辄上百 GB，直接排序会得到荒谬的 Top-N（✅ 本机实测踩过这个坑）。

**局限性与常见误判**
- 只能告诉你"**是什么**"，不能告诉你"**谁分配的**"（→ 2.12 / 2.4）。
- 私有提交无法区分"堆"与"裸 VirtualAlloc"（两者都是 MEM_PRIVATE）。
- 区域边界与分配边界不一致（一次 `VirtualAlloc` 会产生多个 Region，`Protect` 可能被后续 `VirtualProtect` 改写）。
- 本仓库的 `topGrowingRegions` 用**基址**做 key，跨快照不可直接比较（→ 第 4.5 节的"基址 + 偏移 / 栈指纹"方案）。

**适用优先级**：**P0**。这是所有后续手段的地基：VMMap / UMDH / 调试器看到的一切，最终都要能和这里的地址对上。

---

### 2.2 【P0】QueryWorkingSetEx 逐地址驻留属性（哪些块真在内存里）

**能回答什么**
- 某个地址当前**是否驻留**（Valid）、是否**共享**（Shared：Image / 映射文件 vs 独占）、**保护属性**（Win32Protection）、是否被**锁定**（Locked）、是否**大页**（LargePage）、页表节点（Node）。
- 区分"提交了但没驻留"与"真占着物理内存"。

**逐字可用的 API 调用**

⚠️ **重要纠错（本机实测）**：现代 Windows SDK 的 `psapi.h` 里 `QueryWorkingSetEx` **只有 3 个参数**，按 MSDN 旧版"5 参数（带 ppv/pcb）"的写法是错的，编译直接报错：

```text
error C2660: "K32QueryWorkingSetEx": 函数不接受 5 个参数
  参见 "C:\Program Files (x86)\Windows Kits\10\include\10.0.26100.0\um\psapi.h(458)"
```

正确用法（SDK `psapi.h` 第 404–439 行定义，✅ 已在本机编译通过）：

```cpp
#define PSAPI_VERSION 2
#include <psapi.h>

PSAPI_WORKING_SET_EX_INFORMATION info{};   // { PVOID VirtualAddress; PSAPI_WORKING_SET_EX_BLOCK VirtualAttributes; }
info.VirtualAddress = (PVOID)targetAddr;
info.VirtualAttributes.Valid = 1;         // 输入：标记这是一个待查地址
BOOL ok = QueryWorkingSetEx(hProcess, &info, sizeof info);
// 输出：info.VirtualAttributes.{Valid, Shared, Win32Protection, Node, Locked, LargePage, Bad}
```

> ✅ 实测：对 `MEM_FREE` 区域地址调用返回 `ok=1` 且 `Valid=0`（语义正确：未提交不可查）；对已提交地址应返回 `Valid=1`（需在阶段 1 用真实地址确认，见 5.1 判定标准）。

**PowerShell 封装（自建 P/Invoke 时的坑）**：`Add-Type` 里若把 `ppv` / `pcb` 声明成 `out` 参数再用 `[ref]` 传，PowerShell 5.1 会出现类型封送异常；正确做法是**直接照抄 SDK 的 3 参数签名**，不要自己"设计" 5 参数版本。

**前置条件与权限**
- `hProcess` 需 `PROCESS_QUERY_INFORMATION`（✅ 本机同用户进程免管理员可用）。
- 无需符号、无需重启。

**输出物与解读**
- 每个地址一行：`Valid`（是否驻留）、`Shared`（1 = 共享 / Image / 映射，0 = 私有独占）、`Win32Protection`（低位对应 `PAGE_*`）、`Locked`、`LargePage`、`Node`（NUMA）。
- **注意 `Shared` 的语义方向**：`Shared=1` 意味着"该页属于共享映像 / 映射，多个进程可共享同一物理页"，**不表示**"别人也在用"；把共享页计入"本进程独占内存"是常见误判。

**局限性与常见误判**
- 只能查**指定地址**，无法像 `QueryWorkingSet` 那样一次性拿到全量工作集（`QueryWorkingSet` 返回的 `PSAPI_WORKING_SET_BLOCK` 里 x64 下只有 52 位的 `VirtualPage`，**没有完整虚拟地址**，反推地址要靠页号拼接，容易出错）。
- 工作集是"瞬时"的，采样时机不同结果不同。
- 驱动把它标记为 `Locked` 的页（如 GPU 驱动、加密驱动）不可被换出，`EmptyWorkingSet` 对其无效——这是"压不下工作集"的一个真实原因。

**适用优先级**：**P0**（在 2.1 的 VAD 表上做二次标注，回答"这 1 GB 里有多少是真驻留的私有页"）。

---

### 2.3 【P0】提交量口径自检：PrivateUsage vs PagefileUsage vs VAD 累加

**能回答什么**
- 我的数字和 Task Manager 对不上吗？（最常见的口径错误）
- VAD 累加的 commit 与 `PrivateUsage` 差多少？差值来自哪里（映像 / 映射 / 线程栈 / TLS / 私有视图）。

**逐字可用的 API 调用**

```cpp
PROCESS_MEMORY_COUNTERS_EX pmc{};
pmc.cb = sizeof pmc;
GetProcessMemoryInfo(hProcess, (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof pmc);
// pmc.PrivateUsage    -> Task Manager "提交大小"
// pmc.WorkingSetSize  -> Task Manager "内存"
// pmc.PagefileUsage   -> 提交到页文件的量（不是全部提交量）
// pmc.QuotaPagedPoolUsage / QuotaNonPagedPoolUsage -> 该进程的池配额占用（驱动相关）
```

**PowerShell 等价**：

```powershell
Get-Process -Id 1234 | Select-Object Id, ProcessName,
    @{n='PrivateMB';  e={[math]::Round($_.PrivateMemorySize64/1MB,1)}},
    @{n='WorkingSetMB';e={[math]::Round($_.WorkingSet64/1MB,1)}},
    @{n='PagedPoolMB'; e={[math]::Round($_.PagedMemorySize64/1MB,1)}}
```

**前置条件与权限**：✅ 免管理员（同用户进程）。

**输出物与解读 / 局限**
- `PagefileUsage` ≤ `PrivateUsage`：差值是**尚在 RAM 中的私有提交**。若 `PagefileUsage` 接近 `PrivateUsage`，说明这 1 GB 早已被换出到页文件，"占着内存"的观感来自提交量而非物理内存。
- 常见误判：**用 `WorkingSet` 当"内存占用"去和"提交大小"比**，结论会自相矛盾。
- 常见误判：把 `PrivateUsage` 当成"堆占用"。它包含线程栈（默认 1 MB/线程）、TLS、CRT 堆、mmap 私有视图、显卡驱动在用户态的映射。

**适用优先级**：**P0**（每次快照都必须带这四个数，否则快照无法解释）。

---

### 2.4 【P0】自研 in-process 分配跟踪（Hook VirtualAlloc/HeapAlloc/RtlAllocateHeap/malloc + 栈回溯）

**能回答什么**
- **"是哪一次调用分配的"**——这是用户诉求的核心：**在运行过程中用内存地址反查分配点**。
- 每块内存是"谁申请、多大、什么时候申请、后来被谁引用"。
- 可以按分配点栈指纹聚合，直接得出"哪个模块申请了 600 MB"。

**实现要点（本仓库可落地）**
1. **Hook 层面**（推荐顺序）：
   - `kernel32!VirtualAlloc` / `VirtualAllocEx` / `VirtualAlloc2`（私有大块）
   - `kernel32!HeapAlloc` / `HeapReAlloc` / `HeapFree`（Windows 堆）
   - `ntdll!RtlAllocateHeap`（更底层，能覆盖 CRT 之外的部分）
   - CRT `malloc` / `calloc` / `realloc`（MSVC CRT 可通过 `_malloc_dbg` 或 IAT hook）
2. **回溯栈**：`RtlCaptureStackBackTrace`（快、够用）或 `StackWalk64`（慢但带帧符号）。**注意 hook 自身会递归**，必须用 TLS + `thread_local` 标志位防重入。
3. **符号化**：`DbgHelp` 的 `SymFromAddr` / `SymGetModuleInfo64`。
   - ✅ 本机已确认 SDK 里有 `DbgHelp.h`（10.0.26100.0\um）和 `dbghelp.lib`（x64）；`.pdb` 符号需匹配构建 ID。
4. **栈指纹（跨快照可比的 key）**：`hash(模块基址相对偏移序列)`，跳过前 N 帧（分配器自身帧），忽略返回地址的末位随机化。

**逐字可用的 API 骨架**

```cpp
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

// 分配点指纹：模块名 + 模块内偏移，跨进程/跨快照可比
static uint64_t FingerprintFromStack(HANDLE hThread, unsigned skip /* 跳过 hook 自身帧数 */)
{
    void*  frames[32];
    USHORT n = RtlCaptureStackBackTrace(skip, 32, frames, nullptr);
    uint64_t h = 1469598103934665603ull;                    // FNV-1a
    for (USHORT i = 0; i < n; ++i) {
        HMODULE mod = nullptr;
        char    name[MAX_PATH] = {0};
        if (!SymGetModuleInfo64(GetCurrentProcess(), (DWORD64)frames[i], (PIMAGE_MODULE_INFO64)&mod, nullptr))
            continue;
        if (!GetModuleFileNameA(mod, name, MAX_PATH)) continue;
        uint64_t off = (uint64_t)frames[i] - (uint64_t)(uintptr_t)mod;   // 基址+偏移 -> 偏移
        for (const char* p = name; *p; ++p) { h ^= (uint8_t)*p; h *= 1099511628211ull; }
        h ^= off; h *= 1099511628211ull;
    }
    return h;
}
```

**前置条件与权限**
- ✅ 无需管理员、无需重启。
- 建议只在 Debug / 自研构建中启用（IAT hook 成本高；也可只 hook `VirtualAlloc` 这类低频大块 API）。
- 若要 hook 全部 CRT 分配，性能影响显著（需实测，阶段 2 判定标准里有）。

**输出物与解读**
- JSON/CSV：`{ts, api, size, addr, threadId, stackFrames[{module, offset, symbol}], fingerprint}`。
- 聚合口径：按 `fingerprint` 聚合总分配字节 → "Top 分配点"。

**局限性与常见误判**
- **IAT hook 只对调用方进程生效**，DLL 内部通过 `ntdll!NtAllocateVirtualMemory` 直接调用会绕过 → 需同时 hook `ntdll` 层。
- 静态链接 CRT 的调用点不经 `malloc` 导出符号。
- 栈回溯在缺 `.pdb` 时只能到导出符号级，函数名可能显示为 `??0`。
- hook 自身分配内存会造成"测量扰动"，必须把 hook 自身的分配排除（TLS 标志位）。

**适用优先级**：**P0**（本项目唯一能"**在运行过程中按地址回溯分配点**"且不需要管理员的手段，是本方案的核心）。

---

### 2.5 【P1】Sysinternals VMMap（快照差分）

**能回答什么**
- VMMap 的分类视图直接对应排查三问：**Image（镜像）**、**Private Data（私有数据）**、**Mapped Files（映射文件）**、**Heap（堆）**、**Stack（线程栈）**、**Shareable Sections（共享节）**。
- 快照差分：Load → 操作 → Save，两份 `.mmp` 对比，直接得到"哪一块长大了"。

**逐字可用的命令行**
- ⚠️ VMMap **官方没有稳定的命令行开关**，由 GUI 驱动（`Save As` / `Load`）。需要脚本化时可：
  - `vmmap.exe -accepteula <yourapp.exe>`（仅接受 EULA，实际分析仍需 GUI）
  - 建议：**人工保存两份快照 + 本仓库写脚本解析 `.mmp`**（`.mmp` 是压缩的 XML，需实测其内部格式后再写解析器）。
- 官方下载：<https://download.sysinternals.com/files/VMMap.zip>（✅ 本机实测 HTTP 200 可达）
- 官方文档：<https://learn.microsoft.com/sysinternals/downloads/vmmap>

**前置条件与权限**
- 读取**其他用户 / 提权进程**的完整信息通常需要**管理员**；分析自己的进程不需要。
- 免安装（绿色 ZIP），**不需要重启**。

**输出物与解读**
- `.mmp` 快照文件；界面上的分类直读即用。
- 关键读法：`Private Data` 里若出现大块且 `Type` 显示为 Heap / Mapped / Custom，Heap 归堆、Mapped 归映射、Custom 归裸 `VirtualAlloc`。

**局限性与常见误判**
- `.mmp` 解析格式未经本机验证（⚠️ 需实测确认），不要一开始就写解析器，先人工用 GUI 看。
- VMMap 的 "Private Data" 统计口径与 Task Manager "提交大小"**不完全相同**（前者按 VAD 归类，后者按 PrivateUsage），差值需用 2.3 交叉校验。
- 绿色版工具常被杀软误报，需白名单。

**适用优先级**：**P1**（提权环境下做"独立第三方交叉验证"极有价值，因为它同时给出堆 / 映射 / 映像 / 栈的分类）。

---

### 2.6 【P1】Sysinternals Process Explorer（进程树 + 句柄 + DLL）

**能回答什么**
- **多进程 / 多引擎架构**：哪个子进程吃了 1 GB？（Qt 常见架构：主进程 + QML 渲染进程 + 托盘 / 服务进程）
- 句柄泄漏（`.Properties` → Handle 列表）
- DLL 列表：谁引入了可疑的第三方库。

**逐字可用的命令行**

```powershell
# 下载并静默解压（免安装）
$zip = "$env:TEMP\ProcessExplorer.zip"
Invoke-WebRequest -Uri 'https://download.sysinternals.com/files/ProcessExplorer.zip' -OutFile $zip
Expand-Archive -Path $zip -DestinationPath "$env:TEMP\ProcExp" -Force
# 提权运行 GUI（Process Explorer 本身支持以管理员身份重启）
Start-Process "$env:TEMP\ProcExp\procexp64.exe" -Verb RunAs
```

（✅ 本机实测 `https://download.sysinternals.com/files/ProcessExplorer.zip` 返回 HTTP 200。）

**前置条件与权限**
- 读取系统进程 / 提权进程 → 需要**管理员**（`-Verb RunAs`）。
- 免安装、无需重启。

**输出物与解读**
- GUI：进程树 → 右键 `Properties` → `Memory` 页给出 **Working Set / Commit Size / Peak WS / Page File**；`DLL` 页给出模块；`Handle` 页给出句柄类型计数。
- **可把 PE 的 "Commit Size" 当作跨工具对账基准**（第三方口径交叉验证）。

**局限性与常见误判**
- PE 的 Commit Size ≈ PrivateUsage，**不区分堆 / 映射**，只做进程级归因。
- PE 的 Working Set 与 Task Manager 一致（共享页会被重复计入多进程，PE 提供 `Private WS` 消除此影响）。

**适用优先级**：**P1**（多进程场景的**第一道筛子**，成本极低）。

---

### 2.7 【P1】Sysinternals RAMMap（系统级：文件缓存 / 池 / 驱动 / 内存映射）

**能回答什么**
- 系统级提交量的构成：**File Cache / Page Pool / Nonpaged Pool / Mapped Files / Driver Locked / Paged Pool**。
- 回答"这 1 GB 是不是系统 / 驱动侧的，而不是我的进程的？"

**逐字可用的命令行**

```powershell
$zip = "$env:TEMP\RAMMap.zip"
Invoke-WebRequest -Uri 'https://download.sysinternals.com/files/RAMMap.zip' -OutFile $zip
Expand-Archive -Path $zip -DestinationPath "$env:TEMP\RAMMap" -Force
Start-Process "$env:TEMP\RAMMap\RAMMap.exe" -Verb RunAs
```

（✅ `https://download.sysinternals.com/files/RAMMap.zip` HTTP 200 已验证。）

**前置条件与权限**：**需要管理员**（读 `\Device\PhysicalMemory` 等系统信息）；免安装。

**输出物与解读**
- `Use Empty Working Set` 按钮（把系统文件缓存清到最小，用于观察"真实应用占用"）。
- `File Summary` 的 `Memory Use` 列区分 `Process Private` / `Mapped File` / `Shareable`。
- 关键读法：`Page Pool` + `Nonpaged Pool` 异常大 → 驱动泄漏（本机实测池约 2.2 GB，**已经偏高**）。

**局限性与常见误判**
- 只给系统级视图，**定位不到"哪个进程"**（File Summary 里的进程列可作粗略线索）。
- "Empty Working Set" 会让整机短暂变慢，别在用户机器上随手点。

**适用优先级**：**P1**（Q1 的判定工具：先分清进程内 vs 系统级）。

---

### 2.8 【P1】ETW Kernel-Memory 提供程序（分页池 / 非分页池 归因）

**能回答什么**
- **"是不是内核池泄漏、是哪只驱动"**——分页池 / 非分页池的 **Tag** 级归因（`NDND`、`MmSt`、`Proc`…），这是 RAMMap 和任务管理器都给不了的粒度。
- 内核分配栈。

**逐字可用的命令行**

```powershell
# 以管理员 PowerShell 运行
logman create trace MemPool -p "Windows Kernel-Memory" -ets -o "$env:TEMP\mempool.etl" -ow
# 复现问题
logman stop MemPool -ets
# 查看会话
tracelog.exe -l
# 解析 ETL -> 文本（本机 tracelog.exe 不在 PATH，需用全路径）
& "C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\tracelog.exe" "MemPool" -o "$env:TEMP\mempool_parsed.txt" -of TXT -y
```

> ✅ 本机实测：`tracelog.exe` / `tracefmt.exe` **存在于** `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`（**不在 PATH**），`tracedump.exe` **不存在**，`wstracedump.exe` 存在。`logman` 是系统自带，可用。

**前置条件与权限**：**需要管理员**（内核提供程序）；无需被测程序带符号（内核栈需要符号则另说）。

**输出物与解读**
- `.etl` + `tracelog -of TXT` 的文本；**没有 WPA/xperf 时这是本机唯一可用的 ETL 后处理路径**。
- 关键字段：`PoolTag`、`AllocatedBytes`、`CallStack`、`TimeStamp`。按 `PoolTag` 聚合即可得出"哪个 Tag 吃了 800 MB"。
- ⚠️ `tracelog -of TXT` 只能给文本，**没有图形化的栈树**；真要做栈聚合需要装 Windows Performance Toolkit（见 3 章）。

**局限性与常见误判**
- 内核栈符号化需要微软符号服务器（✅ 本机实测 `https://msdl.microsoft.com/download/symbols/` HTTP 200 可达），且需要设置 `_NT_SYMBOL_PATH`。
- 不回答"用户态 1 GB"的问题（只管内核池）。

**适用优先级**：**P1**（仅当 Q1 判定为"系统级"时启用）。

---

### 2.9 【P1】UMDH（用户态堆分配归因，带调用栈）

**能回答什么**
- **"这 1 GB 里有多少是堆分配的？分别是谁分配的？"** UMDH 给出**每次分配的大小 + 完整调用栈**，是"堆归因"的黄金标准。
- 支持两次快照对比（`umdh -n a.txt / umdh -n b.txt`）直接看增量。

**逐字可用的命令行**

```powershell
# 1) 开启"用户模式栈跟踪数据库"（UMDH 前置条件，需要管理员）
gflags.exe /i yourapp.exe +ust
# 2) 抓堆快照（需要管理员）
umdh.exe -p 1234 -n "$env:TEMP\heap1.txt"
# 3) 复现问题后再次抓取
umdh.exe -p 1234 -n "$env:TEMP\heap2.txt"
# 4) 对比两次快照
umdh.exe -n "$env:TEMP\heap1.txt" "$env:TEMP\heap2.txt" > "$env:TEMP\heap_diff.txt"
# 5) 关闭
gflags.exe /i yourapp.exe -ust
```

**前置条件与权限**
- **需要管理员**（gflags 写 IFEO 注册表；UMDH 抓其他进程）。
- **UMDH 必须先由 gflags 打开 UST（User Stack Trace Database）**，官方文档明确："Before using UMDH to display the stack trace data, you must use GFlags to configure your system properly."（✅ 已核对官方页面原文）
- **需要被测程序带匹配的 PDB**（否则栈只有模块 + 偏移）。
- UMDH 在 "Debugging Tools for Windows" 里，**本机未安装**（见 3 章）。

**输出物与解读**
- 文本报告：每个分配点的 `AllocatedBytes` / `OverheadBytes` / `Stack`。
- 关键读法：按 `Stack` 的**调用点**聚合 `AllocatedBytes` → "哪个函数申请了 600 MB"。⚠️ UMDH 文本 / CSV 的列名以实际输出为准（需实测确认）。
- **注意 UMDH 是快照式**：会短暂冻结进程（1 GB 进程可能有秒级停顿）。

**局限性与常见误判**
- UMDH 只看**堆**，看不到 `VirtualAlloc` 直分配（→ 配合 2.4）。
- UMDH 自身会给目标进程加内存，重复抓取要间隔开。
- 未开 UST 时 UMDH 只会给出"无栈"的结果，**容易误判为"没有堆泄漏"**。

**适用优先级**：**P1**（堆占比 > 50% 时，这是最直接的归因手段）。

---

### 2.10 【P1】WinDbg 调试器扩展：`!heap` / `!vad` / `!address` / `!vtop` / `!process`

**能回答什么**
- `!heap -s`：**所有堆段的全局视图**（堆总数、各段已用 / 空闲）→ 回答"是不是堆"。
- `!heap -a <addr>`：**某个地址属于哪个堆块**（分配大小、用户栈）→ 回答"这 1 GB 的这块是谁分配的"。
- `!vad`：**VAD 树**（比 VirtualQueryEx 更全：含保护属性、是否 shareable、VAD 用途）。
- `!address <addr>`：地址 → 归属（堆块 / 映像 / 栈 / 自由区）。
- `!vtop`：虚拟地址 → 物理地址 + 页表层次 → 回答"是不是被锁定页 / 大页占着"。
- `!process`：进程的 VAD 摘要。

**逐字可用的命令（WinDbg/CDB 会话内）**

```text
!heap -s                       所有堆段摘要
!heap -a 000001F4'12345678     指定地址的堆块详情（含分配栈）
!heap -p -a <addr>             含页保护
!vad                          VAD 树
!vad <addr>                   单个 VAD 详情
!address <addr>               地址归属总览
!vtop 0 <addr>                虚拟地址 -> 物理地址 / 页表
!process                      进程 VAD 摘要
!pte <addr>                   页表项
lm                            模块列表
```

**前置条件与权限**
- 需要 **Debugging Tools for Windows**（WinDbg/cdb）→ **本机未安装**（3 章）。
- 分析**本进程**的 dump 不需要管理员；附加到运行中的提权进程需要管理员。
- 需要匹配的 **PDB**（否则栈不符号化）。

**输出物与解读**
- `!heap -s` 关键列：`Heap`（堆地址）、`Segment`（段）、`Addr`（段地址）、`Begin/End`、`Allocated`（已分配字节）、`Committed`、`Free`、`Size`、`Reserved`。
  - **读法**：`Allocated` 累加 ≈ 堆的总占用；`Committed > Allocated` 说明碎片 / 内部开销大。
- `!heap -a` 的 `Entry 0x... User allocated heap block` → `size=` → `Stack:`（分配栈）。
- `!vad` 输出里的 `Type=` / `Protect=` / `Shareable` 用来区分 Image / Mapped / Private。
- `!vtop` 显示 `PTE`（是否写 / 是否在内存）、物理帧号；配合它可以确认页是否被锁定。

**局限性与常见误判**
- 需要 dump 或附加，**dump 里只有快照**（分配栈信息在 UMDH 模式下才有）。
- `!heap -a` 只对**堆**地址有效；对 `VirtualAlloc` 直分配地址会报 "Invalid heap address"。
- ⚠️ 用户模式下 `!vad` 的具体变体（是否需要 `-m`）需实测确认。

**适用优先级**：**P1**（拿到 dump 后的离线精析，与 UMDH 互补）。

---

### 2.11 【P1】gflags + PageHeap（full page heap / tail check / standard options）

**能回答什么**
- **不是**"这 1 GB 在哪"，而是"**这 1 GB 是不是有越界写 / 未初始化读导致碎片化**"——堆行为异常（分配了却释放不掉、堆被碎片撑大）的根因。
- `+hpa`（full page heap）给每个分配加保护区，**溢出立刻触发异常并定位到分配点**，是"内存明明释放了但提交量不降"类问题的终极定位手段。

**逐字可用的命令**

```powershell
# 标准页堆（standard page heap，单进程）
gflags.exe /p /enable yourapp.exe
# 完整页堆（full page heap）
gflags.exe /i yourapp.exe +hpa
gflags.exe /p /enable yourapp.exe /full
# 全系统所有进程（谨慎，需管理员）
gflags.exe /r +hpa
gflags.exe /k +hpa
# 常用其他标志（Image File Execution Options）
#   +ust = 开启用户模式栈跟踪数据库（UMDH 前置条件）
#   /t   = 尾检查 (tail check)
gflags.exe /i yourapp.exe +hpa +ust
# 查看当前设置
gflags.exe /p yourapp.exe
# 关闭
gflags.exe /p /disable yourapp.exe
gflags.exe /i yourapp.exe -hpa -ust
```

> ✅ 官方文档原文（gflags-and-pageheap 页）已核对：
> - "To enable standard page heap verification for one process, use **gflags /p /enable *ImageFileName***."
> - "To enable full page heap verification for one process, use **gflags /i *ImageFileName* +hpa** or **gflags /p /enable *ImageFileName* /full**."
> - "To enable standard page heap verification for all processes, use **gflags /r +hpa** or **gflags /k +hpa**."
> - "PageHeap functionality is only active if PageHeap verification was enabled before the image was launched."
> （📄 官方文档；⚠️ 本机无 gflags，未实测）

**前置条件与权限**
- **需要管理员**（写 IFEO 注册表）。
- **必须在进程启动前设置**，且**需要重启被测程序**。
- 需要被测程序的 PDB 才能给出有意义的堆栈。
- **full page heap 会显著增加内存占用**（每分配多一整页），1 GB 业务进程可能变成数 GB。

**输出物与解读**
- 异常时弹出 "heap corruption" 弹窗 + dump，堆栈直接指向**破坏者**。
- 正常模式下（无异常）说明"没有越界写"，可以**排除**一类原因。

**局限性与常见误判**
- 会显著改变内存布局与占用，**不能用来量化"这 1 GB 是多少"**，只能定性。
- 性能下降明显（full page heap 尤其），不适合在生产包上长时间跑。
- 开了 `+ust` 后 UMDH 才能出栈（2.9）。

**适用优先级**：**P1**（当"释放不掉"且怀疑堆损坏 / 碎片时；作为**证伪型**手段很有价值）。

---
### 2.12 【P1】WPR/WPA：Heap / VirtualAllocation / HeapSnapshot / ResidentSet 采集

**能回答什么**
- ETW 级的**时间维度**：分配发生在什么时候、哪个调用栈、多大、多久没释放。
- `Heap` profile = 堆分配事件（含调用栈）；`VirtualAllocation` profile = VirtualAlloc 调用事件；`HeapSnapshot` profile = 堆快照事件。
- 与 UMDH 的区别：WPR 是**持续追踪**，能看到"分配 → 释放"的完整生命周期，能识别"分配了但永远不释放"。

**逐字可用的命令**

```powershell
# 以管理员运行
wpr.exe -start Heap -filemode
# 或同时采集多个配置
wpr.exe -start Heap -start VirtualAllocation -filemode
# 复现问题后停止并保存
wpr.exe -stop "$env:TEMP\mem.etl"
# 状态 / 取消
wpr.exe -status
wpr.exe -cancel
```

> ✅ 本机实测：`wpr.exe` 位于 `C:\Windows\system32\wpr.exe`（版本 10.0.26100），`wpr -profiles` 列出 `Heap`、`Pool`、`VirtualAllocation`、`GPU`、`Handle`、`HeapSnapshot`、`ResidentSet` 等内置配置。
> 📄 官方文档语法：`wpr -start <profile> [-start <profilen>]... [-filemode] [-recordtempto <temp folder path>] ...`（已核对官方 WPR 命令行页）
> ❌ **本机实测（非管理员）**：
> - `wpr -start GeneralProfile -filemode` → 失败，`Error code: 0xc5585011`，"Failed to enable the policy to profile system performance."
> - `wpr -start Heap -filemode` → 失败，`Error code: 0x80070005`，"Access is denied."
> - `wpr -status` → "WPR is not recording"；`wpr -cancel` → `0xc5583000`，"There are no trace profiles running."
> **结论：本机 WPR 必须提权才能使用。**

**前置条件与权限**
- **需要管理员**（✅ 已实测确认本机非管理员下必然失败）。
- 无需被测程序带符号（但没有 PDB 就只有模块 + 偏移）。
- 采集本身对被测程序影响很小（Heap profile 有一定开销）。

**输出物与解读**
- `.etl` 文件。**本机没有 WPA/xperf** → 用 Kits 自带 `tracelog.exe` 转文本：

```powershell
& "C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\tracelog.exe" "$env:TEMP\mem.etl" -o "$env:TEMP\mem.txt" -of TXT -y
```

  ⚠️ 文本模式看不到栈树聚合，**强烈建议安装 Windows Performance Toolkit（WPA）**（3 章）。
- WPA 中的关键列：`Size`、`Allocation`（堆）、`Stack`、`HeapName`；按 Stack 聚合即"分配点 Top-N"。

**局限性与常见误判**
- ETL 体积可能巨大（Heap profile 在高频分配下）。
- `Heap` profile 默认跟踪**所有进程**，需用自定义 WPRP 或 WPA 过滤。
- **无 WPA 就只能得到文本，价值大幅折损**——这是本机当前最大的工具缺口。

**适用优先级**：**P1**（提权环境 + 装了 WPA 后价值跃升）。

---

### 2.13 【P1】Application Verifier（堆 + 锁 + 句柄）

**能回答什么**
- 打开后能**主动制造**堆损坏并立刻抓到破坏点（比 PageHeap 更激进、覆盖面更广）。
- "Handles" provider 可以抓**句柄泄漏**。
- 对**未分配 / 已释放内存的访问**立即报错。

**逐字可用的命令**

```powershell
# 以管理员运行
appverif.exe -enable Heaps -for yourapp.exe
appverif.exe -enable Handles -for yourapp.exe
appverif.exe -enable Loops -for yourapp.exe
appverif.exe -disable Heaps -for yourapp.exe
# GUI 版本（需要 appverifui.exe，本机未安装）
appverifui.exe
```

> ✅ 本机实测：`C:\Windows\System32\appverif.exe` **存在**；**非管理员启动失败**："程序"appverif.exe"无法运行: The requested operation requires elevation"；`appverifui.exe` **不在 System32**（需从 SDK / ADK 安装）。
> ⚠️ 语法以 `appverif.exe /?` 的实际输出为准（📄 官方页在本机抓取未取到正文）。

**前置条件与权限**：**需要管理员**（✅ 实测）；需重启被测程序；**会显著增加内存占用**（页堆保护）。

**输出物与解读**：异常弹窗 + 事件日志（`Microsoft-Windows-Application-Verifier`）中的 faulting 模块与栈。

**局限性与常见误判**
- 开了之后内存曲线不可用于量化。
- 某些 provider（如 `Loops`、`Handles`）在特定应用上误报多。

**适用优先级**：**P1**（证伪型：证明"堆本身没坏"，把矛头转向"分配点 / 引用计数 / Qt 缓存"）。

---

### 2.14 【P2】Visual Studio 诊断工具（进程内存快照对比 / Native Memory）

**能回答什么**
- 调试器内直接看**本进程的内存快照对比**（Snapshot 1 vs Snapshot 2），对托管代码是黄金工具。
- 对**原生（native）代码**：VS2022 起微软已移除经典的 "Native Memory" 分配跟踪视图，VS 诊断器里能拿到的是 **Diagnostics Hub 的进程 / 事件数据**，原生内存分析需转向 WPT / UMDH / 自研探针。

**逐字可用的操作**
- VS 附加调试 → `Debug` → `Windows` → `Diagnostic Tools` → `Memory Usage`（对 .NET 应用可做快照对比）。
- 原生内存：VS 2026 需确认 "Native Memory" 视图是否在你的 SKU 中存在。⚠️ **需实测确认**：本机 VS2026 Community 的 `Common7\IDE\CommonExtensions\Platform\DiagnosticsHub\` 下**存在** `Microsoft.DiagnosticsHub.Runtime.dll` 与 `Team Tools\DiagnosticsHub\Collector\VSDiagnostics.exe`（✅ 已确认文件存在），但**未验证**其原生内存快照能力。

**前置条件与权限**：附加到**自己启动**的进程不需要管理员；附加到提权进程需要。

**局限性与常见误判**
- **VS 诊断器是"按需附加 + 快照"模型**，与"生产环境持续采样"不兼容。
- 原生内存能力在各版本中摇摆，别把它当主线手段。

**适用优先级**：**P2**（辅助；对本项目的 native / Qt 场景**不作为主力**）。

---

### 2.15 【P0】DbgHelp：栈回溯与符号化

**能回答什么**
- 2.4 的 in-process 追踪与 2.9 / 2.12 的后处理，都依赖"地址 → 符号"这一步。
- 离线解析 dump 也依赖它。

**逐字可用的 API**

```cpp
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

// 1) 初始化符号处理器（进程内只需一次）
SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
HANDLE hProc = GetCurrentProcess();
if (!SymInitialize(hProc, nullptr, TRUE)) { /* GetLastError() */ }

// 2) 地址 -> 符号
DWORD64 addr = (DWORD64)frame;
SYMBOL_INFO sym{}; sym.SizeOf = sizeof(SYMBOL_INFO); sym.MaxNameLen = MAX_SYM_NAME;
DWORD64 disp = 0;
if (SymFromAddr(hProc, addr, &disp, &sym)) {
    // sym.Name, disp
}

// 3) 地址 -> 模块 + 偏移（做"基址+偏移"指纹时最省事）
IMAGEHLP_LINE64 line{}; line.SizeOf = sizeof(line);
DWORD disp2 = 0;
if (SymGetLineFromAddr64(hProc, addr, &disp2, &line)) {
    // line.FileName, line.LineNumber
}

// 4) 栈回溯（需要 frame pointer 或 unwind 信息）
StackWalk64(...)
```

**前置条件与权限**：无需权限；需要**匹配的 PDB**（本仓库 Debug 构建可直接产出 PDB）。

**输出物与解读**：`模块名!符号+偏移`。

**局限性与常见误判**
- 没 PDB 时 `SymFromAddr` 只能给出导出符号（`module!ordinal`），**偏移才是稳定 key**。
- `SymInitialize` 会占内存（几十 MB 级），在 1 GB 问题的进程里要留意。

**适用优先级**：**P0**（归因链条的基础设施）。

---

### 2.16 【P1】D3D11 / DXGI：GPU 显存与 Live Object 调试层

**能回答什么**
- "这 1 GB 是不是**显存**（GPU 侧）而不是进程内存？"
- "是不是有 **D3D 资源 / 设备对象泄漏**（Live Object 一直不释放）？"

**逐字可用的 API**

```cpp
#include <dxgi1_4.h>   // IDXGIAdapter3
#include <d3d11_4.h>   // ID3D11Device4 / ID3D11Debug

// 1) 查询显存预算与使用量（每个适配器）
IDXGIFactory4* factory = nullptr;
CreateDXGIFactory1(IID_PPV_ARGS(&factory));
for (UINT i = 0; ; ++i) {
    IDXGIAdapter3* adapter = nullptr;
    if (factory->EnumAdapters1(i, reinterpret_cast<IDXGIAdapter1**>(&adapter)) == DXGI_ERROR_NOT_FOUND) break;
    DXGI_MEMORY_SEGMENT_GROUP seg{};  UINT budget = 0, current = 0;
    adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &seg, &budget, &current);
    printf("adapter %u: budget=%uMB current=%uMB\n", i, budget >> 20, current >> 20);
    adapter->Release();
}
factory->Release();

// 2) 打开调试层并报告"仍然存活"的 D3D 对象
D3D11_CREATE_DEVICE_DEBUG dbg{};
dbg.Enable = TRUE;
dbg.EnableLayering = TRUE;
dbg.DebugFlags = D3D11_CREATE_DEVICE_DEBUG_ENABLE_ALL;
ID3D11Device* dev = nullptr;
D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, D3D11_SDK_VERSION, &dev, nullptr, &dbg);
ID3D11Debug* d3dDebug = nullptr;
dev->QueryInterface(IID_PPV_ARGS(&d3dDebug));
d3dDebug->ReportLiveDeviceObjects(D3D11_RLDO_SUMMARY);      // 汇总
d3dDebug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL);      // 逐对象
// ReportLiveDeviceObjects 只能在本进程且调试层开启时调用
```

（📄 官方文档：<https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11debug-reportlivedeviceobjects>、<https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiadapter3-queryvideomemoryinfo>；⚠️ 本机未编译验证）

**前置条件与权限**
- 调试层需要 `D3D11_CREATE_DEVICE_DEBUG`（Debug 版运行时或安装了 Graphics Tools 的 D3D11 调试层）。
- `ReportLiveDeviceObjects` **只能在本进程内**调用（跨进程需用 DXGI 抓帧 / 图形分析器）。
- 需要 GPU 驱动支持。

**输出物与解读**
- `ReportLiveDeviceObjects(D3D11_RLDO_DETAIL)` 输出每个**未释放**的 COM 对象（类型、引用数、创建者调用栈）——这是 D3D 泄漏的黄金证据。
- `QueryVideoMemoryInfo` 的 `CurrentUsage` vs `Budget`：显存接近 budget 会导致驱动内部做"降级 / 驱逐"，**表现为进程提交量与工作集异常波动**。

**局限性与常见误判**
- **显存不计入进程 PrivateUsage**，所以"显存 1 GB"不会体现在 Task Manager 的"提交大小"里；用户看到的 1 GB 若是显存，则问题在另一条线上。
- 但**显示驱动会把显存映射进用户地址空间**，这类映射在 VAD 里是 `MEM_MAPPED`，**不计入 PrivateUsage**——用 2.1 分桶即可区分。

**适用优先级**：**P1**（当 VAD 显示大量 `MEM_MAPPED` 或 RHI 相关模块时；也用于 2.18 的 software 后端二分）。

---

### 2.17 【P0】系统级提交量与提交上限：性能计数器 / CIM / `GetPerformanceInfo` / `NtQuerySystemInformation`

**能回答什么**
- "1 GB 是进程的还是系统的？"
- "提交量离上限还有多远？（页文件不够导致的提交失败、内存分配失败）"
- "内核池是不是在漏？"

**逐字可用的命令（免管理员）**

```powershell
# 1) 性能计数器（最快，本机已验证可用）
Get-Counter '\Memory\Committed Bytes','\Memory\Commit Limit','\Memory\Pool Paged Bytes','\Memory\Pool Nonpaged Bytes','\Memory\Cache Bytes','\Memory\System Driver Resident Bytes','\Memory\System Code Resident Bytes'
# 按进程看提交量（实测可用）
Get-Counter '\Process(*)\Private Bytes' |
  Sort-Object CookedValue -Descending |
  Select-Object -First 10 InstanceName, @{n='MB';e={[math]::Round($_.CookedValue/1MB,1)}}
```

> ✅ 本机实测：`\Memory\*` 与 `\Process(*)\Private Bytes` 均可读，无需管理员。

```powershell
# 2) CIM 类（64 位数值，比 Get-Counter 更适合存档）
Get-CimInstance Win32_PerfRawData_PerfOS_Memory |
  Select-Object CommittedBytes, CommitLimit, CommitPeak, PoolPagedBytes, PoolNonpagedBytes, SystemCacheResidentBytes
```

> ✅ 本机实测：`CommittedBytes=39588573184`、`CommitLimit=52492627968`、`PoolPagedBytes=1161998336`、`PoolNonpagedBytes=1031593984`。

**逐字可用的 API（C++，已实测编译运行）**

⚠️ **重要纠错（本机实测）**：`GetPerformanceInfo` 的行为与公开文档不一致，且**单位是"页"不是"字节"**：

```cpp
#include <psapi.h>
// 本机实测：cb 必须 >= 104；传 56（文档结构体大小）会返回 ERROR_BAD_LENGTH(24)
BYTE raw[104]{};                       // 或更大的缓冲区
DWORD cb = 104;
if (!GetPerformanceInfo((PPERFORMANCE_INFORMATION)raw, cb)) { /* GetLastError() */ }

// x64 实测布局（8 字节字段，单位 = 页数）：
//  off  8  CommitTotal(页)        off 32  PhysicalTotal(页)
//  off 16  CommitLimit(页)        off 40  PhysicalAvailable(页)
//  off 24  CommitPeak(页)         off 48  SystemCache(页)
//  off 56  KernelTotal(页)        off 64  KernelPaged(页)
//  off 72  KernelNonpaged(页)     off 80  PageSize(字节)
//  off 88+ HandleCount / ProcessCount / ThreadCount
uint64_t pageSize         = *(uint64_t*)(raw + 80);
uint64_t commitLimitBytes = *(uint64_t*)(raw + 16) * pageSize;   // 必须乘 PageSize
uint64_t commitTotalBytes = *(uint64_t*)(raw +  8) * pageSize;
uint64_t kernelPagedBytes = *(uint64_t*)(raw + 64) * pageSize;
```

> ✅ **交叉验证（本机实测）**：`CommitLimit` 原始值 12,815,583 × 4096 = **52,492,627,968**，与性能计数器 `\Memory\Commit Limit` **逐位一致**；`KernelPaged` 286,189×4096 = 1,172,230,144 ≈ 计数器 `Pool Paged Bytes` 1,168,396,288（采样时刻差异）；`KernelNonpaged` 251,520×4096 = 1,030,225,920 ≈ 计数器 1,029,865,472。
> ⚠️ **因此：不要把 `GetPerformanceInfo` 的值当字节用，必须 × PageSize。** 这条坑会让"系统提交量"算出 1000 倍的偏差。

```cpp
// NtQuerySystemInformation(SystemPerformanceInformation = 2)
// ⚠️ 本机实测：本 build 返回 376 字节，公开的字段偏移表不适用；
//    缓冲区中找不到与 \Memory\Committed Bytes 精确匹配的 64 位值。
//    => 必须在运行时用性能计数器做标定，不要硬编码偏移。
typedef LONG (NTAPI *PFN_NtQSI)(ULONG, PVOID, ULONG, ULONG*);
HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
auto ntQsi = (PFN_NtQSI)GetProcAddress(ntdll, "NtQuerySystemInformation");
BYTE spi[1024]{}; ULONG spiLen = 0;
ntQsi(2, spi, sizeof spi, &spiLen);       // spiLen 本机 = 376
```

**前置条件与权限**：✅ 性能计数器与 CIM **免管理员**；`GetPerformanceInfo` / `NtQuerySystemInformation` 也**不需要特权**。

**输出物与解读 / 局限**
- `Committed Bytes` 涨但所有进程 `Private Bytes` 没涨 → 内核池 / 驱动提交（转 2.8）。
- `Commit Limit` 逼近 `Committed Bytes`（本机 38.7 / 48.9 GB）→ 提交失败风险（分配返回 `ERROR_COMMITMENT_LIMIT`），表现为"随机分配失败"，与泄漏症状不同，要区分。
- `GetPerformanceInfo` 的字段布局随 build 变化 → **务必用计数器交叉验证后再用**（给出上面的做法）。
- 性能计数器默认返回 `double`，**超过 2^53 才有精度问题**（52 GB 没问题），但存档建议走 CIM 的 64 位字段。

**适用优先级**：**P0**（每次测量都应同时记录系统级数字）。

---

### 2.18 【P2】Qt 侧定位手段（QSG 纹理图集 / 组件缓存 / GC / 资源释放 / 渲染后端二分）

**能回答什么**
- "1 GB 是不是 **QML 组件缓存 / 元数据**？"
- "是不是 **场景图纹理图集（atlas）** 没释放？"
- "是不是 **RHI 后端（D3D11）** 带来的？"

**逐字可用的 API（Qt 6.8）**

```cpp
#include <QQmlEngine>
#include <QQuickWindow>

// 1) 清理不再使用的 QML 组件缓存（释放组件元数据）
m_engine->trimComponentCache();

// 2) 触发 GC，回收 QML 引擎侧的 JS 对象
m_engine->collectGarbage();

// 3) 释放引擎拥有的资源（图片、组件等）
m_engine->releaseResources();

// 4) 统计存活的 QQuickWindow 数量（窗口没销毁 = 交换链 / 纹理不释放）
int windows = 0;
for (QWindow* w : QGuiApplication::topLevelWindows())
    if (auto qw = qobject_cast<QQuickWindow*>(w)) ++windows;
```

> 📄 官方文档已核对 `trimComponentCache()` 语义："Trims the engine's internal component cache. This function causes the property metadata of any loaded components which are not currently in use to be destroyed."（<https://doc.qt.io/qt-6/qqmlengine.html>）
> ⚠️ 本机未做 Qt 侧实测（需在真实多页面项目上跑）；`QSG_RHI_BACKEND` 的具体取值（`software` / `d3d11` / `opengl`）⚠️ 需实测确认。

**逐字可用的操作命令**

```powershell
# 二分隔离：软件渲染 vs D3D11
$env:QSG_RHI_BACKEND='software'
.\yourapp.exe
# 另一路
$env:QSG_RHI_BACKEND='d3d11'
.\yourapp.exe
# 打开 Qt 的渲染日志（与内存快照对齐）
$env:QT_LOGGING_RULES='qt.scenegraph.general=true;qt.rhi.*=true'
```

> ⚠️ 需实测确认：环境变量名与取值以 Qt 6 文档为准。本仓库第一阶段已用 `--show-window` 对比离屏 / 交换链，说明"渲染路径"本身对工作集影响巨大（+40~50 MB / 窗口），这条线索在 1 GB 量级上同样成立。

**输出物与解读 / 局限**
- `trimComponentCache()` 只清**未被使用**的组件元数据；如果 QML 页面还被某个 `QQmlComponent` / `QQmlExpression` 引用着，缓存不会掉。
- `collectGarbage()` 只影响 **QML / JS 侧**对象，**不影响** C++ 侧持有的 `QQuickItem*`、纹理、`QImage`。
- 纹理图集（atlas）是 `QSGTextureAtlas` 内部实现，**没有稳定的公开统计接口**；只能通过渲染统计或直接对比工作集增量来间接观察 → ⚠️ 需实测确认是否有可用的 debug 输出开关。
- `releaseResources()` 会连带释放引擎持有的图片 / 组件，**对已显示的窗口可能有副作用**，需在可控时机调用。

**适用优先级**：**P2**（在"按地址定位"已经指向 Qt 框架内部之后使用）。

---

### 2.19 【P2】句柄 / GDI / USER 对象泄漏

**能回答什么**
- "1 GB 是不是**泄漏的句柄对应的 USER / GDI 共享内存**？"（每个 USER 对象 / GDI 对象背后有内核内存，且会体现在系统级提交量上）
- "GDI 句柄是不是没释放？"

**逐字可用的命令**

```powershell
# 句柄计数（本机实测可用）
Get-Process -Id 1234 | Select-Object Id, HandleCount
# USER / GDI 对象数（Win32 性能计数器）
(Get-Counter '\Process(*)\Handle Count').CounterSamples | Where-Object { $_.InstanceName -eq 'yourapp' }
# 提权后用 Process Explorer 的 Handle 页按类型分组，或用 GDIView（Sysinternals）
# Sysinternals GDIView: https://download.sysinternals.com/files/GDIView.zip
```

> ✅ 本机实测：`Get-Process` 的 `HandleCount`、`\Process(*)\Handle Count` 计数器可读。

**输出物与解读 / 局限**
- `GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS | GR_USEROBJECTS)` 可直接查本进程的 GDI / USER 对象数（需在 C++ 侧调用）。
- 句柄泄漏通常导致**系统级**提交量增长（每句柄背后的内核内存），而不是进程 PrivateUsage —— 所以它属于 **Q1 的"系统级"分支**。
- ⚠️ 需实测确认：`GetGuiResources` 对 Qt Quick 应用的实际计数意义（QQuickWindow 每帧渲染会临时占用 GDI 对象）。

**适用优先级**：**P2**。

---

### 2.20 【P1】内存转储（full dump）→ 离线精析

**能回答什么**
- 一次性冻结"1 GB 到底是什么"的**全量现场**：所有 VAD、堆段、模块、栈。
- 之后的 `!heap` / `!vad` / `!address` / 第三方工具都在 dump 上做，**无需再动活进程**。

**逐字可用的命令**

```powershell
# 方式 A：任务管理器 GUI（"创建转储文件"，同用户进程可免管理员）
# 方式 B：Sysinternals ProcDump（推荐，可控）
$zip = "$env:TEMP\ProcDump.zip"
Invoke-WebRequest -Uri 'https://download.sysinternals.com/files/ProcDump.zip' -OutFile $zip
Expand-Archive -Path $zip -DestinationPath "$env:TEMP\ProcDump" -Force
& "$env:TEMP\ProcDump\procdump64.exe" -accepteula -ma 1234 "$env:TEMP\app.dmp"
# 方式 C：WER 本地转储（写注册表，需管理员）
#   HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\yourapp.exe
#     DumpFolder = D:\dumps ; DumpType = 2 (Full)
```

> ✅ 本机实测：`comsvcs.dll, MiniDump` 路线**失败**（未提权、未产出文件），**不建议依赖**。
> ⚠️ `procdump -ma` 的具体开关需实测确认（`-accepteula` / `-ma` 是通行用法）。

**前置条件与权限**：同用户进程免管理员；提权进程需管理员。

**输出物与解读**
- `.dmp` 文件（1 GB 进程的全量 dump 会有几 GB）。
- 离线分析用 WinDbg/cdb（**本机未安装** → 3 章）。

**局限性与常见误判**
- dump 会**冻结进程**一段时间并产生巨大磁盘 I/O。
- 全量 dump 里的"分配栈"信息有限（堆块栈需要 UMDH/UST 模式才有）——**dump ≠ 分配栈**。

**适用优先级**：**P1**（作为"把现场固定下来"的手段，配合 2.10 离线分析）。

---

### 2.21 【P2】多进程 / 多引擎架构层面的排查

**能回答什么**
- "1 GB 是 QML 引擎进程，还是渲染子进程，还是 WebView / 托盘 / 服务进程？"
- "是单引擎累积，还是每开一个窗口就多一份？"

**逐字可用的操作**

```powershell
# 1) 全进程提交量排名
Get-Counter '\Process(*)\Private Bytes' |
  Sort-Object CookedValue -Descending |
  Select-Object -First 15 InstanceName, @{n='MB';e={[math]::Round($_.CookedValue/1MB,1)}}

# 2) 进程树（谁是谁的子进程）
Get-CimInstance Win32_Process | Select-Object ProcessId, ParentProcessId, Name, WorkingSetSize |
  Sort-Object ParentProcessId

# 3) psutil（已装）做父进程归因
python -c "import psutil; [print(p.pid, p.ppid(), p.name(), round(p.memory_info().private/1e6,1)) for p in psutil.process_iter(['name'])]"
```

> ✅ 本机实测：`psutil` 7.2.2 已安装；`psutil.Process().memory_full_info()` 在 Windows 上返回字段 `rss/vms/uss/private/pagefile/wset/peak_wset/...`（**注意：Windows 上没有 `pss` / `swap` 字段**，用 `private` 代表 PrivateUsage）。
> ✅ 实测：`psutil.Process(pid).memory_maps(grouped=True)` 可用，返回每个映射的 `rss` 与 `path`——这是**免管理员版的"VMMap-lite"**，非常适合在本项目里做快速分桶。

**输出物与解读 / 局限**
- `memory_maps(grouped=True)` 的 `path` 字段：匿名映射为 `''`，文件映射为文件路径，镜像为 `*.dll`。
- 局限：psutil 的 `memory_maps` 是**按映射聚合**的，精度不如 VAD 逐区域，且 Windows 上部分系统映射可能不完整。

**适用优先级**：**P2**（架构层第一道筛子，尤其当真实项目是"多 QML 页面 / 多进程"时）。

---

### 2.22 【P0】性能计数器 / PDH 自建采样器（把"提交量曲线"变成可对齐的时间轴）

**能回答什么**
- 把**系统级 + 进程级 + Qt 日志**对齐到同一条时间轴上：谁在什么时候涨了 200 MB。

**逐字可用的命令**

```powershell
# 采样 60 秒，每秒一行，输出 CSV
$out = "$env:TEMP\mem_timeline.csv"
'Time,CommittedBytes,CommitLimit,PoolPaged,PoolNonpaged,ProcPrivate' | Set-Content $out
1..60 | ForEach-Object {
    $c = Get-Counter '\Memory\Committed Bytes','\Memory\Pool Paged Bytes','\Memory\Pool Nonpaged Bytes','\Process(yourapp*)\Private Bytes'
    $map = @{}
    foreach ($s in $c.CounterSamples) { $map[($s.Path -split '\\')[-1]] = [int64]$s.CookedValue }
    ('{0},{1},{2},{3},{4},{5}' -f (Get-Date -Format 'HH:mm:ss'),
        $map['committed bytes'], $map['commit limit'], $map['pool paged bytes'],
        $map['pool nonpaged bytes'], $map['private bytes']) | Add-Content $out
    Start-Sleep -Seconds 1
}
Get-Content $out
```

> ⚠️ 需实测确认：`Get-Counter` 对 `\Process(yourapp*)` 的通配实例名在多实例 / 同名场景下的展开行为（必要时改用 CIM `Win32_PerfFormattedData_PerfProc_Process`）。

**输出物与解读**
- CSV 时间轴；把本仓库 `src/main.cpp` 里"每条 Qt 日志带内存快照"的机制对齐到这条时间轴，即可回答"哪一步操作导致涨内存"。

**局限性与常见误判**
- `Get-Counter` 每次调用有 100 ms ~ 1 s 开销，高频采样需改用 PDH API 直连（`PdhOpenCounter` / `PdhCollectQueryData`）。

**适用优先级**：**P0**（时间轴是所有归因的骨架）。

---

## 3. 本机工具可用性审计表

> ✅ 全部为本机实测结果（2026-12-04）。"可用于交叉验证"指在多工具对账中作为**独立第二信源**。

| 工具 | 状态 | 获取方式 | 需要管理员 | 本项目可用作交叉验证 | 实测备注 |
| --- | --- | --- | --- | --- | --- |
| **wpr.exe** | ✅ 有（10.0.26100） | 系统自带 `C:\Windows\system32\wpr.exe` | **是**（实测非管理员失败 0x80070005 / 0xc5585011） | 是（提权后） | 内置配置含 Heap / Pool / VirtualAllocation / HeapSnapshot / ResidentSet / GPU / Handle |
| **Windows Performance Analyzer (wpa.exe)** | ❌ 无 | 装 Windows ADK 或 Store 版 "Windows Performance Toolkit" | — | — | Kits 10.0.26100.0 下**无** `Windows Performance Toolkit` 目录；`winget` 无独立包；`winget` 有 `Microsoft.WindowsADK` 10.1.28000.3481 |
| **xperf.exe** | ❌ 无 | 同上（随 WPT） | — | — | 全 Kits 无此文件 |
| **tracelog.exe / tracefmt.exe** | ✅ 有（不在 PATH） | `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\` | 否（解析 ETL 不需要） | 是（ETL→文本） | `tracedump.exe` **不存在**；`wstracedump.exe` 存在 |
| **tracerpt.exe** | ✅ 有（系统自带） | `C:\Windows\System32\tracerpt.exe` | 否 | 是（ETL→CSV/XML） | 可作为 `tracelog` 的替代后处理 |
| **Sysinternals VMMap** | ❌ 无（可下载） | <https://download.sysinternals.com/files/VMMap.zip>（✅ HTTP 200） | 读提权进程需是 | 是（堆 / 映射 / 映像分类） | 绿色 ZIP，免安装 |
| **Sysinternals Process Explorer** | ❌ 无（可下载） | <https://download.sysinternals.com/files/ProcessExplorer.zip>（✅ HTTP 200） | 是（读系统 / 提权进程） | 是（进程级 Commit 口径） | 支持 `-Verb RunAs` 自提权 |
| **Sysinternals RAMMap** | ❌ 无（可下载） | <https://download.sysinternals.com/files/RAMMap.zip>（✅ HTTP 200） | 是 | 是（系统级构成） | — |
| **Sysinternals ProcDump** | ❌ 无（可下载） | <https://download.sysinternals.com/files/ProcDump.zip> | 同用户免管理员 | — | `comsvcs MiniDump` 路线实测失败，不可用 |
| **appverif.exe** | ✅ 有（System32） | 系统自带 | **是**（实测："The requested operation requires elevation"） | 是 | `appverifui.exe` **不在** System32 |
| **appverifui.exe** | ❌ 无 | 装 Windows SDK / ADK 的 Application Verifier 组件 | 是 | — | 需确认本机 SDK 是否含该组件（⚠️ 待查） |
| **UMDH** | ❌ 无 | Debugging Tools for Windows（WinDbg 预览版 / SDK 安装程序） | **是** | 是（堆分配栈金标准） | 需配合 `gflags /i exe +ust` |
| **gflags.exe** | ❌ 无 | 同上（Debugging Tools for Windows） | **是**（写 IFEO 注册表） | — | 需在进程启动前设置 |
| **WinDbg / cdb / ntsd** | ❌ 无 | Debugging Tools for Windows / MS Store "WinDbg" | 附加提权进程需是 | 是（离线 dump 精析） | VS 里**没有** cdb / windbg（已实测） |
| **dumpchk / symchk** | ❌ 无 | Debugging Tools for Windows | — | — | — |
| **Microsoft 符号服务器** | ✅ 网络可达 | <https://msdl.microsoft.com/download/symbols/>（✅ HTTP 200） | 否 | 是 | 需设 `_NT_SYMBOL_PATH` |
| **DbgHelp (SDK)** | ✅ 有 | SDK 10.0.26100.0：`DbgHelp.h` + `dbghelp.lib`(x64) | 否 | 是（自研归因基础） | `dbgcore.lib` **不存在**；`MiniDumpWriteDump` 在 `dbghelp.lib` |
| **psapi.lib / ntdll.lib** | ✅ 有 | 同上 | 否 | 是 | — |
| **VS2026 Community** | ✅ 有 | `C:\Program Files\Microsoft Visual Studio\18\Community` | 否 | 部分 | MSVC **v14.52.37025**；DiagnosticsHub（含 `VSDiagnostics.exe`）存在；**无** cdb / windbg；`Remote Debugger\x64` 存在 |
| **Python + psutil** | ✅ 有（3.10.11 / 7.2.2） | 系统已有 | 否 | 是（`memory_maps` 分桶） | Windows 上 `memory_full_info()` **无** `pss` / `swap` 字段 |
| **Qt 6.8.3 msvc2022_64** | ✅ 有 | aqtinstall（本仓库已有 `aqtinstall.log`） | 否 | 是 | `QSG_RHI_BACKEND` 二分需实测 |
| **Windows 权限现状** | 非管理员 | — | — | — | Administrators 组为 "deny only"（UAC 过滤令牌）；**所有内核 / 提权手段都需要 IT 提权或换一台提权机器** |

### 3.1 关键缺口与补齐顺序（本机视角）

| 缺口 | 影响 | 补齐方式 | 成本 |
| --- | --- | --- | --- |
| 无 WPA / xperf | ETL 只能转文本，无法做栈树聚合 | 装 Windows Performance Toolkit（Store MSIX 或 ADK） | 低（免管理员即可安装） |
| 无 UMDH / gflags / WinDbg | 无法做堆分配栈归因 | 装 Debugging Tools for Windows | 低 |
| 无 Sysinternals | 缺第三方口径交叉验证 | 下载 3 个绿色 ZIP | 极低 |
| **非管理员** | WPR / UMDH / AppVerifier / RAMMap 全部不可用 | 提权会话，或申请一台可提权的测试机 | 需协调 |
| 无被测程序的 PDB | 一切栈归因退化到"模块 + 偏移" | 用 Debug / Release-with-PDB 构建，归档 `.pdb` 与构建 ID | 低（工程侧） |

---
## 4. "按地址定位提交内存"的标准方法论

### 4.1 核心命题

> **目标**：在运行过程中拿到一个**虚拟地址**，能够在 5 步内回答"这块内存是谁申请的"；
> 并且这个结论**在两次快照之间可比对**。

### 4.2 五步收敛法

```text
第 1 步  取地址
   │  来源：VAD 快照（2.1）里最大的 MEM_PRIVATE 块 / 增长 Top-N 块
   ▼
第 2 步  定类型
   │  VirtualQueryEx -> Type / State / Protect
   │  ├─ MEM_IMAGE  -> 第 3 步走"模块"分支（GetMappedFileNameW）
   │  ├─ MEM_MAPPED -> 第 3 步走"文件"分支
   │  └─ MEM_PRIVATE-> 第 3 步走"分配点"分支
   ▼
第 3 步  归因到"谁"
   │  A. 分配点归因：自研 hook 的"地址 -> 分配记录"表（2.4）
   │  B. 堆块归因：!heap -a <addr> / UMDH（2.9 / 2.10）
   │  C. 模块归因：GetMappedFileNameW + 模块基址（2.1 / 2.15）
   ▼
第 4 步  细分到"责任方"
   │  栈帧按模块聚合 -> 自有代码 / Qt / 第三方库 / 驱动
   ▼
第 5 步  验证与固化
   改一处再测一次，看该指纹的总量是否随之变化（因果验证）
```

### 4.3 第 1 步：怎么拿到"值得追的地址"

排序规则（**先按类型过滤，再按大小**）：

1. 只看 `State=COMMIT`（`RESERVE` 不占提交量；`FREE` 必须排除）。
2. 按 `Type` 分桶：`PRIVATE` / `MAPPED` / `IMAGE`。
3. 在 `PRIVATE` 桶内按 `RegionSize` 降序取 Top-N。
4. 重点关注 `Protect=PAGE_READWRITE(0x04)` 且 `AllocationProtect` 同为可写的块——这是"应用自己写的数据"，而非只读常量。
5. **用两次快照的差分**缩小范围：只看**新增 / 显著增长**的块（本仓库 `topGrowingRegions` 已具备雏形，但需改 key，见 4.5）。

> ✅ 本机实测的一个反直觉点：`MEM_FREE` 区域的 `RegionSize` 可达上百 GB（0x7FFE0000 级别），**任何不带 `State` 过滤的 Top-N 都是垃圾**。

### 4.4 第 2 / 3 步：类型分支的具体动作

**分支 A：MEM_IMAGE**

```powershell
# 拿到该地址所属的映像文件与基址
$sb = New-Object System.Text.StringBuilder 1024
[M2]::GetMappedFileNameW($h, [IntPtr]$addr, $sb, 1024)   # -> \Device\HarddiskVolumeX\...
```

- 再用 `SymFromAddr` / 模块列表求"地址 - 模块基址" → 落到具体函数。
- **但映像的提交量通常是固定开销**，不解释"增长型 1 GB"，除非是热加载 DLL。

**分支 B：MEM_MAPPED**

- `Path` 直接给出被映射的文件（字体、纹理、模型、数据库）。→ 找是谁 `CreateFileMapping` 的。
- 若 `Protect` 可写且是 **copy-on-write 私有**，这部分会计入 PrivateUsage → **这正是"看起来像堆、其实是映射"的陷阱**。

**分支 C：MEM_PRIVATE（本项目最可能的主战场）**

按顺序做三件事：

1. **查是否在堆上**：用 `HeapWalk`（已弃用但仍可用）或更实际地——把地址和 2.4 记录的"堆分配地址区间表"比对；命中 → 堆分配。
2. **查分配点**：在 2.4 的 hook 日志里按**地址区间**反查（分配时记录了 `[base, base+size)`）。
3. **查是不是大块 VirtualAlloc**：hook `VirtualAlloc` 的记录里直接命中。

> 关键：**分配点信息必须在分配发生时就记录**。事后从 `VirtualQueryEx` 是推不出分配点的（只有大小和保护属性）。这决定了 2.4 是本方案的**核心手段**。

### 4.5 跨快照比对：为什么必须用"基址 + 偏移"或"栈指纹"

**问题**：进程每次启动的 ASLR 基址不同、堆段每次分配位置不同，**同一个逻辑对象在两次快照里的虚拟地址完全不同**。直接比较地址得到的是"全量都变了"，没有信息量。

**三种可用的稳定标识**（推荐同时用）：

| 标识 | 构造方式 | 稳定性 | 适用 |
| --- | --- | --- | --- |
| **模块基址 + 偏移** | `addr - moduleBase`（模块用 `GetModuleInformation` 求基址） | 跨进程启动稳定（同一模块版本） | 定位到"哪个模块的哪个偏移" |
| **分配点栈指纹** | `hash(模块名 + 模块内偏移序列)`，跳过分配器自身帧 | 跨进程稳定，跨版本可能变（函数内联会改） | 聚合"谁申请了内存" |
| **区域指纹（结构指纹）** | `(Type, Protect, 页数, 与前后邻块 AllocationBase 的关系)` | 弱，仅作辅助 | 粗粒度聚类 |

**推荐实现（本仓库可直接落地）**

```text
分配点指纹 = FNV1a(
    for each frame i in stack[skip..]:
        normalize(module_basename(frame[i]) + "+" + hex(frame[i] - module_base(frame[i])))
)
其中 skip = hook 自身帧数 + 分配器入口帧数（通常 2~4，可用实验标定）
```

**差分算法（两次快照）**

1. 快照 A、快照 B 各生成两个表：
   - `regionTable`：按 **指纹**（模块 + 偏移 + 大小分桶 + 保护属性）聚合
   - `allocTable`：按 **分配点栈指纹** 聚合总分配字节
2. 差分 = `B - A`，**只对同一指纹做差**。
3. 输出："分配点指纹 X 在两次快照间多分配了 612 MB，栈为 A.dll!func → B.dll!func → Qt6Quick.dll!xxx"。
4. **注意采样窗口**：A 必须在"操作前"取，B 必须在"操作后 + 一次 GC + 一次 `EmptyWorkingSet`"之后取，否则工作集噪声会污染结论。

### 4.6 第 4 步：责任方判定（自有代码 / Qt / 三方库 / 驱动）

把栈帧按**模块归属**聚合：

```text
自有代码    : 你的 exe 模块名（.pdb 符号化后到函数级）
Qt 框架    : Qt6Core / Qt6Qml / Qt6Quick / Qt6Gui / Qt6QuickWidgets ...
第三方库    : 其余 DLL（并列出是哪个）
驱动 / 系统: ntdll / kernel32 内部帧、GPU 驱动（nv* / amd* / ig*）、d3d11 / dxgi
```

判定标准（建议写进报告）：

- 单模块占比 > 50% → **责任明确**，直接进入该模块；
- 无单一模块占优且 **Qt 帧占多数** → 优先怀疑 **QML 引擎缓存 / 组件引用未释放 / 场景图纹理**，转 2.18；
- 大量帧在 **GPU 驱动** → 显存 / 交换链路径，转 2.16 + 2.18 的 `QSG_RHI_BACKEND=software` 二分；
- 帧几乎都在 **ntdll 内部且调用方是系统 API** → 可能是系统缓存 / 驱动提交，转 2.7 / 2.8。

### 4.7 每一步收敛后的"下一步动作"（决策表）

| 收敛结果 | 下一步动作 | 工具 |
| --- | --- | --- |
| 1 GB 全在 `MEM_PRIVATE`，单个 > 200 MB，且是 RW | 打开 in-process hook，只 hook `VirtualAlloc` / `HeapAlloc`，取分配点栈 | 2.4 |
| 同上，但分配点落在 `Qt6Quick` / `Qt6Qml` | 检查 QML 页面销毁路径：引擎是否常驻、`QQmlComponent` 是否还被引用、`trimComponentCache` 是否生效 | 2.18 + 本仓库 `src/PageScenario.cpp` |
| 1 GB 是 `MEM_MAPPED`（同一文件路径） | 找映射来源：文件大小、谁 `CreateFileMapping`；考虑改为按需加载或显式释放 | 2.1 + 2.4 |
| 1 GB 是 `MEM_IMAGE` | 基本可排除"泄漏"（DLL 固定开销）；核对是否有异常多的插件 / 热加载 | 2.1 + 2.6 |
| 进程 PrivateUsage 只涨了 100 MB，但系统 Committed 涨了 1 GB | 转系统级：RAMMap + ETW Kernel-Memory 做池 Tag 归因 | 2.7 + 2.8 |
| 分配点分散在很多模块，无单一热点 | 检查**累积型**特征（页面切换 N 次后线性增长）→ 找未释放的引用 / 回调 / 信号槽 | 2.4 + 2.18 |
| 分配点集中在 `malloc` 且调用方是第三方图像 / 网络库 | 检查该库是否有自己的缓存池；尝试用环境变量关闭缓存 | 2.4 + 2.18 |
| 工作集降不下来但提交量正常 | 查被 `Locked` 的页（驱动 / 大页） | 2.2（`Locked` 标志） |

### 4.8 判定的"自洽性检查"（避免自欺）

每次结论必须过这三关：

1. **口径自洽**：VAD 累加的 `MEM_PRIVATE` commit 与 `PrivateUsage` 的差值能解释（差值 = 映像 + 映射 + 页对齐误差）。
2. **时序自洽**：结论对应的操作窗口与内存曲线上的拐点一致。
3. **因果自洽**：**改动一处**（关掉某个缓存、销毁某个对象、切换渲染后端）后，对应指纹的总量随之变化，幅度匹配。

只有三关都过，才能写进报告。

---

## 5. 分阶段预研计划

> 时间按"人日"估算；每阶段都有**可量化**的判定标准，不达标不进入下一阶段。

### 阶段 0：基线固化与环境补齐（0.5 人日）

**目标**

- 把"1 GB"变成一组**可复现的数字**：哪几个进程、什么口径、时间点。
- 把工具缺口补到"能交叉验证"的最低线。

**产出物**

- `docs/baseline-memory.md`：一次完整基线（系统级 + 进程级 + VAD 级）。
- 工具清单落盘：下载 Sysinternals 三件套到 `tools/`（**注意：这是本仓库首次新增 tools 目录，需主会话确认是否纳入版本库**）；登记 WinDbg / UMDH / gflags 的安装需求（提权环境）。
- `results/mem_baseline.json`：结构化基线。

**判定标准（量化）**

- 能用**两个独立工具**（性能计数器 + 本仓库探针）给出一致的进程提交量，误差 < 2%。
- 基线报告中"1 GB"落到**具体 PID + 具体口径**，误差 < 5%。
- ≥ 3 个独立工具（性能计数器 / psutil / VMMap 或 PE）在进程级 PrivateUsage 上互相吻合（±5%）。

**依赖项**：无（全部免管理员）。

---

### 阶段 1：VAD 快照与差分（1~2 人日，全部免管理员）

**目标**

- 拿到**按地址**的视图：1 GB 的类型分布、Top-N 区域、跨快照增长榜。
- 验证 2.1 / 2.2 / 2.3 在真实项目上可用。

**产出物**

- 扩展 `src/MemoryProbe.cpp`（**本阶段唯一改动的工程文件**）：
  - 区域表落盘（base / size / state / type / protect / path）
  - **指纹化**：`module+offset` 与 `alloc-site` 指纹
  - 快照差分报告（新增 / 增长 Top-N）
- `results/mem_vad_diff.json` + 一份 Markdown 差异报告。

**判定标准（量化）**

- 能给出 1 GB 的**四桶占比**：PRIVATE / MAPPED / IMAGE / RESERVE，且四桶之和与总 commit 误差 < 1%。
- 跨快照差分能定位到 **≥ 3 个** 增长 ≥ 20 MB 的具体区域（base + 类型 + 路径）。
- 对**至少一个**已知的大块（如 300 MB 的匿名大对象），VAD 分桶结果与预期误差 < 1%（用本机 Python 子进程做过回归：实测 private = 303.2 MB vs 分配 300 MB ✓）。

**依赖项**：阶段 0；被测程序可复现（有脚本化启动 / 操作序列）。

---

### 阶段 2：分配点归因（2~3 人日；自研部分免管理员，UMDH 部分需提权）

**目标**

- 回答"**是哪一次调用分配的**"——用户的核心诉求。
- 建立"地址 → 分配点 → 符号"的全链路。

**产出物**

- 新增 `src/AllocTrace.{h,cpp}`：hook + 栈指纹 + 分配表落盘。
- `results/alloc_trace.json`：按指纹聚合的分配 Top-N。

**判定标准（量化）**

- hook 覆盖率：被 hook 的分配量 ≥ 目标进程 PrivateUsage 的 **80%**（用 VAD 分桶交叉校验）。
- 指纹稳定性：同一操作序列跑 **3 次**，Top-3 指纹的**集合一致率 = 100%**，单指纹字节数偏差 < 10%。
- 归因收敛：Top-1 指纹覆盖 ≥ 30% 的 1 GB，或明确给出"无单一热点（Top-5 各 < 15%）"的**量化结论**（这也是有效结论）。
- 性能开销：开启 hook 后业务主流程耗时增加 **< 10%**。

**依赖项**：阶段 1；被测程序带 PDB（工程侧保障）。

**并行项（需提权环境）**：UMDH 两次快照 + `umdh -n a b` 差分，验证与自研指纹结论**一致**（同一分配点在两条路径下量级偏差 < 20%）。

---

### 阶段 3：外部交叉验证与排除项（1~2 人日，需提权环境）

**目标**

- 用**第三方口径**独立复核阶段 1 / 2 的结论，排除"自研工具自说自话"。
- 覆盖堆 / 映射 / GPU / 内核池 / 句柄等分支。

**产出物**

- `docs/memory-crosscheck.md`：至少 3 个独立工具对同一进程的对照表。
- 各分支结论（堆 vs 映射 vs 显存 vs 内核池）。

**判定标准（量化）**

- 同一进程 PrivateUsage 在 ≥ 3 个工具（探针 / psutil / VMMap 或 PE）之间偏差 **< 5%**。
- 分配点归因结论与 UMDH 差分**方向一致**（Top-1 指纹相同或重叠率 ≥ 60%）。
- 明确给出"**1 GB 的 X% 属于 {堆 / 私有 VirtualAlloc / 映射文件 / 映像 / 线程栈 / 其他}**"的完整分解，**各项之和 = 100% ± 2%**。
- 若分解指向 GPU / 驱动 / 内核池，给出对应的 ETW / RAMMap 证据（池 Tag 或显存 Budget 数据）。

**依赖项**：**提权环境**（WPR / UMDH / gflags / RAMMap / Application Verifier 全部需要）——这是本阶段唯一也是最大的阻塞项。

---

### 阶段 4：Qt 侧收敛与结论固化（1~2 人日）

**目标**

- 把归因落到 **Qt 用法层面**（组件缓存、纹理图集、引擎常驻、RHI 后端），并给出可执行的整改项。
- 形成最终报告。

**产出物**

- `docs/qml-memory-leak-report.md`：最终报告（现象 → 证据链 → 根因 → 整改项 → 验证方法）。
- 整改项清单（按优先级 + 预计收益 MB + 验证方式）。

**判定标准（量化）**

- 至少给出 **1 个** 可复现的整改项，其前后对比数据为："同一操作序列下，进程 PrivateUsage 峰值下降 ≥ 30%"或"页面切换 10 次后的累积增量从 X MB 降到 < 10 MB"。
- 二分隔离结论明确：`QSG_RHI_BACKEND=software` 与 `d3d11` 两条路径的提交量差值被量化并解释。
- 最终结论能被"**按地址复现**"：给出具体的 VAD 区域地址 + 分配点栈，作为复核入口。

**依赖项**：阶段 2 / 3 的结论；真实项目的可复现操作序列。

---

### 5.1 阶段 1 的一条具体回归用例

> ✅ **本机已验证的基线**：用 Python 子进程分配 300 MB 匿名大对象，制造 300 MB 私有提交，本仓库的 VAD 枚举测得 `private = 303.2 MB`（误差 +1.1%），`commit = 327.2 MB`、`image = 17.9 MB`、`mapped = 6.1 MB`、`reserve = 4139.8 MB`。这个用例可作为阶段 1 的**自动化回归测试**（分配量 → 分桶结果的误差 < 2%）。

---

## 6. 参考链接

> 标注说明：✅ = 本机抓取到正文并核对；📄 = 官方页面存在但本机未取到正文（导航壳 / 404）或未在本机执行；⚠️ = 语法需按当前版本实测确认。

### 6.1 微软官方 API / 概念

| 主题 | 链接 | 状态 |
| --- | --- | --- |
| GetProcessMemoryInfo（PrivateUsage / WorkingSetSize / PagefileUsage） | <https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getprocessmemoryinfo> | ✅ |
| 内存性能信息总览（Working Set / Commit / Page File 等术语） | <https://learn.microsoft.com/en-us/windows/win32/memory/memory-performance-information> | ✅ |
| VirtualQueryEx / MEMORY_BASIC_INFORMATION | <https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualqueryex> | ✅ |
| QueryWorkingSetEx（**3 参数版**，按地址查属性） | <https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-queryworkingsetex> | ✅ |
| GetPerformanceInfo / PERFORMANCE_INFORMATION | <https://learn.microsoft.com/en-us/windows/win32/api/psapi/nf-psapi-getperformanceinfo> | ✅ |
| NtQuerySystemInformation | <https://learn.microsoft.com/en-us/windows/win32/api/ntapi/nf-ntapi-ntquerysysteminformation> | 📄 |
| 进程安全与访问权限（PROCESS_VM_READ / QUERY_INFORMATION） | <https://learn.microsoft.com/en-us/windows/win32/procthread/process-security-and-access-rights> | 📄 |
| DbgHelp 函数总览（SymFromAddr / StackWalk64 / MiniDumpWriteDump） | <https://learn.microsoft.com/en-us/windows/win32/debug/dbg-help-functions> | 📄（本机抓取返回 404，入口页可能已改版） |
| ID3D11Debug::ReportLiveDeviceObjects | <https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11debug-reportlivedeviceobjects> | 📄 |
| IDXGIAdapter3::QueryVideoMemoryInfo | <https://learn.microsoft.com/en-us/windows/win32/api/dxgi/nf-dxgi-idxgiadapter3-queryvideomemoryinfo> | 📄 |
| D3D11 调试层（D3D11_CREATE_DEVICE_DEBUG） | <https://learn.microsoft.com/en-us/windows/win32/direct3d11/d3d11-graphics-programming-debug-layer> | 📄 |

### 6.2 调试器与调试工具

| 主题 | 链接 | 状态 |
| --- | --- | --- |
| WinDbg 调试器扩展命令总索引（`!heap` / `!address` 等入口） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/> | 📄 |
| `!vad`（VAD 树 / 单地址 VAD） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/-vad> | ✅ |
| `!vtop`（虚拟地址 → 物理地址） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/-vtop> | ✅ |
| UMDH 工具总览 | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/umdh> | ✅ |
| 用 UMDH 定位用户态内存泄漏（含 gflags +ust 前置条件） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/using-umdh-to-find-a-user-mode-memory-leak> | ✅ |
| GFlags（全局标志编辑器） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/gflags> | ✅ |
| GFlags 与 PageHeap（`/p /enable`、`+hpa`、`/full` 语法原文） | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/gflags-and-pageheap> | ✅ |
| Debugging Tools for Windows 下载 | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/debugger-download-tools> | 📄 |
| `!heap` / `!address` 单页 | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debuggercmds/>（索引页内检索） | ⚠️ 本机抓取单页返回 404，命令语法以 WinDbg 内置 `!help` 为准 |
| Application Verifier | <https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/>（索引） | ⚠️ 本机抓取 `/debugger/appverif` 返回 404；命令行以 `appverif.exe /?` 实测输出为准 |

### 6.3 性能采集与分析

| 主题 | 链接 | 状态 |
| --- | --- | --- |
| WPR 命令行选项（`wpr -start <profile> -filemode ...`） | <https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options> | ✅ |
| Windows Performance Toolkit 总览 | <https://learn.microsoft.com/en-us/windows-hardware/test/wpt/> | ✅ |
| Windows ADK 安装（WPT 随附） | <https://learn.microsoft.com/en-us/windows-hardware/get-started/adk-install> | 📄（由 WPT 页引用） |
| ETW Kernel-Memory 提供程序 | <https://learn.microsoft.com/en-us/windows/win32/etw/kernel-memory-provider> | 📄 |
| ETW 入门 | <https://learn.microsoft.com/en-us/windows/win32/etw/about-event-tracing> | 📄 |
| Windows 性能计数器（PerfCounter 分类） | <https://learn.microsoft.com/en-us/windows/win32/perfctrs/performance-counter-counters> | 📄 |

### 6.4 Sysinternals

| 工具 | 链接 | 状态 |
| --- | --- | --- |
| VMMap | <https://learn.microsoft.com/sysinternals/downloads/vmmap> / <https://download.sysinternals.com/files/VMMap.zip> | ✅（页面 200；ZIP HTTP 200） |
| Process Explorer | <https://learn.microsoft.com/sysinternals/downloads/process-explorer> / <https://download.sysinternals.com/files/ProcessExplorer.zip> | ✅ |
| RAMMap | <https://learn.microsoft.com/sysinternals/downloads/rammap> / <https://download.sysinternals.com/files/RAMMap.zip> | ✅ |
| ProcDump | <https://learn.microsoft.com/sysinternals/downloads/procdump> / <https://download.sysinternals.com/files/ProcDump.zip> | 📄 |
| GDIView | <https://learn.microsoft.com/sysinternals/downloads/gdiview> | 📄 |
| 微软符号服务器 | <https://msdl.microsoft.com/download/symbols/> | ✅（HTTP 200） |

### 6.5 Qt

| 主题 | 链接 | 状态 |
| --- | --- | --- |
| QQmlEngine（`trimComponentCache()`、`collectGarbage()`、`releaseResources()`） | <https://doc.qt.io/qt-6/qqmlengine.html> | ✅（`trimComponentCache` 正文已核对） |
| Qt Quick 场景图 | <https://doc.qt.io/qt-6/qtquick-visual-scene-graph.html> | ⚠️ 本机抓取 403 |
| 环境变量（`QSG_RHI_BACKEND`） | <https://doc.qt.io/qt-6/qtquick.html> | ⚠️ 本机抓取 403，取值需实测确认 |
| QQuickWindow | <https://doc.qt.io/qt-6/qquickwindow.html> | 📄 |
| QSG 纹理图集（内部实现） | <https://doc.qt.io/qt-6/qtquick-graphics-effects.html>（相关章节） | ⚠️ 需实测确认公开可用的统计接口 |

---

## 附录 A：实测证据台账

> 全部于 2026-12-04 在本机执行。命令均为逐字可复制版本（PowerShell 5.1）。

| # | 验证动作 | 结果 |
| --- | --- | --- |
| A1 | `wpr -profiles` | 列出 Heap / Pool / VirtualAllocation / HeapSnapshot / ResidentSet / GPU / Handle 等内置配置；版本 10.0.26100 |
| A2 | `wpr -start GeneralProfile -filemode`（非管理员） | **失败**：`Error code: 0xc5585011`，"Failed to enable the policy to profile system performance." |
| A3 | `wpr -start Heap -filemode`（非管理员） | **失败**：`Error code: 0x80070005`，"Access is denied." |
| A4 | `wpr -status` / `wpr -cancel` | "WPR is not recording" / `0xc5583000` |
| A5 | 工具存在性扫描（wpr / tracelog / tracefmt / gflags / umdh / windbg / cdb / wpa / xperf / vmmap / procexp / rammap / poolmon / appverif） | 仅 `wpr.exe`、`appverif.exe` 在 PATH；其余均缺失 |
| A6 | Kits 内容扫描 | `tracelog.exe` / `tracefmt.exe` / `traceview.exe` / `wstracedump.exe` 存在于 `bin\10.0.26100.0\{x64,x86,arm64}`；**无** `tracedump.exe`、**无** WPT 目录、**无** `wpa.exe` / `xperf.exe` |
| A7 | `appverif.exe /?`（非管理员） | 启动失败："The requested operation requires elevation"；`appverifui.exe` 不在 System32 |
| A8 | 网络可达性（HEAD） | Sysinternals 三个 ZIP、符号服务器、learn.microsoft.com 均 **HTTP 200** |
| A9 | `winget` | 1.29.380；`Microsoft.WindowsADK` 10.1.28000.3481 可用；无独立 "Windows Performance Toolkit" 包 |
| A10 | VS2026 环境 | `C:\Program Files\Microsoft Visual Studio\18\Community`，MSVC v14.52.37025；DiagnosticsHub 存在；无 cdb / windbg |
| A11 | SDK 库检查 | `dbghelp.lib` ✓、`psapi.lib` ✓、`ntdll.lib` ✓、`dbgcore.lib` ✗ |
| A12 | C++ 探针：`sizeof(MEMORY_BASIC_INFORMATION)` | **48 字节**（x64，含 `PartitionId`） |
| A13 | C++ 探针：`VirtualQueryEx` + `GetMappedFileNameW` | kernel32 base=0x7FFDD5750000，type=0x1000000(MEM_IMAGE)，state=0x1000(MEM_COMMIT)，prot=0x2；路径 `\Device\HarddiskVolume3\Windows\System32\kernel32.dll` |
| A14 | C++ 探针：跨进程 VAD（Python 子进程，300 MB 分配） | 免管理员 `OpenProcess` 成功；regions=232，commit=327.2 MB，**private=303.2 MB**，image=17.9 MB，mapped=6.1 MB，reserve=4139.8 MB |
| A15 | C++ 探针：`EmptyWorkingSet(GetCurrentProcess())` | ok=1，WS 3.6 MB → 0.1 MB，**提交量不变**（印证第一阶段结论） |
| A16 | SDK 头文件核对 `psapi.h` | `QueryWorkingSetEx` **3 参数**（`K32QueryWorkingSetEx`），`PSAPI_WORKING_SET_EX_INFORMATION` / `_EX_BLOCK` 定义在第 404–439 行；旧 5 参数写法编译失败（`C2660`） |
| A17 | `GetPerformanceInfo` 最小 cb 探测 | **104**（传 56 / 64 / 96 均返回 `ERROR_BAD_LENGTH`） |
| A18 | `GetPerformanceInfo` 单位交叉验证 | CommitLimit 原始 12,815,583 × 4096 = **52,492,627,968**，与 `\Memory\Commit Limit` **逐位一致** → **单位为页** |
| A19 | `NtQuerySystemInformation(SPI=2)` | 返回 **376 字节**；缓冲区中**找不到**与 `\Memory\Committed Bytes` 精确匹配的 64 位值 → 公开偏移表不适用 |
| A20 | 性能计数器（免管理员） | `\Memory\Committed Bytes` ≈ 38.7 GB；`\Memory\Pool Paged Bytes` ≈ 1.17 GB；`\Memory\Pool Nonpaged Bytes` ≈ 1.03 GB |
| A21 | `Get-Counter '\Process(*)\Private Bytes'` | 可枚举每进程提交量（chrome 1.60 GB / marvisknowledgebase 1.38 GB / dingtalk 1.16 GB） |
| A22 | CIM `Win32_PerfRawData_PerfOS_Memory` | CommittedBytes=39,588,573,184；CommitLimit=52,492,627,968（64 位，无需管理员） |
| A23 | psutil 7.2.2 | `memory_full_info()` 字段：rss/vms/uss/private/pagefile/wset/peak_wset/...（**无 pss/swap**）；`memory_maps(grouped=True)` 可用 |
| A24 | `comsvcs.dll, MiniDump` 路线 | **失败**（未提权，未产出文件）→ 不采用 |
| A25 | 权限态确认 | Administrators 组 "deny only"（UAC 过滤令牌），`IsInRole(Administrator)=False` |
| A26 | SDK 头文件核对 `psapi.h`（工作集结构） | x64 下 `PSAPI_WORKING_SET_BLOCK` 无完整虚拟地址（仅 52 位 `VirtualPage`），逐地址属性须用 `PSAPI_WORKING_SET_EX_INFORMATION` |

---

## 附录 B：本方案未能覆盖的风险

1. **提权阻塞**：WPR / UMDH / gflags / AppVerifier / RAMMap 全部需要管理员。若拿不到提权环境，阶段 3 无法完成，只能退化为"自研探针 + psutil + 性能计数器"的单路结论，**交叉验证强度下降**。→ 需主会话决策：是否申请提权测试机。
2. **缺 WPA/xperf**：即使采到 ETL，无 WPA 也只能转文本，**无法做栈树聚合**，ETW 路径的价值大打折扣。→ 建议在非提权机器上先装 WPT（Store MSIX 可免管理员安装）。
3. **缺 PDB / 符号**：若真实项目没有保留 PDB，所有栈归因退化到"模块 + 偏移"，**无法定位到函数**，第 4.6 步的"责任方判定"精度下降。→ 工程侧需固化 PDB 产出与归档。
4. **1 GB 归属可能不在单一进程**：若真实项目是"主进程 + 多个 QML 子进程"，则需先做 2.21 的进程级归因，否则阶段 2 的自研 hook 只能覆盖单个进程。
5. **堆损坏假设未被证实**：阶段 3 之前，"1 GB 不归还"也可能来自**引用计数 / QML 引擎缓存 / 回调未解绑**，而非堆损坏；PageHeap / AppVerifier 只用于**证伪**，不应作为主线。
6. **驱动侧不可归因到具体函数**：内核池归因能到 **Pool Tag**，再往下的驱动内部函数需要驱动符号，非本项目可控范围。
7. **本文档未在本机实测的部分**：所有 📄 / ⚠️ 标记的命令（尤其 `gflags`、`umdh`、`appverif` 的具体参数、WPR 的多配置组合、`QSG_RHI_BACKEND` 取值、`GetPerformanceInfo` 在其他 build 上的 cb 与布局）**均需在提权 / 安装后逐条小步验证**，不要直接照抄到生产脚本。
