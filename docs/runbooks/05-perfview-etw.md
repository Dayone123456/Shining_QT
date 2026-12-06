# 05. PerfView 与 ETW 虚拟分配调用栈  (P2)

> **定位**：抓**裸 `VirtualAlloc` 的分配调用栈**。UMDH（第 04 篇）完全看不到这一类内存，这是补齐“1 GB 去处”的另一半。
> **配套封装脚本**：`scripts/tools/05_perfview_etw.ps1`（PerfView 路线）、`scripts/tools/02_wpr_ram_trace.ps1`（WPR 路线，无 PerfView 时的官方替代）
> **命令依据**：[docs/reference/official-tool-commands.md](../reference/official-tool-commands.md) 第 4 节（WPR / WPA / tracerpt）、第 5 节（PerfView）。
> **本机环境**：Windows 11 家庭版 10.0.26300 x64，**非管理员**。

---

## 1. 这一招能回答什么问题

### 能回答

- **“那 1 GB 是不是裸 `VirtualAlloc` 申请的？”** 内核 `VirtualAllocation` 关键字带调用栈，能直接给出申请方。
- **“谁申请的这块大内存？”** 栈里出现 `Qt6Gui!` / `d3d11!` / `d3dcompiler!` / 自己代码的函数名 → 责任方立刻明确。
- **“提交量随操作序列怎么变？”** ETW 的内存图可以叠加在时间轴上，看“哪一步操作导致提交量跳上去”。
- **“堆分配（`Heap`）和驻留集（`ResidentSet`）的构成？”** 对应的内置 profile 是 `Heap` / `HeapSnapshot` / `ResidentSet` / `ReferenceSet`。
- **“ETL 离线能不能在没有 WPA 的机器上分析？”** 能，用系统自带的 `tracerpt.exe` 转 CSV（但**没有栈聚合**，见第 5 节）。

### 不能回答

- ❌ **拿不到 `operator new` 级别的分配点。** PerfView 的 `/DotNetAlloc` 只对 .NET GC 有效；原生 C++（Qt）程序最多拿到 `VirtualAlloc` 级别。→ 堆内分配点仍要靠 UMDH 或自研 hook。
- ❌ **不擅长多进程同时监控。** PerfView 的原生堆采集是**按 PID / 按 EXE**（`/OSHeapProcess` / `/OSHeapExe`），多引擎架构要分别采。
- ❌ **不给地址视角。** 它给“分配点”，不给“这个地址属于什么类别”；后者是 `memvad` 的活。
- ❌ **不做泄漏判定。** “分配了但没释放”要靠两次快照差分（UMDH 的模式）或 memvad 的区域差分。

### 与自研主线的分工

| 缺口 | 谁来补 |
| --- | --- |
| 1 GB 里**属于堆**的那部分，谁分配的 | UMDH（第 04 篇） |
| 1 GB 里**属于裸 `VirtualAlloc`** 的那部分，谁申请的 | **ETW / PerfView（本篇）**、自研 `memvad` + `memtrack` |
| 哪个**虚拟地址区间**涨了、属于什么类别 | `memvad`（自研） |
| 哪个**业务函数**在分配 | `memtrack`（自研）/ UMDH / 本篇 ETW 栈 |

> 本篇的价值不在于“又一个内存工具”，而在于它是**唯一能在系统层拿到裸 `VirtualAlloc` 调用栈**的官方手段，且**不需要改被测程序**。

---

## 2. 前置条件

### 路线 A：PerfView（一体化，推荐）

- **`PerfView.exe`**：单文件、免安装，来自 https://github.com/microsoft/perfview 的 Releases。放在 `tools\thirdparty\perfview\` 或任意目录即可。
- **.NET Framework ≥ 4.7.2**（Release 号 ≥ 461808）。`05_perfview_etw.ps1` 会读 `HKLM:\SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full` 的 `Release` 并检查。
- **权限**：官方站点 perfview.net 原文——“PerfView works without administrator privileges for **analyzing existing trace files**, but it **requires administrator rights to collect new ETW traces**.”
  → **采集要管理员；分析已有 ETL 不要。**
- **符号**：PerfView 默认会下载符号（走 msdl 公共符号服务器）→ **离线机必须禁联网**。

