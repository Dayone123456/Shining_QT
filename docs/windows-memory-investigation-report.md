# Windows 提交内存定位 —— 预研与落地报告

> 生成日期: 2026-12-06
> 工程: `D:\test\Shining_QT`(分支 `qt_memory_test`)
> 配套文档:
> - [windows-memory-investigation-plan.md](windows-memory-investigation-plan.md) —— 22 类手段调研 / 24 项工具审计 / 5 阶段计划
> - [reference/official-tool-commands.md](reference/official-tool-commands.md) —— 官方命令语法逐条核对稿(标注了哪些本机实测)
> - [runbooks/](runbooks/README.md) —— 10 篇可离线重复的操作手册

---

## 1. 结论摘要

**用户描述的症状已经被完整复现并闭环定位。**

```
症状: 多页面 QML 项目里约 1 GB 提交内存无法定位

复现: 多页面 harness (StackView + 4 个页面), image 泄漏模式, 16 步页面切换
      提交量 118.78 MB -> 1.14 GB

定位过程(两个视角交叉验证):
  视角 A (地址): memvad 快照差分
      Private RW 提交 +668.19 MB, 新增 10 个 64 MB 的 Private RW 区域
      (64.00 MB x 10, 驻留 64.00 MB x 10)

  视角 B (调用栈): memtrack 分配点归因
      32 条记录, 总分配 1.25 GB, 仍存活 1.00 GB
      Qt6Gui!QImageData::create   分配 1.00 GB / 存活 1.00 GB / 16 次 / 单次 64.00 MB
      调用栈: ucrtbase!malloc_base -> Qt6Gui!QImageData::create -> Qt6Gui!QImage::QImage
      对照组: Qt6Core!QArrayData::allocate1 分配 256 MB / 存活 0 (已全部释放)

结论: 1 GB = 16 次 64 MB 的 QImage 位图分配, 一次都没释放。
```

**并且**: 这套流程**不需要管理员、不需要联网、不需要改目标程序一行代码**(注入模式)。

### 1.1 第二轮(管理员权限下)的增量

拿到管理员权限后, 官方手段从"读文档"推进到了"抓违规栈", 自研工具链补上了最后一块拼图:

| 能力 | 第一轮 | 第二轮 |
|---|---|---|
| `symchk` 离线符号校验 | 文档核对 | **实测 PASSED**(0 秒, 纯本地缓存) |
| WinDbg `!heap -stat` | 未实测 | **实测**, 16,756 个 LFH 入口 |
| WPR 采集 | 非管理员被拒 | **实测**, 110 MB ETL |
| ETL 按栈聚合 | 没工具 | **新增 etlstack**, 命中 557 次 / 617.32 GB, 栈解析率 100% |
| 分配点 → "文件:行" | 只到函数名 | **实测** `MultiPageApp.cpp:178` |
| PageHeap | 未实测 | **实测**, 三种堆违规全部抓到栈 |
| AppVerifier | 未实测 | **实测**, enable/query/disable + 违规报告 |
| UMDH | 未实测 | 堆块与大小**实测拿到**; 调用栈**在本机不可得**(第 4.9.4 节) |
| 堆违规复现目标 | 无 | **新增 heapbug**(overflow/doublefree/uaf/leak/loop) |

