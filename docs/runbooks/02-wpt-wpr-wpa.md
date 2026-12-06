# 02. WPT 完整版 (WPR + WPA) —— VirtualAlloc 调用栈  (P0)

> 这是清单里"不用改一行代码"就能拿到**内核级调用栈**的一招:
> WPR 用 ETW 在内核里记录每一次 VirtualAlloc/VirtualFree 以及当时的调用栈,
> WPA 里按 Stack 聚合就能直接得到"谁在申请大块内存"。

## 1. 这一招能回答什么问题

| 能回答 | 不能回答 |
|---|---|
| **谁在调用 VirtualAlloc**、每次申请多大、调用栈是什么 | 堆分配(malloc/operator new)的分配点 |
| 某个进程的 VirtualAlloc 提交量随操作序列的曲线 | 单个虚拟地址 → 分配块(那要 WinDbg) |
| 驻留集引用来源(ResidentSet / ReferenceSet profile) | 两次快照自动差分(ETL 不自带 diff) |
| 哪些是 Mapped File / Private 提交 | 需要管理员 |

**这是唯一一条能"不改代码、不装调试器"就拿到内核调用栈的路**。
自研 memtrack 拦的是 CRT 层(RtlAllocateHeap), ETW 拦的是内核层(VirtualAlloc),
两者覆盖面不同, 互为补充。

## 2. 前置条件

- **WPR**: Windows 8.1 起系统自带, `C:\Windows\System32\wpr.exe`
- **WPA**: 随 Windows ADK 分发, `C:\Program Files (x86)\Windows Kits\10\Windows Performance Toolkit\`
- **权限**: **采集必须管理员**; 纯分析已有 ETL 不需要
- **符号**: 栈要解析成函数名需要被测程序的 PDB 与系统符号
- **本机现状**:
  - wpr.exe 在, tracerpt.exe 在 (`C:\Windows\System32\`)
  - tracelog.exe / tracefmt.exe 在 `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\`(不在 PATH)
  - **没有 WPA**(没装完整 WPT)
  - **非管理员**: 实测 `wpr -start Heap -filemode` 返回 `0x80070005 (Access is denied)`,
    `wpr -start GeneralProfile -filemode` 返回 `0xc5585011`

## 3. 操作步骤

### 3.1 内置 profile 名(本机 `wpr -profiles` 实测, 版本 10.0.26100)

与内存相关的:

| Profile | 官方描述 | 用途 |
|---|---|---|
| **VirtualAllocation** | VirtualAlloc usage | **抓 VirtualAlloc 调用栈就用这个** |
| **Heap** | Heap usage | 堆事件 |
| **HeapSnapshot** | Heap snapshot | 堆快照 |
| **ResidentSet** | Resident Set analysis | 驻留集分析 |
| **ReferenceSet** | Reference Set analysis | 驻留集引用追踪 |

> **纠错**: **没有名为 `Memory` 的内置 profile**。

### 3.2 一条命令跑完整流程(推荐)

```powershell
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -Profile VirtualAllocation -DurationSec 30
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -Profile Heap -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
# 只做离线转换
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -ConvertOnly -Etl results\wpr\trace_xxx.etl
```

脚本会: 启动采集 → 等 N 秒 → 停掉落 ETL → 用 tracefmt/tracerpt 转成文本与 CSV。

### 3.3 手工命令

```cmd
:: 抓 VirtualAlloc 调用栈 (文件模式)
wpr -start VirtualAllocation -filemode

:: ... 复现问题 ...

:: 停止并保存
wpr -stop C:\out\valloc.etl "1GB commit leak repro" -compress

:: 查看状态 / 放弃本次录制
wpr -status
wpr -cancel

:: 合并多次采集
wpr -merge C:\out\valloc1.etl C:\out\valloc2.etl C:\out\merged.etl -compress
```

### 3.4 自定义 .wprp(只抓 VirtualAlloc 的栈)

官方支持 `wpr -exportprofile <profile> <file.wprp> -filemode` 导出内置 profile 改。
本工程参考导出的内容写了一个最小 profile:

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

启动:

```cmd
wpr -start C:\out\MyVAlloc.wprp!MyVAlloc.Verbose.File -filemode
wpr -stop C:\out\myvalloc.etl "pid 1234 valloc stacks"
```

### 3.5 没有 WPA 时的离线替代

```cmd
:: tracerpt (系统自带, 有正式命令参考)
tracerpt C:\out\valloc.etl -o C:\out\valloc.csv -of CSV -y -lr