### 路线 B：WPR + WPA（Windows 自带采集器 + 官方分析器）

- **`wpr.exe`**：随 Windows 8.1+ 自带 → `C:\Windows\System32\wpr.exe`（✅ 本机实测存在）。
- **WPA（Windows Performance Analyzer）**：随 Windows ADK 分发 → `C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\`（含 `WPRUI.exe`）。
- **权限**：采集要管理员；纯分析不要。
- 栈要解析成函数名，需要被测程序的 PDB 与系统符号。

### 路线 C：WPR + 系统自带转换器（完全离线、无需 WPA）

- **`tracerpt.exe`** → `C:\Windows\System32\tracerpt.exe`（✅ 本机实测存在）。
- **`tracefmt.exe` / `tracelog.exe` / `tracepdb.exe`** → `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`（✅ 本机实测存在，**不在 PATH**）。

### 本机现状（✅ 只读核实，2026-12-06）

| 项 | 结果 |
| --- | --- |
| `wpr.exe` | ✅ `C:\Windows\System32\wpr.exe` |
| `tracerpt.exe` | ✅ `C:\Windows\System32\tracerpt.exe` |
| `tracefmt.exe` / `tracelog.exe` | ✅ 在 `...\Windows Kits\10\bin\10.0.26100.0\x64\`（不在 PATH） |
| `PerfView.exe` | ❌ 不存在 |
| `C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit` | ❌ 目录不存在（**WPA 未安装**） |
| 管理员 | ❌ 否 |

> ✅ **本机实测过的一条结论**：非管理员会话下 `wpr -start Heap -filemode` 报 `0x80070005 Access is denied`，`wpr -start GeneralProfile -filemode` 报 `0xc5585011 Failed to enable the policy to profile system performance` → **采集必须提权**，不是脚本用法问题。

---

## 3. 操作步骤

### 3.1 封装脚本（PerfView 路线）：一条命令

```powershell
# 采集 30 秒的 VirtualAlloc 调用栈, 并离线转 CSV
powershell -ExecutionPolicy Bypass -File scripts\tools\05_perfview_etw.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -DurationSec 30

# 换内核事件组
powershell -ExecutionPolicy Bypass -File scripts\tools\05_perfview_etw.ps1 `
  -TargetExe .\build\bin\multipage_harness.exe -DurationSec 30 -KernelEvents VirtualAlloc
```

脚本内部拼出的命令行（见脚本源码，注释里也写明）：

```text
PerfView /LogFile:<log> /AcceptEula /MaxCollectSec:<N> /KernelEvents:<ev> run <exe> [args]
```

各开关作用：

| 开关 | 作用 |
| --- | --- |
| `/LogFile:<path>` | **文本日志**输出路径（脚本化必备） |
| `/AcceptEula` | 静默接受使用协议（脚本里必须加，否则第一次跑会弹窗） |
| `/MaxCollectSec:<n>` | 采集 n 秒后自动停止 |
| `/KernelEvents:<list>` | 内核事件组，`VirtualAlloc` 对应“Virtual memory allocation or free operation occurs” |
| `/Providers:<guid>` | 追加 ETW provider |
| `run <exe> [args]` | **让 PerfView 启动并跟踪这个程序**（注意是 `run` 不是 `collect`，见第 5 节坑 6/7/8） |

### 3.2 封装脚本（WPR 路线）

```powershell
# 采集 VirtualAlloc 调用栈 (文件模式)
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 `
  -Profile VirtualAllocation -DurationSec 30

# 只做离线转换 (已有 ETL)
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 `
  -ConvertOnly -Etl results\wpr\trace.etl
```

### 3.3 底层原始命令 —— WPR（cmd）