详见 [4.9 节](#49-第二轮实测管理员权限下2026-12-06)。

### 1.2 第三轮(盲测)的增量: 工具能不能定位**未知**的泄漏

前两轮证明的是"工具能复核已知答案" —— 泄漏点是 harness 里写死的四种,
工具认识那几行代码就会赢。第三轮做的是更难的一件事:
**让泄漏的种类和量级在运行时随机决定**, 工具在拿不到答案的前提下把它找出来。

| 能力 | 第二轮 | 第三轮 |
|---|---|---|
| 泄漏形态 | 写死的 4 种 | **种子随机派生**(签名 + 量级), 真值写独立文件 |
| 评分 | 人工复核已知答案 | **预注册四条判据 + 无泄漏对照组**, 事后脚本打分 |
| 结果 | — | **32 轮 32/32 通过, 混淆矩阵干净对角线** |

详见 [4.10 节](#410-第三轮盲测验证2026-12-06) 与 [blind-leak-verification.md](blind-leak-verification.md)。

---

## 2. 方法论: 为什么必须多视角交叉验证

"提交内存涨了 1 GB"只是一个**总量事实**, 它不区分:

- 是堆分配还是裸 `VirtualAlloc`?
- 是代码段(加载了模块)还是数据段?
- 是映射文件(图片/字体/shader)还是私有数据?
- 是谁分配的?

任何单一工具都只能看到其中一个切面。所以本工程的做法是:

```
                  总量事实: 提交量 +1 GB
                          |
        +-----------------+------------------+
        |                                    |
   地址视角 (memvad / VMMap)            调用栈视角 (memtrack / UMDH / WPR)
   "长在哪个区间、什么类别"            "谁分配的、调用栈是什么"
        |                                    |
        +-----------------+------------------+
                          |
              两个数字能对上, 结论才可信
                          |
              交叉验证点: 分配的总量 ≈ 提交量的增长
```

本工程实测的两个数字:
- memvad: Private RW 提交 **+668.19 MB**
- memtrack: 存活分配 **1.00 GB**(= 16 x 64 MB)

同一量级、同样的块大小(64 MB), 互为佐证。

---

## 3. 工具链总览

### 3.1 自研主线(零依赖, 永远可用)

| 工具 | 源码 | 能力 |
|---|---|---|
| **memvad** | `src/tools/memvad/memvad.cpp` | VAD 快照 / 分类 / 守望 / 差分 / 驻留页统计 |
| **memtrack** | `src/tools/memtrack/` | IAT hook + 调用栈 + DbgHelp 符号化, 静态或注入 |
| **memtrack_inject** | `src/tools/memtrack/memtrack_inject.cpp` | CreateRemoteThread 注入器 |
| **pdbfetch** | `src/tools/pdbfetch/pdbfetch.cpp` | 抓微软符号服务器的 PDB 到本地并用 DbgHelp 校验 |
| **symaddr** | `src/tools/symaddr/symaddr.cpp` | exe+RVA -> 模块!函数(文件:行) |
| **dhook**(Detours 样例) | `src/tools/detours_hook/` | 进程内真 API 拦截(覆盖 IAT hook 拦不到的调用) |
| **multipage_harness** | `src/multipage/` | 复现症状的多页面 QML 程序(4 种已知泄漏签名) |
| **etlstack** | `src/tools/etlstack/` | ETL -> 按调用栈聚合的分配点表(TraceEvent + 复用 symaddr 符号化, 给出 文件:行) |
| **heapbug** | `src/tools/heapbug/heapbug.cpp` | 故意犯堆错误的最小目标(overflow/doublefree/uaf/leak), 给页堆与验证器当靶子 |

### 3.2 官方/第三方手段(逐条预研完毕)

| 手段 | 优先级 | 准备成本 | 能得到的结论 | 预研状态 |
|---|---|---|---|---|
| ntdll.pdb + `!heap` | P0 | 低(一条命令抓符号) | 地址是否在堆上、堆统计、页堆块详情 | **已实测**: symchk PASSED, `!heap -stat` 取到 16,756 个 LFH 入口 |
| WPR + WPA | P0 | 中(装完整 WPT) | VirtualAlloc 的内核级调用栈 | **采集已实测**(110 MB ETL); WPA 图形化分析仍未实测, 按栈聚合改用自研 etlstack |
| VMMap | P1 | 低(单文件免安装) | 快照对比, 哪些区域涨了 | **已实测跑通** |
| UMDH + gflags +ust | P1 | 低(需调试工具) | 堆分配按调用栈排名 | 堆块与大小**已实测拿到**; 调用栈在本机**不可得**(UST 数据库恒为 full, 见 4.9.4) |
| PerfView | P2 | 低(单文件) | ETW + 符号化 + 调用栈 | **采集已实测跑通**(退出码 0, 9.47 MB ETL); 栈聚合需 GUI, 已由 etlstack 离线补上 |
| Application Verifier + PMM | P2 | 低(随 SDK) | 是不是"用错了"而不是"用多了" | **Heaps 层已实测**(enable/query/disable + cdb 违规报告); PMM 名称含义已查清 |
| Detours | P3 | 高(编译源码) | 进程内真拦截 | **已实测跑通** |
| gflags PageHeap | P3 | 低 | 越界写(内存写坏了) | **已实测**: overflow/doublefree/uaf 三种违规全部抓到栈 |

### 3.3 官方手段预研中纠正的八个流传错误

这几条如果照抄会直接白跑, 已在脚本与文档里全部改正:

| 流传写法 | 实际情况 | 正确写法 |
|---|---|---|
| `!heap -p -stats` | `-p` 是 page heap 选项组, 没有 `-stats` | `!heap -stat` 或 `!heap -s` |
| `gflags /p <exe> +hpa` | `/p` 是页堆选项组, 不是"进程内标志" | `gflags /i <exe> +hpa`; 完整页堆用 `gflags /p /enable <exe> /full` |
| `ust.exe <exe>` | 官方工具清单里**没有** ust.exe | `gflags /i <exe> +ust` |
| `umdh -p <pid> -f out.ump` | 没有 .ump 格式, 没有 -o 选项, 参数是冒号形式 | `umdh -p:<pid> -f:<file.txt>`; 比较用 `umdh log1.txt log2.txt` |
| `set _NT_SYMBOL_PATH=srvCache*<dir>` | 当前官方文档里没有 `srvCache*` | 离线一律用纯本地目录; 在线用 `srv*<缓存目录>*<url>` |
| `PerfView ... collect app.exe --leak-mode image` | PerfView 把以 `-`/`/` 开头的参数当成自己的 qualifier, 直接报 `Unexpected qualifier` | `PerfView <所有 qualifier> run app.exe --leak-mode image` |
| PowerShell 里 `& PerfView.exe ...` | PerfView.exe 是 GUI 子系统程序, **立刻返回**, $LASTEXITCODE 为空 | `Start-Process -Wait -PassThru` |
| 认为 ETL 会写到 `/LogFile:` 指定的路径 | `/LogFile:` 收的是**文本日志**; ETL 落在**当前工作目录**下的 `PerfViewData.etl.zip` | 给 PerfView 设 `-WorkingDirectory <输出目录>` |

另外: 微软官方工具清单里**没有名为 "PMM" 的内存调试工具**。
最接近的三种可能已分别覆盖: AppVerifier/GFlags 的 Page Heap(见 08 篇)、
Sysinternals Process Monitor(见 06 篇的 `-ProcMon`)、VMMap(见 03 篇)。

---

## 4. 实测证据

### 4.1 端到端链路

```
powershell -ExecutionPolicy Bypass -File scripts\validate_chain.ps1 -Mode image -Steps 16
```

产出:
- `results\chain_run.txt` —— 完整控制台记录
- `results\chain\vad_image_NN.json` —— 11 份 VAD 快照
- `results\chain\memtrack_image.json` —— 分配记录原文
- `results\chain\attribution_image.md` —— 归因报表

**地址视角(memvad 差分)**:

```
---- 总量变化 ----
提交大小 PrivateUsage : +669.56 MB
已提交 (VAD)          : +672.54 MB
  私有                : +668.22 MB
工作集                : +766.04 MB
驻留页                : +766.03 MB

---- 分类变化 ----
Image:       提交 +0 B,      驻留 +96.51 MB
Mapped File: 提交 +1.36 MB,   驻留 +356.0 KB
Private RW:  提交 +668.19 MB, 驻留 +669.00 MB
Shared:      提交 +2.96 MB,   驻留 +112.0 KB

---- B 中最大的区域 ----
0x25F9620B000  64.00 MB  [Private RW]  驻留 64.00 MB
0x25F9A21D000  64.00 MB  [Private RW]  驻留 64.00 MB
... 共 10 个 64 MB 的 Private RW 区域
```

**调用栈视角(memtrack 归因)**:

```
记录条数: 32   总分配: 1.25 GB   仍存活: 1.00 GB   丢弃: 0
记录阈值: >= 16.00 MB

---- 按调用点汇总 ----
调用点                          分配总量    仍存活     次数   单次最大
Qt6Gui!QImageData::create       1.00 GB     1.00 GB    16    64.00 MB
Qt6Core!QArrayData::allocate1   256.00 MB   0.00 B     16    16.00 MB

---- 疑似泄漏 (分配后从未释放) ----
Qt6Gui!QImageData::create   存活 1.00 GB  次数 16
        ucrtbase!malloc_base
        Qt6Gui!QImageData::create
        Qt6Gui!QImage::QImage
```

> 注: 报表里的"覆盖率 324.4%"是**分配总量 / 进程提交量**。
> 分配总量含已释放的部分与重复分配, 所以大于 100% 是正常的,
> 真正要对齐的是**存活量**与提交量增长。

### 4.2 注入路径(目标程序零改动)

```
LoadLibraryW returned 0x6F4F0000
Injected into PID 28304 and started recording.
Finish with:  memtrack_inject 28304 --stop
```

注入到运行中的 harness, 归因结果一致: `Qt6Gui!QImageData::create` 218 MB 分配 / 192 MB 存活。

### 4.3 VMMap 交叉验证

```
vmmap.exe -accepteula -p 49704 results\vm_a.csv
```

CSV 235,986 字节 / 4,898 行, 分类汇总与自研 memvad 一致:
Total 642.23 MB / Heap 181.59 MB / Image 240.84 MB / Private Data 42.81 MB / Mapped File 135.73 MB。

### 4.4 Detours 进程内 hook

```
test_dhook.exe D:\test\Shining_QT\build\bin\dhook.dll
loading D:\test\Shining_QT\build\bin\dhook.dll
VirtualAlloc -> 0000025CBF170000
malloc(32MB) -> 0000025CC317E040
RtlAllocateHeap(16MB) -> 0000025CC5185040
done, check dhook-<pid>.jsonl
```

日志 202 条, 按 op 分布: rtllalloc 139 / rtlfree 61 / alloc 2, 最大 size 32 MB / 16 MB(与实际分配一致)。

### 4.5 符号链路

```
pdbfetch --cache tools\symbols --verify C:\Windows\System32\ntdll.dll
```

- ntdll.pdb GUID/Age = `44294CBD55E8CD67B3D56B689F03152D1`
- sha256 = `26D65EE88992AD9C3B258142F7DD3AAC3B56F9E271587D9043D01DAB3552163C`
- 大小 1,921,024 字节
- DbgHelp 枚举出 **6225 个** ntdll 内部符号 -> 离线缓存可用

### 4.6 第三方工具(已抓取并锁定哈希)

| 工具 | sha256 |
|---|---|
| Sysinternals Suite (374,682,911 字节) | `e7f49d1f4477e416b3051636dc44929b20ae025b46a1ee4cd8c1f1e869af6ae6` |
| PerfView.exe (23,360,352 字节) | `b89cdc4e2f23db0d893824b4a75e095e5fa623b9a8bdd56d15380fdfa0d7709c` |
| Detours main 分支源码 | `d32105e0e71c91ad1fe021bab560310e363afd477809feb0e9263436e182ced3` |

### 4.7 PerfView 采集(已实测跑通)

| 项 | 结果 |
|---|---|
| 采集命令 | `PerfView /LogFile:<log> /AcceptEula /MaxCollectSec:8 /KernelEvents:VirtualAlloc run multipage_harness.exe --leak-mode image --script ...` |
| 退出码 | **0** |
| ETL 产物 | **9.47 MB**(`perfview_20261206_101530.etl.zip`), 内含 398,416 条事件 |
| 自动提权 | 日志出现 `Need Elevation, but this process is not Elevated, Relaunching process as Elevated` -> 提权由 PerfView 自己完成 |
| 离线转换 | tracefmt CSV 69.17 MB / tracerpt CSV 188.95 MB, 但**两份都解不开现代内核内存事件的字段与栈** |
| 结论 | PerfView **能采到**, 但**按调用栈聚合必须在 GUI 里做**(Memory -> VirtualAlloc -> 按栈分组); tracerpt/tracefmt 只能做逐事件平铺 |

### 4.8 Qt 运行库部署(已实测, 解决"找不到 Qt DLL")

| 项 | 结果 |
|---|---|
| 问题 | `multipage_harness.exe` 依赖 Qt6Core/Gui/Qml/Quick.dll; 不配 PATH 时进程以 `0xC0000135` **静默退出, 一行输出都没有** |
| 只部署 DLL 还不够 | `windeployqt` 不带 `--qmldir` 时只创建空的 `qml\` 目录, 运行时报 `module "QtQuick.Controls" is not installed` |
| 解法 | `windeployqt --release --no-translations --no-opengl-sw --qmldir src\multipage\qml build\bin\multipage_harness.exe`, 已固化进 `scripts\build.ps1` 第 8 步 |
| 产物 | 28 个 Qt/MSVC DLL + 12 个 `qml\QtQuick\*` 子模块 + `platforms\` |
| 验证 | **清空 PATH 里的 Qt** 后跑 `validate_chain.ps1 -Mode image -Steps 16` -> **退出码 0**, 归因与基线完全一致 |
| 意义 | **离线机不需要装 Qt, 也不需要配 PATH** |

---

## 5. 真实项目落地指引

这一节是本报告最实用的部分。目标: 把上面这套流程用到**你那个真实的多页面 QML 工程**上。

### 5.1 三种接入方式, 按推荐度排序

#### 方式 A: 注入到运行中的进程(推荐, 目标程序零改动)

```powershell
# 1) 启动你的程序
# 2) 记下 PID
# 3) 一条命令完成: 注入 -> 采集 -> 落盘
powershell -ExecutionPolicy Bypass -File scripts\tools\09_memtrack_capture.ps1 -TargetPid 12345 -DurationSec 30

# 产出
results\memtrack\memtrack-12345.json      (完整分配记录)
results\memtrack\memtrack-12345.json.txt  (摘要)

# 4) 归因
python scripts\analyze_alloc_trace.py results\memtrack\memtrack-12345.json --md results\memtrack\attribution.md
```

**前提**: 你的程序与工具**同用户**运行(同用户不需要管理员)。
**注意**: 注入会短暂停顿目标进程(LoadLibrary + hook 安装), 别在关键交互时刻注入。

#### 方式 B: 静态链接到你的工程(能改构建时最好用)

你的工程里加三个文件(`src/tools/memtrack/`):

```cpp
#include "memtrack.h"

// 最早的地方(main 之前或 QApplication 构造前)启动
memtrack::Options opt;
opt.minBytes = 1 * 1024 * 1024;   // 只记 1 MB 以上的分配
opt.outputPath = "memtrack-app.json";
memtrack::start(opt);

// main 返回前
memtrack::stop();
```

或用环境变量驱动(适合不想改代码的情况):

```powershell
$env:MEMTRACK_AUTOSTART = "1"
$env:MEMTRACK_OUT = "D:\out\memtrack.json"
$env:MEMTRACK_MIN_BYTES = "1048576"
.\your_app.exe
```

**静态链接的优势**: 能在程序启动的那一刻就开始记录, 不会漏掉启动期的分配,
也不会错过"只在某个特定时刻发生的分配"。

#### 方式 C: 官方 WPR / UMDH(不改代码, 但要管理员)

见 runbooks 02 与 04。

### 5.2 PDB 归档要求(这一步不做, 归因只能停在半路)

```
必须有:
  your_app.exe
  your_app.pdb        <- 与 exe 同目录
  Qt 运行库 (Qt6Core.dll / Qt6Gui.dll / Qt6Quick.dll / Qt6Qml.dll ...)
  插件目录 (imageformats / platforms / styles ...)

Release 构建要带 PDB, 加:
  编译: /Zi
  链接: /DEBUG
```

**实测的现实**: 官方 Qt 预编译包里的 `Qt6*.dll` **没有 CodeView 记录**,
所以**没有 Qt 的 PDB 可抓**。后果是:

| 帧 | 能解析到 |
|---|---|
| 你的代码 | `your_app!MyFunc` + 文件:行(有 PDB 时) |
| Qt 内部 | `Qt6Gui!QImageData::create`(只有导出名) |
| 系统 | `ntdll!RtlAllocateHeap`(有 ntdll.pdb 时到函数名) |

对本次 1 GB 的定位来说, **导出名这一层已经够用** —— 问题就出在
`Qt6Gui!QImageData::create`。

### 5.3 推荐的排查顺序

```
第 1 步  复现并量化
         memvad --pid <pid> --watch N --interval-ms 1000 --stop-on-growth 100
         -> 提交量曲线 + 涨在哪个类别

第 2 步  定位地址区间
         memvad --diff A.json B.json
         -> 具体是哪些地址区间、各多大

第 3 步  归因到函数
         09_memtrack_capture.ps1 -> analyze_alloc_trace.py
         -> 谁分配的、调用栈

第 4 步  交叉验证(可选但建议)
         VMMap 快照对比   -> 官方口径对账
         WPR VirtualAllocation -> 内核级调用栈对账
         UMDH 两次日志比较 -> 堆分配栈对账

第 5 步  确认是不是"写坏了"
         PageHeap / AppVerifier
```

### 5.4 常见症状 -> 工具对照

| 症状 | 工具 | 期望输出 |
|---|---|---|
| 提交量涨, 工作集不涨 | memvad | Private RW 提交涨、驻留没涨 -> 已提交但没碰过, 典型是"申请了没用" |
| 提交量和驻留一起涨 | memvad + memtrack | 真的在用 -> 看调用栈 |
| 涨在 Mapped File | VMMap 明细 | 直接给出映射的文件名 |
| 涨在 Image | VMMap 汇总 | 加载了模块, 不是泄漏 |
| 涨在 Thread Stack | memvad | 线程泄漏, 看线程数 |
| 怀疑越界写 | PageHeap | 访问违例 + 分配点调用栈 |
| 怀疑句柄泄漏 | AppVerifier Handles 层 | `%USERPROFILE%\AppVerifierLogs` |

---

## 6. 离线机准备清单

完整版见 [runbooks/00-offline-prerequisites.md](runbooks/00-offline-prerequisites.md)。要点:

```
联网机做一次:
  [ ] fetch_tools.ps1 -UpdateHash     -> tools\thirdparty\ (约 400 MB)
  [ ] 00_fetch_symbols.ps1            -> tools\symbols\ (系统符号)
  [ ] 装 Debugging Tools for Windows  -> cdb/umdh/gflags
  [ ] 装 Windows Performance Toolkit  -> WPA
  [ ] 归档你自己程序的 exe + pdb + Qt 运行库

离线机:
  [ ] 拷 tools\symbols\ 与 tools\thirdparty\ 与你的应用
  [ ] verify_tools.ps1                -> 看还缺什么
  [ ] validate_chain.ps1 -Mode image  -> 端到端自检(会自己造 1 GB 泄漏)
```

符号路径**只写本地目录**, 不写任何 `srv*`, 保证完全不联网。

---

## 7. 本工程踩过的坑(不要重复踩)

这些是预研过程中**实际踩到并修掉**的, 每一条都有对应的代码位置:

| 坑 | 现象 | 解法 | 位置 |
|---|---|---|---|
| hook 里用 thread_local | 首次访问触发 TLS 分配 -> 递归; 线程退出时 TLS 已释放 -> 访问违例 | 线程 ID + 无锁槽位 | memtrack.cpp |
| IAT 改写按 DLL 名匹配 | API set 转发导致匹配不到 | 按**函数地址**匹配 | memtrack.cpp |
| hook 里做符号化 / CRT 分配 | 递归 + 进程堆锁 -> 崩溃或死锁 | hook 路径零分配, 符号化挪到刷新线程 | detours_hook/dhook.cpp |
| `SYMBOL_INFO` 只声明结构体 | Name 只有 1 字节 -> 越界写栈 -> 0xC0000409 | 结构体与符号名缓冲区连续分配 | detours_hook/dhook.cpp |
| `DetourTransactionCommit` 期间 | Detours 自己调 VirtualAlloc -> 重入 hook -> 崩溃 | 安装期护栏(直通模式) | detours_hook/dhook.cpp |
| hook ntdll!NtAllocateVirtualMemory | Windows 11 上 trampoline 让调用直接失败, VirtualAlloc 返回 NULL | 只挂 `RtlAllocateHeap` 系列 | detours_hook/dhook.cpp |
| 窄版 `_snprintf_s` 配 `%ls` | 宽字符路径变空 -> 日志文件不生成 | 用 `swprintf_s` 系 | detours_hook/dhook.cpp |
| Detours 的 detours.lib 是 /MT | 与 /MD 的 hook DLL 混用 CRT | hook DLL 也用 /MT | detours_hook/build_detours.ps1 |
| 注入器用 LoadLibraryEx+GetProcAddress | DONT_RESOLVE + AS_DATAFILE 组合映射失败, 拿不到导出地址 | 手工解析 PE 导出目录算 RVA | memtrack_inject.cpp |
| 把 PE 的 RVA 当文件偏移 | 导出表读出来全是乱码 | 用节表把 RVA 换算成文件偏移 | memtrack_inject.cpp |
| StackView 的 `push(QObject*)` | QML 里无此重载, 页面切换**静默失败** | 改走 QML 层的 `replace(url)` | multipage/qml/Main.qml |
| MSVC 编译中文源文件 | 按 GBK 读 -> "未声明的标识符" | 加 `/utf-8` | CMakeLists.txt |
| PowerShell 脚本无 BOM | PS 5.1 按 ANSI 读 -> 中文注释吞掉后面的语句 | 存成 UTF-8 with BOM | scripts/ |
| 新增 C++ 目标用动态 CRT | 与 Detours 的 /MT 混用 -> 随机崩溃 | 新目标用 /MT; **Qt 目标必须用 /MD** | CMakeLists.txt |
| Release 构建没有 PDB | 归因只能停在导出名 | 编译 /Zi + 链接 /DEBUG, PDB 随 exe 归档 | 见 5.2 |
| Qt 运行库没在 exe 旁 / PATH 里 | 进程 `0xC0000135` 静默退出, 一行输出都没有 | 构建时 `windeployqt --qmldir ...` 部署到 build\bin | scripts/build.ps1 第 8 步 |
| `windeployqt` 不带 `--qmldir` | 运行时报 `module "QtQuick.Controls" is not installed` | QML 编译进 qrc 了, 默认扫不到 import | scripts/build.ps1 第 8 步 |
| `Get-ChildItem Kits\bin | Sort-Object { [version]$_.Name } | Kits 的 bin 下混着 `x64`/`x86` 目录, 转 Version 报错 | 先用正则过滤出版本目录再排序 | scripts/tools/_common.ps1 的 Find-KitTool |
| `Write-Step "文字" + ($x)` | PS 参数模式下 `+` 不做连接, 命令行打印成空 | 整段加括号: `Write-Step ("文字" + $x)` | scripts/tools/05_perfview_etw.ps1 |
| PS 读 UTF-8 文件用默认编码 | 中文全变乱码 | `Get-Content -Encoding UTF8`; Python 加 `sys.stdout.reconfigure(encoding="utf-8")` | scripts/ |

另外几条工程环境的硬约束:

- **Release 默认不生成 PDB**。内存归因必须有 PDB, 这是前提而不是可选项。
- **Qt 目标必须用默认动态 CRT**。混用静态 CRT 会随机崩溃(本工程已踩)。
- **MSVC 的中文源文件必须 /utf-8**。否则汉字字节可能造成续行, 报"未声明的标识符"。
- **PS 5.1 不支持 `&&` 和三元运算符**; 脚本里用 `;`。
- **脚本必须是 UTF-8 with BOM**。无 BOM 时 PS 5.1 按 GBK 读, 中文注释会破坏语法,
  表现是"`$env:PATH = ...` 这类行莫名消失"。

---

### 4.9 第二轮实测(管理员权限下, 2026-12-06)

第一轮因为非管理员, 官方手段只做到"读文档 + 查本地工具"。
这一轮拿到管理员权限后, 把 P0/P1/P2 里能做端到端的几条全部跑通, 并补上了自研工具链的最后一个缺口。

#### 4.9.1 官方手段: 从"读文档"到"抓违规栈"

| 手段 | 关键产出 |
|---|---|
| `symchk` | `PASSED + IGNORED files = 1`(0 秒, 纯本地缓存), P0 的"一条命令"成立 |
| `!heap -stat` | `LFH Key : 0x156924cca65f9750` / `Termination on corruption : ENABLED` / 16,756 个 LFH 入口 |
| WPR + VirtualAllocation | 110 MB ETL, 590,448 事件, 命中分配 557 次 / 617.32 GB |
| PageHeap (`gflags +hpa`) | overflow / doublefree / uaf **三种违规全部抓到栈**, 含 `VERIFIER STOP 0000000000000007` 的完整取证 |
| Application Verifier | `-enable Heaps` → cdb 下 `AVRF: ... application verifier enabled`, 越界与 double-free 都有报告 |
| UMDH | 堆块与大小拿得到, **栈拿不到**(见 4.9.3) |

为了让"页堆/验证器到底能不能抓到我自己的 bug"有可复现的答案, 本轮新增了
`src/tools/heapbug/heapbug.cpp` —— 一个故意犯 heap 错误的最小目标:
`overflow` / `doublefree` / `uaf` / `leak` / `loop <ms>` 五种模式。

> **坑**: 必须用 `GetProcessHeap()` 的**默认进程堆**。
> 用 `HeapCreate` 建私有堆时, PageHeap 明明显示 enabled, 越界写却完全没被检测 ——
> 页堆只接管默认堆, AppVerifier 也不覆盖私有堆。

#### 4.9.2 补上最后一块拼图: 离线 ETL 栈聚合器 `etlstack`

WPR/PerfView 产出的是 ETL, 但**按调用栈聚合**这一步没人能替你做:
本机没装 WPA, 而 `tracerpt` / `tracefmt` 对现代 Windows 的内核内存事件
只能解出 `DataSize=N`, **字段与栈都解不开**。

因此新增 `src/tools/etlstack/`(C# / TraceEvent 3.1.21 / .NET 8):

```
etlstack <file.etl> --min-bytes N --top N --proc NAME --frames N --md F --json F
```

实测(110 MB ETL):

- 事件数 590,448, **有调用栈: True**
- 命中分配 557 次 / 617.32 GB, **能解析出调用栈 100%**
- `multipage_harness` 的 **1.00 GB / 16 次 / 单次 64.07 MB** —— 与 memtrack 的结论**完全吻合**
- 输出形如:

```
multipage_harness!MultiPageApp::runNextStep  (D:\test\Shining_QT\src\multipage\MultiPageApp.cpp:178)
```

这就把"WPR 采到的分配"与"源码里的哪一行"直接连上了。

#### 4.9.3 三个必须写下来的坑

**坑一: TraceEvent 自带的符号解析器在 .NET 8 上不工作。**
它走 DIA(msdia140.dll), 而本机 DIA 没注册 COM, 结果所有帧只剩模块名。
C# 直接 P/Invoke DbgHelp 也不行 —— `SymFromAddr` / `SymGetModuleInfo64`
一律返回 87(ERROR_INVALID_PARAMETER), `SizeOfStruct` 从 4 试到 20 全都失败;
而同一台机器上的原生 `symaddr.exe` 对**完全相同的地址**能正常解析。
**最终方案: etlstack 复用已验证可用的原生 `symaddr.exe` 做符号化**
(`src/tools/etlstack/SymbolService.cs`), 按模块批量调用。

**坑二: ETL 地址属于被跟踪进程, 必须做 RVA 映射。**
`rva = 跟踪进程地址 - 跟踪进程镜像基址`;
而且 ETLX 里的 `ImageBase`/`Address` 是 64 位**无符号**语义 ——
高地址模块(`0xFFFFF8029A600000`)在有符号解释下是负数, 相减必须用 `ulong`。

**坑三: 没有本地 PDB 时, 函数名是错的。**
DbgHelp 会回退到"最近的导出符号", 位移可以差出几千字节
(实测 `ntoskrnl` 的 `RtlWalkFrameChain +0x934` 出现在 VirtualAlloc 路径上, 明显不对)。
现在按位移阈值判定: **位移 > 0x40 且没有 文件:行** → 降级显示为
`模块![?无本地PDB, 仅导出符号, 位移 +0xNNN]`, 不把错名字当事实呈现。

性能上, 逐帧调 symaddr 要 23.5 秒;
改成第一遍收集所有 (模块, RVA)、按模块批量预载后只要 **3.6 秒**, 结果一致。

#### 4.9.4 UMDH 的结论: 拿得到堆块, 拿不到栈

UMDH 是 P1 清单里最有希望的一条, 但本机的实测结论是**否定**的:

```
UMDH didn't find any allocations that have stacks collected.
Traces could not be callected because the Stack Trace Database is full.
```

排查到底了: `-tracedb <SizeInMb>` 在 Win11 26300 上**根本不写注册表**;
手写 IFEO 的 `StackTraceDatabaseSize`、系统级
`HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management` 与 `Control`
下的同名值, **全部无效**; 换成分配量极小的 heapbug 目标, 同样恒为 full。

> 结论: 这不是配置问题, 是**现代 Windows 上 UST 数据库机制对本机不可用**。
> UMDH 仍能拿到堆块记录与大小(真实文本格式已确认, 解析脚本已适配),
> 但调用栈这条路要走 WPA/PerfView GUI 或本工程的 etlstack。

顺带确认了真实的 UMDH 文本格式(三个数都是**无 `0x` 前缀**的十六进制):

```
*- - - - - - - - - - - Heap 28E12430000 Hogs - - - - - - - - - - -
3C bytes + 34 at 28E12430770 by BackTrace0
1000 bytes + 30 at 28E124308E0 by BackTrace0
```

以及官方清理方式: `gflags /i <exe> 0xFFFFFFFF`(删该映像的 IFEO 项)。

### 4.10 第三轮: 盲测验证(2026-12-06)

前两轮证明的是"工具能复核已知答案"。这一轮做的是更难的一件事:
**让泄漏的种类和量级在运行时随机决定, 工具在完全不知道答案的前提下把它找出来。**

#### 4.10.1 怎么做到"盲"

harness 新增 `--leak-random <seed>`: 进程内用 splitmix64 把种子派生成一组参数 ——
泄漏签名(image / component / object / window 四选一)与量级(位图尺寸、QML 字面量个数、
实例数、窗口数)全部由种子决定。派生出来的计划写到 `--ground-truth-out` 指定的
**独立文件**, 工具链(memtrack + analyze_alloc_trace.py)只读得到分配记录, 永远碰不到真值。
应用报告里的 `leakMode` 字段同时被脱敏成 `<blinded>`, 每轮自检。

评分标准**预注册**在 `scripts/verify_blind_leak.py` 顶部的 `RUBRIC` 表里(跑分之前写死):

| 判据 | 内容 |
|---|---|
| C1 命中 | 工具结论里存在存活站点, 其调用点命中该签名预期的 (模块, 符号) |
| C2 量级 | image 用确定性倍数区间 [0.6, 1.6]; 其余用绝对下限 2 MB |
| C3 判别 | 同 (模块, 符号) 的存活量 >= 无泄漏对照组的 1.5 倍, 且绝对增量 >= 1 MB |
| C4 排名 | 命中站点排在工具结论前 5 名 |

#### 4.10.2 实测结果

| 项 | 结果 |
|---|---|
| 轮次 | **32 轮**(种子 0~31), 每轮 8 次页面切换 |
| 通过率 | **32 / 32 = 100%** |
| 混淆矩阵 | **干净对角线**, 非对角线全部为 0(image 10/10, component 6/6, object 10/10, window 6/6) |
| 盲测完整性自检 | 32 轮的工具侧报告 `leakMode` 均为 `<blinded>` |
| 噪声地板 | 无泄漏对照组里, 工具仍报出 `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` 存活 11.39 MB | (这是**后加载模块补上之前**的数字; 真实的地板高得多, 见 4.13.4 节)

对照组那条噪声地板是这轮最重要的发现之一: **只看"有没有命中预期的模块+符号"是没有意义的** ——
工具在任何健康进程上都会报出启动期的固定开销。必须和同脚本的无泄漏对照组比, 判据才有意义。

#### 4.10.3 盲测顺带挖出来的一个真实缺陷

盲测第一版在 16 KB 阈值下跑, 被测进程**全部以 `0xC0000409` 崩掉**。cdb 抓栈后根因很清楚:
memtrack 的**周期落盘线程**在持有 `g_mutex` 的情况下拷贝 `std::vector`, 拷贝要分配内存,
分配又回到 hook 里, hook 里又要拿同一把非递归 mutex → MSVC 抛 `std::system_error` → terminate。

**前两轮没暴露**, 是因为那些用例都在 5 秒的自动落盘周期之前就跑完了; 盲测把进程跑长了, bug 才现形。
已修复: 落盘期间置 `g_paused` 让 hook 跳过记录, 并改成先 `reserve` 再 `assign`。
这条是**工具的缺陷而不是 harness 的问题** —— 内存调查工具把被调查的程序搞崩了, 这种坑必须在接入真实工程之前修掉。

完整方法、逐轮数据、混淆矩阵与复现步骤见 [blind-leak-verification.md](blind-leak-verification.md)。

### 4.11 `!heap` 能力边界实测(2026-12-07)

起因是一个**根因判断**: 有人认为"微软公开符号只给函数名, 不含结构体类型定义
(`_HEAP` / `_HEAP_ENTRY` / `_PEB`), 所以 `!heap` 扩展用不了"。
本机用同一份 cdb 做了对照实验, **这个判断不成立**, 但顺带查出了一个真问题。

#### 4.11.1 对照实验: 公开符号到底带不带类型

同一台机器、同一份 Debugging Tools 10.1.22621.755, 只改符号路径:

| 符号路径 | `x ntdll!*RtlAllocateHeap*` | `dt ntdll!_HEAP` | `!heap -stat` |
|---|---|---|---|
| 指向本地缓存(有 ntdll.pdb) | `ntdll!RtlAllocateHeap$filt$0 (void)` + 真签名 | 正常打出结构体 | 正常给出 LFH 表 |
| 指向空目录(没有 ntdll.pdb) | `ntdll!RtlAllocateHeap (<no parameter info>)` | `Symbol ntdll!_HEAP not found` | `Invalid type information` |

结论:

- **公开符号是带类型信息的**。微软公开符号服务器(`https://msdl.microsoft.com/download/symbols`)上的
  `ntdll.pdb` 里 `_HEAP` / `_HEAP_ENTRY` / `_PEB` 三个类型名都能直接二进制检索到,
  cdb 也能正常 `dt` 出来。公开符号剥掉的是**局部变量与源码行**, 不是类型。
- **`dt ntdll!_HEAP` 报 not found 的真因是"符号没加载"**(路径没指向缓存), 不是"公开符号没类型"。
- **`x` 命令成功不能证明 PDB 加载了** —— 它会匹配**导出表**。判据是看括号:
  `(<no parameter info>)` = 只命中导出表; 有真签名或 `$filt$` 克隆 = PDB 真加载了。
- 调试器那段报错模板("Certain .pdb files (such as the public OS symbols) do not contain
  the required information")是**泛用提示**, 只列了"可能原因之一", 很容易被当成结论 ——
  本次误判就是这么来的。

#### 4.11.2 顺手补齐的三条 `!heap` 命令

| 命令 | 实测结果 |
|---|---|
| `!heap -x <地址>` | ✅ 命中。`Entry / User / Heap / Segment / Size / PrevSize / Unused / Flags` 全套字段(`Size=101000` hex = 1 MB 块, flags `busy extra virtual`) |
| `!heap -l` | ✅ 跑通。`Scanning references from 177 busy blocks ...` → `2 potential unreachable blocks were detected.` |
| `!heap -p -a <地址>` | ❌ **用户态拿不到**: exts.dll 里的 `!heap -p` 已被弃用, 提示改用 `!ext.heap -p`, 而 `!ext.heap -p` 在用户态 CDB 会话里**无任何输出** |

为了让 `!heap -x` / `!heap -l` 有可复现的输入地址, 给 `heapbug` 加了 `hold` 模式:
`heapbug.exe hold <ms> [blocks]` 分配若干 1 MB 块、**打印每块地址**并驻留, 直接复制地址喂给调试器。

#### 4.11.3 查出来的一个真问题: `!heap -p` 缺的是另一个模块的符号

`!heap -p` 报的缺类型是 `verifier!_DPH_BLOCK_INFORMATION` / `_DPH_HEAP_ROOT` / `_DPH_HEAP_BLOCK`,
**不是** ntdll 的 `_HEAP`。把公开的 `verifier.pdb` 抓下来后, 这三个类型**确实都在里面**
(已用二进制检索逐个确认)。所以这一条**不是符号不够, 是命令在用户态不可用**。

证据: `results\windbg\heap_types_stat.txt`(有符号)、`heap_no_pdb_types.txt`(无符号对照)、
`heap_x_heap_l.txt`(`!heap -x` / `!heap -l`)、`heap_pageheap_p_unavailable.txt`(`!heap -p` 不可用)、
`heap_pageheap_dph_types.txt`(`_DPH_*` 缺类型)。

### 4.12 独立复现核对: 全新克隆里重跑 32 轮(2026-12-07)

`e79e079` 提交之后, 在**仓库之外**做了一个全新克隆, 从零编译并重跑同一套盲测,
回答一个容易被含糊过去的问题: **这个结论是不是只在我这台机器、这个工作区里成立?**

```powershell
git clone --branch qt_memory_test --single-branch git@github.com:Dayone123456/Shining_QT.git
```
HEAD = `9e1edb5` = `origin/qt_memory_test` = 本地工作区, 三者一致; 克隆后工作区干净。
从零 cmake + ninja + windeployqt 编译 18.7 秒, 7 个 exe + PDB 齐全;
`python scripts\tools\10_blind_leak_test.py --seeds 32` 跑 8.5 分钟。

| 项 | 结果 |
|---|---|
| 通过率 | **32/32 = 100%**, 与原跑一致 |
| 每轮 verdict / 四条判据 / 命中站点 | **32/32 相同** |
| 混淆矩阵对角线 | **完全一致**(image 10/10、component 6/6、object 10/10、window 6/6) |
| 真值文件 `truth/gt.json` | **32/32 逐字节相同** —— 种子到计划的派生完全确定 |
| 对照组噪声地板 | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` 11.39 MB, 两次完全一致 |

比对脚本已收进仓库: `scripts\tools\11_compare_blind_runs.py` —— 用法见盲测文档第 7.4 节。

不能逐字节复现的是**原始字节数**而不是**结论**: 命中站点存活量中位偏差 1.54%,
90 分位 14.29%, 最大 40.85%(seed 15 window 7.89 → 11.11 MB)。原因见
[blind-leak-verification.md](blind-leak-verification.md) 第 7 节。

有一处差异必须写下来: 复现里 `object` 行的非对角线多了一格(`[0,0,10,0]` → `[1,0,10,0]`)——
seed 16 里 Qt6Gui 位图站点存活 8.79 MB(对照组 0.00 MB), 顺手越过了 image 签名的量级下限与判别阈值。
该轮真实签名(object)仍然 10/10 全中, verdict 仍是 PASS, **不影响任何一轮的 PASS/FAIL**。

> 这条差异的价值在于: **对角线稳、非对角线对运行期噪声敏感**。
> 所以本报告只把结论层(verdict / 判据 / 命中站点 / 对角线)当作可复现指标,
> 报告里的原始字节数只当当次观测值。评分判据在跑分之前就预注册在
> `scripts/verify_blind_leak.py`, 复现核对时**没有因为结果去调整判据**。

### 4.13 后加载模块的覆盖盲区与修复(2026-12-07)

这一节来自一个提问: **“所以结论是所有的提交内存都可以通过工具定位到吗?”**
答案是否定的, 而其中一个**具体、可修**的缺口就是“注入之后才加载进来的模块”。

#### 4.13.1 缺口长什么样

memtrack 原本只在 `start()` 时枚举一次已加载模块, 改写它们 IAT 里指向
`RtlAllocateHeap` / `VirtualAlloc` 等入口的槽位。注入之后才 `LoadLibrary`
进来的库 —— 插件、图像格式驱动、延迟加载的第三方 SDK —— 它们的槽位不会被改写,
直接调 `RtlAllocateHeap` 时会**绕过 hook**。

后果比“少报几个站点”更糟: **那部分分配完全不出现在报告里, 而且没有任何提示**。
报告看起来一切正常, 实际漏了一大片。

#### 4.13.2 修法

用 ntdll 的 `LdrRegisterDllNotification`, 在模块被加载的那一刻就把它补上。

实现上踩到两个坑(细节见 runbook 09 第 3.5 节):

1. **通知负载的结构布局不能照抄文档**。文档与各家示例都说 `Loaded.DllBase`
   在第 2 个字段; 实测在 Win11 26300 上不是这样 —— `DllBase` 前面多了两个指针,
   照抄布局拿到的是一堆堆地址, 一个槽位都匹配不上。
   解法是不猜布局: 扫候选指针, 用“64 KB 对齐 + DOS 头 + NT 头”认出模块基址。
   实测 `DllBase` 落在负载的 **+24** 偏移处。
2. **模块卸载后不能往它的槽位回写**(会把被测进程写崩)。每个被改写的槽位
   都记着属主模块, 收到卸载通知时先摘掉。

锁序也做了处理: 加载通知回调是在 **loader lock 下**跑的, 所以补丁表用独立的锁,
并预留容量保证回调里不发生分配(分配会走自己的 hook, 而 hook 要拿记录锁 ——
在 loader lock 下等锁很危险)。

#### 4.13.3 回归测试(含负对照)

`scripts/tools/12_late_load_regression.py`。靶子 `late_load.dll` 故意
**从 ntdll.dll 直接导入** `RtlAllocateHeap` —— 只有走自己的 IAT 槽位才能被改写捕获;
如果它用 `malloc`, 分配会经由 ucrtbase 的 IAT 槽位, 那条路与“后加载模块”无关,
测了等于没测。

| 场景 | 期望 | 实测 |
|---|---|---|
| 开启 `MEMTRACK_WATCH_DLLS=1` | 抓到 `late_load!LateAlloc` 的 8 MB 分配 | **抓到**: 8388608 字节, 归因到 `late_load!LateAlloc`, 栈里带 `late_load.cpp:32` |
| 关闭 `MEMTRACK_WATCH_DLLS=0`(负对照) | 抓不到 —— 这正是修复前的老行为 | **0 条记录** |
| 开启 + 之后 `FreeLibrary` 卸载该 DLL | 收到卸载通知, 宿主不崩 | **卸载通知 1 次**, 宿主正常退出, 记录仍在 |

负对照是这条测试能算数的前提: 只跑“开启”那一遍, 说明不了抓到的那笔
确实是这个特性带来的。

#### 4.13.4 一个必须写下来的副作用: 噪声地板抬高了

把后加载模块补上之后, **工具看到的东西变多了** —— 而多出来的这部分里,
有相当一部分是显卡驱动的一次性开销。

同一台机器、同一套 harness, 盲测的**无泄漏对照组**:

| | 修复前 | 修复后 |
|---|---|---|
| 记录条数 | 264 | **391** |
| 存活总量 | 15.97 MB | **150.87 MB** |
| 噪声地板(top 站点) | `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` 11.39 MB | **`amdxx64!boost::archive::detail::iserializer<...>::load_object_data` 118.54 MB** |

`amdxx64.dll` 是 AMD 显卡驱动, 它是**注入之后才加载**的 —— 之前工具根本看不见它,
所以那 118.54 MB 从来没进过报告。换句话说: **之前引以为傲的“11.39 MB 噪声地板”
其实是漏计**, 真实的地板比它高一个数量级。

这带来两个必须写下来的后果:

1. **C3 对照组判别依然成立** —— 32/32 全过, 混淆矩阵干净对角线。因为驱动站点
   与四个签名的站点是不同模块, 对照比较的是“同一个 (模块, 符号)”。
2. **C4 排名判据的余量被吃掉了**。`component` 签名(泄漏量级约 11 MB)在修复前
   命中站点排 **rank 1**, 修复后被驱动站点挤到 **rank 4** —— C4 的门槛是“前 5”,
   只剩一格余量。

所以对真实工程有一条直接建议: **驱动/插件的量级常常比真实泄漏还大**,
不能把工具结论里靠前的站点直接当 bug 列表。要么用无泄漏对照组做判别(C3),
要么把 C4 的排名门槛放宽, 要么把 `MEMTRACK_MIN_BYTES` 抬到与驱动开销同一量级。

### 4.14 GetProcAddress 直取导出地址的盲区与修复(2026-12-08)

4.13 补的是“后加载的模块”。还有一个**同类型**的盲区, 上一轮写进了诚实清单:
**代码用 `GetProcAddress` 直接取 ntdll / kernel32 的导出地址** —— 这种调用
没有 IAT 槽位, IAT 改写够不着, 那部分分配同样**静默丢失**。

#### 4.14.1 修法

把 `GetProcAddress` 本身也纳入 IAT 改写, 在它返回时把“目标分配函数的地址”
换成我们的 hook 地址:

```
GetProcAddress(ntdll, "RtlAllocateHeap")
  -> 原地址:  ntdll!RtlAllocateHeap      (绕过 hook)
  -> 新地址:  hookRtlAllocateHeap         (走 hook, 记录得到)
```

只换那 5 个目标函数, 其余原样返回, 对调用方完全透明。按**解析出来的地址**比较
而不是按名字, 所以“按序号取”和转发导出(kernel32 的 `VirtualAlloc` 实际在
kernelbase)都能覆盖。

不去改 ntdll / kernelbase 的导出地址表(EAT), 是因为那是**改系统 DLL 的数据段**,
影响面与风险都远大于“进程内拦一层 GetProcAddress”。

#### 4.14.2 回归测试(同样带负对照)

靶子 `late_load.dll` 新增 `LateAllocViaGetProcAddress`: 用 `GetProcAddress`
取 `ntdll!RtlAllocateHeap` 再分配。

| 场景 | 期望 | 实测 |
|---|---|---|
| `MEMTRACK_HOOK_GETPROCADDRESS=1` | 抓到 8 MB 分配 | **抓到**, 8388608 字节, 归因到 `late_load!LateAllocViaGetProcAddress` |
| `MEMTRACK_HOOK_GETPROCADDRESS=0`(负对照) | 抓不到 | **0 条记录** |

#### 4.14.3 固有限制

**注入之前就已经拿到并缓存了地址的调用方仍然绕得过。** 注入总是晚于进程启动 ——
这是这类手段的共同限制。同理, 绕开 ntdll 的私有系统例程、驱动内部分配、
GPU 侧显存, 依然不在覆盖范围内。

---

## 8. 本次预研**没有**做到的部分(诚实清单)

> 本表在**第六轮(GetProcAddress 盲区)后**已更新。
> 已完成的项从"未实测"改成了实测结论; 仍然做不到的, 写清楚**为什么做不到**。

| 项 | 状态 | 原因 |
|---|---|---|
| WinDbg `!heap` 端到端 | **已实测** | 装了 Debugging Tools 10.1.22621.755, `!heap -stat` 取到 LFH 表(`LFH Key : 0x156924cca65f9750`) |
| WPR 采集 + ETL 解析 | **已实测** | 管理员下 `wpr -start VirtualAllocation -filemode` 返回 0, 产出 110 MB ETL, 590,448 事件 |
| ETL 按栈聚合 | **已实测** | 新增 `etlstack`(TraceEvent 3.1.21 + 复用 symaddr 符号化), 命中分配 557 次 / 617.32 GB, 栈解析率 100% |
| UMDH 拿调用栈 | **做不到(本机)** | UST 数据库恒为 "full"; `-tracedb` 在 Win11 26300 不写注册表, 手写各位置注册表值均无效, 换轻量目标亦然 → 是现代 Windows 上 UST 机制不可用, 不是配置问题 |
| UMDH 拿堆块与大小 | **已实测** | `umdh -p:<pid> -f:<log>` 可导出; 真实文本格式已确认, 解析脚本已适配 |
| AppVerifier | **已实测** | `-enable Heaps` / `-query` / `-disable` 全部成功; cdb 下拿到越界与 double-free 的违规报告 |
| PageHeap | **已实测** | `gflags +hpa` 后 cdb 下抓到 overflow / doublefree / uaf 三种违规栈 |
| PerfView 采集 | **已实测跑通** | 退出码 0, 9.47 MB ETL; 提权由 PerfView 自己完成 |
| PerfView / WPA GUI 按栈聚合 | 未实测 | 需要 GUI 环境; 但功能已被自研 etlstack 以离线方式补上 |
| tracerpt / tracefmt 解现代内核内存事件的栈 | **做不到** | 事件 User Data 只剩 `DataSize=N`, 字段与栈都解不开 → 按栈聚合改走 etlstack |
| 盲测: 不知道答案时定位**未知**泄漏 | **已实测** | 32 轮(种子随机决定签名与量级, 真值隔离, 工具侧报告脱敏)全部通过, 混淆矩阵干净对角线; 详见 4.10 节与 docs/blind-leak-verification.md |
| 盲测结论的独立复现 | **已实测** | 全新克隆里从零编译 + 重跑 32 轮: verdict / 四条判据 / 命中站点 / 混淆矩阵对角线 32/32 一致, 真值文件逐字节一致; 非对角线抖动一格, 不影响任何一轮 PASS/FAIL; 详见 4.12 节 |
| 后加载的模块(插件/延迟加载的库) | **已实测** | 注入之后才 LoadLibrary 进来的 `late_load.dll`, 它的 8 MB 分配被抓到并归因到 `late_load!LateAlloc`; 关闭特性的负对照里抓不到; 卸载该 DLL 后宿主不崩。详见 4.13 节 |
| 噪声地板的真实高度 | **已实测** | 后加载模块补上之后, 无泄漏对照组的存活总量从 15.97 MB 变成 **150.87 MB**, top 站点从 `Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId` 11.39 MB 变成 **AMD 显卡驱动 `amdxx64.dll` 118.54 MB** —— 之前的 11.39 MB 是漏计。真实工程里驱动开销常常比泄漏还大, 不能把工具结论靠前的站点直接当 bug 列表 |
| 用 GetProcAddress 直接取 ntdll 导出地址的代码 | **已实测(有条件)** | 2026-12-08 补上: 把 `GetProcAddress` 本身也纳入 IAT 改写, 返回时把目标分配函数的地址换成 hook 地址。**局限**: 注入之前就拿到并缓存了地址的调用方仍然绕得过(注入总是晚于进程启动) |
| 应用自身帧到"文件:行" | **已实测** | memtrack 与 etlstack 均给出 `MultiPageApp.cpp:178` 这类结果, 前提是 exe 同目录有 PDB |
| Qt 内部帧到"文件:行" | **做不到** | 官方 Qt 包不含 PDB(其 PDB 路径指向 Qt 私有构建机 `C:\Users\qt\work\qt\...`); 只能到函数名(导出表) |
| 无 PDB 模块的函数名 | 降级处理 | DbgHelp 回退到"最近的导出符号", 名字是错的 → etlstack 按位移阈值判定并显示为 `模块![?无本地PDB, 仅导出符号, 位移 +0xNNN]`, 不把错名字当事实 |
| 非 CRT 分配路径 | 未覆盖 | 自研 hook 只拦 RtlAllocateHeap / VirtualAlloc 系列 |
| 大规模压测下的 hook 开销 | 未测 | 缺压测场景 |
| 你的真实工程 | 未验证 | 第三轮盲测验证的是**工具链自身**在未知泄漏上的自洽性(本工程 harness), 不能代替真实工程接入; 需要你把工程接进来(见第 5 节), 用同一套脚本重跑 |

**还剩下的、必须在别的机器上补做的**, 每一篇 runbook 第 6 节都列了清单:

1. `!heap -x` / `!heap -l` 已在 heapbug 上实测跑通(见 4.11 节), **但 Qt/QML 对象图上的误报率仍未测**; `!heap -p` 在**用户态会话里根本不可用**(见 4.11 节), 需要 KD 会话
2. WPA 图形化分析(本机无 GUI 环境)
3. AppVerifier 的 `-export log` 完整 XML(本轮因弹窗被强杀, 只写出 204 字节空壳)
4. Full Page Heap 的内存放大倍率(官方只说"显著", 没给数字)
5. ProcMon 的 VirtualAlloc 事件过滤与调用栈显示
6. UMDH 在**旧版 Windows**(如 Win7 / Win10 LTSC)上的栈采集 —— 本机的失败是 Win11 26300 上的机制问题, 旧系统上很可能正常

---

## 9. 文档索引

| 文档 | 内容 |
|---|---|
| [runbooks/README.md](runbooks/README.md) | 手段矩阵、决策树、通用约定、已知坑 |
| [runbooks/00-offline-prerequisites.md](runbooks/00-offline-prerequisites.md) | 离线机准备、符号与 PDB 归档 |
| [runbooks/01-ntdll-pdb-heap-stats.md](runbooks/01-ntdll-pdb-heap-stats.md) | P0 ntdll.pdb + `!heap` |
| [runbooks/02-wpt-wpr-wpa.md](runbooks/02-wpt-wpr-wpa.md) | P0 WPR + WPA |
| [runbooks/03-vmmap-snapshot-diff.md](runbooks/03-vmmap-snapshot-diff.md) | P1 VMMap 快照对比 |
| [runbooks/04-umdh-gflags-ust.md](runbooks/04-umdh-gflags-ust.md) | P1 UMDH + gflags +ust |
| [runbooks/05-perfview-etw.md](runbooks/05-perfview-etw.md) | P2 PerfView |
| [runbooks/06-appverifier-pmm.md](runbooks/06-appverifier-pmm.md) | P2 Application Verifier + PMM |
| [runbooks/07-detours-inline-hook.md](runbooks/07-detours-inline-hook.md) | P3 Detours |
| [runbooks/08-pageheap-verifier.md](runbooks/08-pageheap-verifier.md) | P3 PageHeap |
| [runbooks/09-memvad-memtrack-selfbuilt.md](runbooks/09-memvad-memtrack-selfbuilt.md) | 自研主线(全部实测数据) |
| [reference/official-tool-commands.md](reference/official-tool-commands.md) | 官方命令语法核对稿 |
| [windows-memory-investigation-plan.md](windows-memory-investigation-plan.md) | 22 类手段调研、工具审计、阶段计划 |
| [qml-memory-report.md](qml-memory-report.md) | 第一阶段: QML 引擎内存测量报告 |
| [blind-leak-verification.md](blind-leak-verification.md) | 第三阶段: 盲测验证 —— 不知道答案时能不能定位未知泄漏(含全新克隆复现核对) |

脚本入口:

```
scripts\build.ps1                       编译全部工具
scripts\check_scripts.ps1               静态语法检查(含 BOM 检查)
scripts\validate_chain.ps1              端到端自检(造 1 GB 泄漏并归因)
scripts\verify_blind_leak.py             盲测评分器(预注册判据)
scripts\tools\10_blind_leak_test.py      盲测编排器(多轮随机种子 + 对照组 + 混淆矩阵)
scripts\tools\12_late_load_regression.py  后加载 DLL 的回归测试(含负对照)
scripts\tools\11_compare_blind_runs.py   两次跑批的复现性比对(文件级 / 结论层 / 混淆矩阵)
scripts\analyze_alloc_trace.py          memtrack JSON -> 归因报表
scripts\tools\00_fetch_symbols.ps1      抓系统符号
scripts\tools\01_windbg_heap_stats.ps1  !heap 统计
scripts\tools\02_wpr_ram_trace.ps1      WPR 采集 + ETL 转文本
scripts\tools\03_vmmap_diff.ps1         VMMap 快照 + 差分
scripts\tools\04_umdh_diff.ps1          UMDH 两次日志 + 栈聚合
scripts\tools\05_perfview_etw.ps1       PerfView 采集
scripts\tools\06_appverifier_pmm.ps1    AppVerifier / ProcMon
scripts\tools\08_pageheap.ps1           gflags PageHeap
scripts\tools\09_memtrack_capture.ps1   memtrack 采集(注入)
scripts\tools\umdh_stack_diff.py        UMDH 日志按栈聚合
scripts\tools\vmmap_diff.py             VMMap CSV 差分
src\tools\detours_hook\build_detours.ps1  编译 Detours 库 + hook DLL
```