:: tracefmt (Windows Kits 里, 需要 .tmf)
tracefmt C:\out\valloc.etl -o C:\out\valloc.txt
tracefmt C:\out\valloc.etl -o C:\out\valloc.csv -csv -csvheader
```

## 4. 输出判读

### 4.1 WPA 里看(官方《Troubleshoot processes and threads by using WPR and WPA》)

| 场景 | WPR profile | WPA 图与参数 |
|---|---|---|
| **Virtual allocation leak** | VirtualAlloc usage | **Memory > VirtualAlloc Commit LifeTimes**; Keys: **Type**, **Process**, **Stack**; Data: **Count (Sort by)**, **Impacting Size (MB)** |
| Pool leak | Pool usage | Memory > Pool; Keys: Type, Paged, Pool Tag, Stack |
| Handle leak | Handle usage | Memory > Handles |

**"VirtualAlloc 调用栈 + 进程过滤"的确切操作**: Memory > VirtualAlloc Commit LifeTimes 表,
把 **Stack** 拉进 Keys, 按 **Process** 过滤, Data 按 Impacting Size 排序。

### 4.2 CSV 里看(没有 WPA 时)

CSV 是**逐事件平铺表**, 没有自动聚合。要自己按 Stack 列 group by。
调用栈在 CSV 里通常以不可读的 ID/地址形式出现, 需要额外的符号解析, 所以
**"没有 WPA 时用 tracerpt"只能算兜底, 做栈聚合仍然推荐 PerfView 或 WPA**。

## 5. 局限与坑

- 采集要管理员(实测非管理员被拒)
- **文件模式会把磁盘写满**(官方: "the data is recorded to an unbounded file,
  which can grow in size until it fills the disk") → 先看磁盘余量, 或用 `-recordtempto` 换盘
- ETL 体积大; `-compress` 只能在 stop/merge 时用
- `wpr -stop` 后的 merge 阶段会生成 PDB, 可能很慢 → `-skipPdbGen`
- 没有 WPA 就做不了官方那种"按栈聚合"的图表
- ⚠️ 有技术博客指出 `Profile`/`ReferenceSet` 等经典关键字**只在 NT Kernel Logger
  会话上生效**, 在自定义名字的会话上会"静默无事件"。**这是二手来源, 未实测**。
  症状是"栈是空的" → 首要怀疑对象 → 改用 `wpr -start VirtualAllocation -filemode`

## 6. 本次预研的验证结果

| 项 | 状态 | 说明 |
|---|---|---|
| 内置 profile 列表 | **已实测** | `wpr -profiles` 输出 33 个 profile, 确认有 Heap / VirtualAllocation / HeapSnapshot / ResidentSet / ReferenceSet, **无 Memory** |
| 非管理员权限错误 | **已实测** | `-start Heap` → 0x80070005; `-start GeneralProfile` → 0xc5585011 |
| tracerpt / tracefmt 语法 | **已实测** | `tracerpt -?` 与 `tracefmt -?` 的帮助输出已完整抓取, 语法已按实际输出写进脚本 |
| tracelog / tracefmt 位置 | **已实测** | `C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\` |
| WPRP XML 结构 | 依据官方文档 + 本机导出 | 内置 profile 的真实 XML 已用 `wpr -exportprofile VirtualAllocation` 在本机导出确认 |
| **WPR 完整采集（本轮）** | ✅ 已实测 | `wpr -start VirtualAllocation -filemode` **返回 0**(上一轮非管理员被拒 0x80070005 / 0xc5585011); 采集期间跑 harness(leak-mode=image, 16 步), `wpr -stop` 成功 → **110 MB ETL**(`results\wpr_admin\valloc.etl`, 115,343,360 字节) |
| **tracerpt 转 CSV（本轮）** | ✅ 已实测 | **315.4 MB / 693,576 行 / 14.7 秒**; 事件名 Top: PageFault 219,354、`{b3e675d7-...}` 209,946(经典 Windows Kernel Trace Provider)、StackWalk 60,645 等 |
| **现代内核内存事件解不开（本轮）** | ⚠️ 已实测(坑) | 经典 `MemAlloc`/`MemFree` **不产生**; `Microsoft-Windows-Kernel-Memory`(GUID `{a669021c-c450-4609-a035-5af59af4df18}`)事件 User Data **只剩 `DataSize=N`**, tracerpt / tracefmt **解不开字段与栈** → **按栈聚合不能靠 tracerpt** |
| **etlstack 离线栈聚合（本轮，本篇核心产出）** | ✅ 已实测 | 110 MB ETL → 590,448 事件、有调用栈 True、命中分配 557 次 / 617.32 GB、**调用栈解析率 100%**; `multipage_harness` 的 **1.00 GB / 16 次 / 单次 64.07 MB** 与 memtrack **完全吻合**; 栈里有 `qt6gui!` / `multipage_harness!` / `ucrtbase!` 等真实模块, `ntoskrnl!` 等系统模块**只有模块名没有函数名**(系统 PDB 不在本地缓存); 产出 `multipage_harness!MultiPageApp::runNextStep  (D:\test\Shining_QT\src\multipage\MultiPageApp.cpp:178)` —— **这就是"文件:行"** |
| WPA 图形化分析 | 📄 依据官方文档, 未实测 | 本机仍未安装 WPA; 图形化的"按栈聚合"这一条**没有验证过** |

> `etlstack` 的用法、TraceEvent 3.1.21 的 API 坑、以及符号化方案见 [05-perfview-etw.md](05-perfview-etw.md) 第 6 节。

**还需在有权限的机器上验证**:
1. 自定义 wprp 的进程过滤写法(官方文档没有逐字给出)
2. 30 秒定长采集在 1 GB 级进程上产生的 ETL 体积 —— 本轮只有 harness 16 步的 **110 MB** 这一个实测值
3. 同一份 ETL 在 WPA 的 `Memory > VirtualAlloc Commit LifeTimes` 里, Stack 列的呈现是否与 `etlstack` 的聚合结论一致

## 7. 离线复用清单

- [ ] 完整 WPT 已安装(WPA 可执行文件存在)
- [ ] 能以管理员身份运行 wpr
- [ ] 磁盘留够空间(1 GB 级进程 30 秒采集可能产生几百 MB ETL)
- [ ] 符号路径已设为本地目录
- [ ] 采集后立刻 `wpr -stop` 保存, 别让会话开着
- [ ] ETL 归档(它就是"可复现的证据")