```cmd
:: 列出内置 profile (本机实测: 33 个, 含 Heap / VirtualAllocation / HeapSnapshot / ResidentSet / ReferenceSet)
wpr -profiles

:: 抓 VirtualAlloc 调用栈 (文件模式)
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

### 3.4 底层原始命令 —— WPR（PowerShell）

```powershell
$wpr = 'C:\Windows\System32\wpr.exe'
& $wpr -start VirtualAllocation -filemode
# ... 复现问题 ...
& $wpr -stop 'C:\out\valloc.etl' '1GB commit leak repro' -compress
& $wpr -status
```

### 3.5 自定义 .wprp（只抓 VirtualAlloc 栈 + 进程元数据）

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
        <Keyword Value="VirtualAllocation" />
        <Keyword Value="ProcessThread" />
        <Keyword Value="Loader" />
      </Keywords>
      <Stacks>
        <Stack Value="VirtualAllocation" />
        <Stack Value="ProcessCreate" />
        <Stack Value="ThreadCreate" />
      </Stacks>
    </SystemProvider>
    <Profile Id="MyVAlloc.Verbose.File" Name="MyVAlloc" Description="VirtualAlloc stacks"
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

> ⚠️ **更稳妥的替代**：不要在自定义 profile 里做进程过滤，直接采全系统，在 WPA 的 `Memory > VirtualAlloc Commit LifeTimes` 图里按 **Process** 列过滤（官方《Troubleshoot processes and threads by using WPR and WPA》明确给出该用法）。

### 3.6 底层原始命令 —— PerfView

```cmd
:: 采集自己的程序 30 秒 (自动启动目标程序)
"C:\Tools\PerfView.exe" /LogFile:collect.log /AcceptEula /MaxCollectSec:30 collect app.exe

:: 只抓 VirtualAlloc 内核事件
"C:\Tools\PerfView.exe" /LogFile:collect.log /AcceptEula /MaxCollectSec:30 /KernelEvents:VirtualAlloc collect app.exe

:: 抓指定 PID 的原生堆分配
"C:\Tools\PerfView.exe" /LogFile:collect.log /AcceptEula /MaxCollectSec:30 /OSHeapProcess:1234 collect

:: 指定 ETL 输出路径 (默认 PerfViewData.etl)
"C:\Tools\PerfView.exe" /LogFile:collect.log /AcceptEula /DataFile:C:\out\pv.etl collect app.exe
```

> ⚠️ **落地前先跑 `"C:\Tools\PerfView.exe" /?`**。PerfView 各版本命令行差异很大，**完整帮助以本机 `/?` 输出为准**。

### 3.7 ETL 离线转文本 / CSV（无 WPA 时）

```cmd
:: ETL -> CSV (推荐: 便于外部脚本聚合)
tracerpt C:\out\valloc.etl -o C:\out\valloc.csv -of CSV -y -lr

:: ETL -> XML + 摘要 + 报告
tracerpt logfile.etl -o logdmp.xml -of XML -lr -summary logdmp.txt -report logrpt.xml

:: 实时会话转 CSV
tracerpt -rt NT Kernel Logger -o logfile.csv -of CSV
```

```powershell
$tracerpt = 'C:\Windows\System32\tracerpt.exe'
& $tracerpt 'C:\out\valloc.etl' -o 'C:\out\valloc.csv' -of CSV -y -lr
```

`tracefmt.exe` 需要配套 `.tmf`（用 `tracepdb.exe` 生成），只对 WPP 型事件友好：

```cmd
tracefmt.exe C:\out\valloc.etl -p C:\out\TMF -o C:\out\valloc.txt
```


---

## 4. 输出判读

### 4.1 WPA（WPA.exe）—— 官方给出的确切操作

| 场景 | WPR profile | WPA 图与参数 |
| --- | --- | --- |
| --- | --- | --- |
| **Virtual allocation leak** | **VirtualAlloc usage** | **Memory > VirtualAlloc Commit LifeTimes**；Keys: **Type**, **Process**, **Stack**；Data: **Count (Sort by)**, **Impacting Size (MB)** |
| Pool leak | Pool usage | Memory > Pool；Keys: Type, Paged, Pool Tag, Stack；Data: Count (Sum), Impacting Size (MB) |
| Handle leak | Handle usage | Memory > Handles |
| High CPU usage | GeneralProfile / CPU | Computation > CPU Usage (Sampled) |

→ **“VirtualAlloc 调用栈 + 进程过滤”** 的确切操作：在 `Memory > VirtualAlloc Commit LifeTimes` 表里把 **Stack** 拉进 Keys，按 **Process** 过滤。

### 4.2 判读清单

| 看到什么 | 结论 |
| --- | --- |
| `VirtualAlloc Commit LifeTimes` 里某个 `Stack` 的 `Impacting Size (MB)` 很大 | ✅ 找到了裸分配热点，按 Stack 展开看是哪个模块/函数 |
| 表里**没有任何行** | ❌ 采集没成功：检查 `wpr -status`、是否管理员、是否用了 `-filemode` |
| 表里有行但 Stack 列是空的 | ❌ 抓栈没开：自定义 profile 必须写 `<Stack Value="VirtualAllocation" />`；或改用官方 profile 重采 |
| 只有自己启动的进程有数据 | ⚠️ 正常：PerfView 的 `/OSHeap*` 是按 PID/EXE 采的 |
| `wpr -start` 报 `0x80070005` | ❌ 非管理员，被拒（本机已实测到此错误码） |

### 4.3 从输出落到“哪个函数在分配”

1. 在 `Memory > VirtualAlloc Commit LifeTimes` 里按 **Impacting Size (MB)** 降序排。
2. 把 **Stack** 拖到 Keys 列，展开 Top 栈。
3. 栈的**第 1 帧**通常是 `ntdll!NtAllocateVirtualMemory` 或 `kernel32!VirtualAlloc`（被 hook 的入口），**第 2 帧往下**才是真正的调用方。
4. 按帧里的模块名归类：`Qt6Gui!` → Qt 侧；`d3d11!`/`dxgi!` → 驱动/渲染后端；自己 exe 的符号 → 自己的问题。
5. 没有 WPA 时：CSV 里找含 `VirtualAlloc` 的行，同行的 **Stack** 列就是调用栈；用 Excel / PowerShell 按 Stack 列分组计数即得排名（**注意**：CSV 里栈常以不可读的 ID / 地址出现，解析要靠 `tracefmt` 保留可读符号或回查 PDB）。

### 4.4 与自研工具的交叉验证

- 用 `memvad` 在同一时间窗抓一次 VAD 快照 → 得到“哪些地址区间涨了”。
- 用本篇 ETW 栈得到“谁申请的”。
- 两者的 **size** 应当对得上：某个栈的申请总量 ≈ 某个地址区间的增长量。**对不上 = 采样窗口不一致，或增长在堆上（应转第 04 篇）。**

---

## 5. 局限与坑

### 官方文档明确写的限制

- **采集需要管理员。**
- **文件模式会把磁盘写满**（官方原文：“the data is recorded to an unbounded file, which can grow in size until it fills the disk”）→ 先确认磁盘余量，用 `-recordtempto` 换盘。
- ETL 体积大；`-compress` 只能在 `stop` / `merge` 时用。
- `wpr -stop` 后的 merge 阶段会生成 PDB，可能很慢 → `-skipPdbGen`。
- **WPA 才有栈聚合；`tracerpt` 只给平铺事件。** CSV 是逐事件平铺表，**没有“按调用栈聚合”**；调用栈在 CSV 里通常以不可读的 ID / 地址形式出现。**要做栈聚合，仍然需要 WPA 或 PerfView。**
- PerfView 的原生堆（`OSHeap*`）是**按 PID / EXE** 采集，不是全系统；多进程架构要分别采。
- .NET 采集依赖 EventPipe / CLR ETW；对**原生 C++（Qt）程序只能拿到 VirtualAlloc 级别的栈**，拿不到 `operator new` 的分配点。
- ⚠️ WPA 的 “Issues” 窗口只对 Assessment Platform 录制有效。

### ❌ 与常见说法不符（本篇已逐条核对官方文档）

| 流传写法 | 官方事实 |
| --- | --- |
| `wpr -start Memory` | **没有名为 `Memory` 的内置 profile。** 内存相关的是 `Heap` / `VirtualAllocation` / `HeapSnapshot` / `ResidentSet` / `ReferenceSet` / `Pool`（本机 `wpr -profiles` 实测 33 个，无 `Memory`） |
| `Microsoft-Windows-Kernel-Memory` 能抓分配栈 | 它是按 GUID 启用的用户态 provider，发的是**周期性内存信息 / 工作集快照**，**不是**逐次分配事件，**不能替代** VirtualAlloc 栈 |
| `PerfView /HeapCollect` | 当前 microsoft/perfview 源码（`src/PerfView/CommandLineArgs.cs` / `CommandProcessor.cs` / `App.cs`）中**检索不到**该字符串；很可能已被 `/OSHeapProcess` / `/OSHeapExe` 取代 |
| `PerfView /OpenEtl` / `/SaveAs` / `/NoDownloadSymbols` / `/CollectEvents` | 同样**在当前源码中检索不到** → 一律标注“未核实”，以 `PerfView.exe /?` 为准 |

### 本工程预研时实际踩到的坑

1. **自定义名字的 ETW 会话可能“静默无事件”。** 有技术博客指出 `Profile` / `ReferenceSet` 等经典关键字**只在 NT Kernel Logger 系统会话上生效**（来源 etducky.com，**非官方文档**，本机未实测）。若栈为空，这是首要怀疑点 → 直接用官方 profile：`wpr -start VirtualAllocation -filemode`。
2. **非管理员下采集直接被拒**，错误码是 `0x80070005`（Access is denied）或 `0xc5585011`（Failed to enable the policy to profile system performance）。这两个码是“权限问题”的判据，不要误以为是命令写错。
3. **`tracefmt.exe` / `tracelog.exe` 不在 PATH**，要手工去 `C:\Program Files (x86)\Windows Kits\10\bin\<版本>\x64\` 找。`02_wpr_ram_trace.ps1` 与 `05_perfview_etw.ps1` 都写了自动回退查找逻辑（按版本号排序取最新）。
4. **`tracefmt` 转出来可能全是 GUID 事件、看不到可读符号**，需要 `-i` 提供映像路径与 PDB 路径。
5. **⚠️【本机实测后纠正】`tracefmt` 那份 CSV 并不"保留可读栈"。** 两者都是**逐事件平铺表**：
   - `tracefmt` 输出 69.17 MB / `tracerpt` 输出 188.95 MB（同一个 9.47 MB 的 ETL）；
   - 事件名里**没有** `MemAlloc` / `MemFree`（经典 "Windows Kernel" provider 的
     `MemAlloc` opcode 0x10 在现代 Windows 上不再产生）；
   - 现代内存事件（`Microsoft-Windows-Kernel-Memory`，GUID `{a669021c-c450-4609-a035-5af59af4df18}`）
     的 User Data **只剩 `DataSize=N`**，字段和栈都解不开；
   - `VirtualAlloc` 字符串只出现在 `PageFault` 事件的 `Type` 列（软缺页）。

   → **两份 CSV 都做不了"按调用栈聚合"。** 要还原栈只能用 **PerfView GUI** / **WPA**，
   或自己写 TraceEvent 解析器（需 .NET 6+，见参考文档 5.4.3）。
6. **⚠️【本机实测纠正】启动被测程序必须用 `run` 子命令，不能用 `collect <exe> <args>`。**
   PerfView 的参数解析器把以 `-` 或 `/` 开头的参数一律当成**自己的 qualifier**：

   ```text
   Error: Unexpected qualifier: --leak-mode.
   ```

   正确写法是 **qualifier 全放前面 + `run` 启动程序**，`run` 之后的参数原样传给程序。
   依据源码 `src/PerfView/CommandLineArgs.cs` → `SetupCommandLine()`：

   ```csharp
   parser.ParameterSetsWhereQualifiersMustBeFirst = new string[] { "run", "UserCommand" };
   ```

7. **⚠️【本机实测纠正】PerfView.exe 是 GUI 子系统程序，用 `&` 调用会立刻返回。**
   `$LASTEXITCODE` 为空、采集还在跑脚本就已经去找 ETL → 永远找不到。
   必须用 `Start-Process -Wait -PassThru`。
8. **⚠️【本机实测纠正】合并后的 ETL 不写到 `/LogFile:` 指定的路径。**
   `/LogFile:` 收的是**文本日志**；ETL 写在**当前工作目录**下，文件名固定 `PerfViewData.etl.zip`。
   必须把工作目录设成输出目录（`-WorkingDirectory`），否则 ETL 会落在别处找不到。

---

## 6. 本次预研的验证结果

### ✅【已实测】—— 本机（2026-12-06，非管理员）

| 验证项 | 方法 | 结果 |
| --- | --- | --- |
| `wpr.exe` 位置 | `Get-Command wpr.exe` | ✅ `C:\Windows\System32\wpr.exe` |
| `tracerpt.exe` 位置 | `Get-Command tracerpt.exe` | ✅ `C:\Windows\System32\tracerpt.exe` |
| `tracefmt.exe` / `tracelog.exe` 位置 | 目录列举 | ✅ `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`（同目录另有 `tracepdb.exe` / `traceview.exe` / `tracewpp.exe`） |
| 内置 profile 清单 | `wpr -profiles` | ✅ 33 个，含 `Heap` / `VirtualAllocation` / `HeapSnapshot` / `ResidentSet` / `ReferenceSet`；**无** `Memory`。版本 `10.0.26100 (CoreSystem)` |
| 导出内置 profile | `wpr -exportprofile VirtualAllocation <temp>\VirtualAllocation.wprp` | ✅ 成功，5584 字节（XML 见参考文档 4.5） |
| 导出 Heap profile | `wpr -exportprofile Heap <temp>\Heap.wprp` | ✅ 成功，5918 字节 |
| 非管理员能否采集 | `wpr -start Heap -filemode` / `wpr -start GeneralProfile -filemode` | ❌ `0x80070005 Access is denied` / `0xc5585011 Failed to enable the policy to profile system performance` → **采集必须提权** |
| WPA 是否安装 | `Test-Path '...\Windows Performance Toolkit'` | ❌ 目录不存在 |
| `PerfView.exe` 是否存在 | `Find-Tool 'PerfView.exe'` | ✅ `tools\thirdparty\perfview\PerfView.exe`（23,360,352 字节，sha256 `b89cdc4e2f23db0d893824b4a75e095e5fa623b9a8bdd56d15380fdfa0d7709c`） |
| .NET Framework 版本 | 读 `HKLM:\...\NDP\v4\Full` 的 Release | ✅ 534296（= 4.8，需 ≥ 461808 即 4.7.2） |
| **PerfView 采集是否跑通** | `05_perfview_etw.ps1 -TargetExe build\bin\multipage_harness.exe -DurationSec 8` | ✅ **退出码 0**，产出 ETL **9.47 MB** + tracefmt CSV 69.17 MB + tracerpt CSV 188.95 MB |
| PerfView 是否自动提权 | 看采集日志 | ✅ `Need Elevation, but this process is not Elevated, Relaunching process as Elevated` → 提权由 PerfView 自己完成 |
| `collect <exe> <args>` 是否可用 | 同上（错误写法） | ❌ `Error: Unexpected qualifier: --leak-mode.` → 必须用 `run` |
| `& PerfView.exe` 是否会等待 | 同上 | ❌ GUI 子系统程序，**立刻返回**，`$LASTEXITCODE` 为空 → 必须 `Start-Process -Wait` |
| ETL 落在哪里 | 看日志的 `[Kernel Log: ...]` / `[User mode Log: ...]` | ✅ 落在**工作目录**，文件名 `PerfViewData.etl.zip`（`/LogFile:` 收的是文本日志） |
| 封装脚本的命令拼装 | 读 `05_perfview_etw.ps1` 源码 | ✅ 拼出 `/LogFile:` / `/AcceptEula` / `/MaxCollectSec:` / `/KernelEvents:` + `run <exe>` |

### 📄【依据官方文档，未在本机实测】

- `wpr -start VirtualAllocation -filemode` 采到数据后的 ETL 内容结构。
- `wpr -stop` / `-merge` / `-compress` / `-skipPdbGen` 的实际行为与耗时。
- 自定义 .wprp 的 `SystemProviderId` 上带 `ProcessId` 属性的进程过滤写法（官方《Recording Profile XML Reference》正文未逐字核对）。
- `Microsoft-Windows-Kernel-Memory` manifest provider 的精确事件语义（需 `wpr -providers` 现场确认）。
- `tracelog.exe` / `tracefmt.exe` 的完整参数集（微软 Learn 无独立命令参考页）。
- **PerfView 全部命令行开关的实际拼写**（PerfView 已安装并采集跑通，但只有 `/LogFile` / `/AcceptEula` / `/MaxCollectSec` / `/KernelEvents` / `run` 这几个被实测过；部分开关在当前源码中检索不到）。
- WPA `Memory > VirtualAlloc Commit LifeTimes` 图在实际 ETL 上的呈现。

### ⚠️【仍需在有管理员权限的机器上验证】

1. `wpr -start VirtualAllocation -filemode` 能否成功起内核会话（这是本篇所有后续步骤的前提）。
2. 采集到的 ETL 在 WPA 里，`Memory > VirtualAlloc Commit LifeTimes` 的 Stack 列**是否真的有栈**（若为空，回到自定义 profile 的 `<Stack>` 元素或改用官方 profile）。
3. `tracefmt` 导出的 CSV 里，VirtualAlloc 事件的 **Stack 列**能否被外部脚本聚合（本工程判定阈值：单一栈指纹占比 > 30% → 可归因到单一模块）。
4. PerfView 在目标机上的 `/ ?` 完整输出，确认 `/OSHeapProcess` / `/DataFile` / `/FocusProcess` 的实际拼写。
5. PerfView 的**禁联网取符号**方式（官方开关名 `/NoDownloadSymbols` 未核实），否则离线机会卡在符号下载上。
6. PerfView GUI 的 **Memory → VirtualAlloc 图**里，栈聚合结果与 WPA 的 `Impacting Size` 是否一致（交叉验证两个工具的结论）。
7. ETW 栈的申请总量与 `memvad` 抓到的地址区间增长量的**定量对照**（本工程判定阈值：进程增量 / 系统增量 > 0.8 → 进程内问题）。

---

## 7. 离线复用清单

### A. 路线 A：PerfView

- [ ] `PerfView.exe`（单文件）放入 `tools\thirdparty\perfview\`
- [ ] .NET Framework ≥ 4.7.2（`Release` ≥ 461808）
- [ ] 被测应用的 PDB 与系统符号（`ntdll.pdb` 等）
- [ ] 执行前先跑 `PerfView.exe /?` 并把输出存档（各版本开关不同）
- [ ] 确认 PerfView **不联网取符号**（离线机必须）

### B. 路线 B / C：WPR

- [ ] `wpr.exe`（Windows 自带，无需安装；确认 `C:\Windows\System32\wpr.exe`）
- [ ] `tracerpt.exe`（Windows 自带）
- [ ] `tracefmt.exe` / `tracelog.exe` / `tracepdb.exe`（Windows Kits bin，注意**不在 PATH**）
- [ ] WPA（可选，需 ADK：`C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\`）
- [ ] 本仓库的 `scripts\tools\02_wpr_ram_trace.ps1`、`scripts\tools\05_perfview_etw.ps1`

### C. 目录与环境

- [ ] `C:\out`（ETL 落盘；**ETL 可能很大，文件模式无上限**）
- [ ] `C:\Symbols\App`、`C:\Symbols\Win`（符号目录）
- [ ] `_NT_SYMBOL_PATH=C:\Symbols\App;C:\Symbols\Win`（**不写 `srv*`**）
- [ ] 磁盘剩余空间 ≥ 10 GB（`-filemode` 是无上限文件）
- [ ] 如需换盘：`wpr -start <profile> -filemode -recordtempto D:\Temp`

### D. 执行前检查

- [ ] 会话是**管理员**（否则必被 `0x80070005` 拒）
- [ ] `wpr -status` 确认没有残留的采集会话（有则 `wpr -cancel`）
- [ ] 记录操作步骤与时间点（ETL 分析时要按时间轴对齐）
- [ ] 同时准备好 `memvad` 的快照脚本，做地址↔分配点交叉验证

### E. 执行后清理

- [ ] `wpr -cancel`（异常退出时务必执行，否则 ETW 会话一直占着）
- [ ] 删除或归档体积巨大的 ETL（`wpr -stop ... -compress` 已压缩）

### F. 结果归档

- [ ] `*.etl`（原始采集，**必须保留**，离线分析只能靠它）
- [ ] `*.csv`（tracefmt 版，优先看这份）与 `*_tracerpt.csv`
- [ ] WPA 导出的表截图 / CSV（`Impacting Size` 排名）
- [ ] 同窗口的 `memvad` 快照 JSON（地址视角）
- [ ] 采集期间的操作时间线（页面切换、加载图片等）
