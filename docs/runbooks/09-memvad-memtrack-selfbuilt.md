# 09. 自研主线: memvad + memtrack  (主线, 零依赖, 离线可跑)

> 这是整个工程里**唯一一套完全自研、零第三方依赖、不需要管理员**的工具链。
> 官方工具都要装、要提权, 这一套把"联网一次都不需要"变成可能。
> 它也是其它所有手段的**标尺**: 官方工具的结论要能和它对上。

## 1. 两个工具的分工

| 工具 | 视角 | 回答什么 |
|---|---|---|
| **memvad** | 地址视角 | 内存长在哪个地址区间? 属于什么类别? 涨了多少? |
| **memtrack** | 调用栈视角 | 这块内存是谁分配的? |

两者交叉验证: memvad 说"Private RW 提交 +658 MB", memtrack 说"存活 1.00 GB 来自
`Qt6Gui!QImageData::create`" —— 两个数字能对上, 结论才可信。

## 2. memvad: VAD 快照 / 差分 / 守望

### 2.1 用法

```
memvad [--pid <PID> | --name <exe.exe> | --self] [选项]
memvad --diff <A.json> <B.json>

目标:
  --pid <PID>        附加到指定进程 (同用户即可, 不需要管理员)
  --name <exe.exe>   按可执行文件名查找进程
  --self             快照自己 (默认)

输出:
  --json <file>      写出 JSON 快照
  --text <file>      写出文本报告
  --top <N>          文本报告里列出前 N 大区域 (默认 20)
  --include-free     连 MEM_FREE 区域一起统计

守望:
  --watch <N>            连续采 N 次快照
  --interval-ms <ms>     采样间隔 (默认 1000)
  --stop-on-growth <MB>  提交量较基线增长超过该值就停止并落盘

差分:
  --diff <A.json> <B.json>   比较两份快照
```

### 2.2 常用命令

```powershell
# 附加到目标进程, 存 JSON + 文本
.\build\bin\memvad.exe --pid 12345 --json s1.json --text s1.txt --top 30

# 按名字找
.\build\bin\memvad.exe --name multipage_harness.exe --json s2.json

# 守望 11 次, 每秒一次, 涨过 100 MB 就停
.\build\bin\memvad.exe --pid 12345 --watch 11 --interval-ms 1000 --stop-on-growth 100 --json snap.json

# 差分
.\build\bin\memvad.exe --diff results\chain\vad_image_00.json results\chain\vad_image_10.json
```

### 2.3 分类口径

| 类别 | 含义 |
|---|---|
| **Image** | 加载的模块(代码/只读数据) |
| **Mapped File** | 内存映射的文件 |
| **Shared** | 可共享的私有提交 |
| **Private RW / RX / RWX / RO** | 私有提交, 按保护属性细分 |
| **Thread Stack** | 线程栈 |
| (可选) MEM_FREE | 未提交的地址空间 |

统计项: 总提交 / 已提交 / 私有 / 保留 / 工作集 / 驻留页数 / 区域数。

### 2.4 两个本工程踩过的 API 细节

1. **`QueryWorkingSet`**: 现代 SDK 的 `PSAPI_WORKING_SET_BLOCK` 里
   `VirtualPage` 是**页框号**(地址右移 12 位), 每个条目 = 1 个驻留页。
   缓冲区不足时它**只返回 ERROR_BAD_LENGTH, 不告诉你需要多大** → 必须按 4 倍递增重试。
2. **驻留页统计与提交量不是一回事**: 提交量(Committed)含未驻留的页,
   工作集(Working Set)才是真正占着物理内存的。排查"内存涨"要先确认涨的是哪一个。

### 2.5 输出判读

差分输出里最重要的是三行:

```
---- 总量变化 ----
提交量  118.78 MB  ->  1.14 GB   (+1.02 GB)
私有    107.39 MB  ->  1.08 GB
---- 分类变化 ----
Private RW   +658.19 MB
```

- 分类变化里 **Private RW** 涨得最多 → 是堆/私有提交, 交给 memtrack
- **Mapped File** 涨 → 是映射的文件, 看 Details 列的文件名
- **Image** 涨 → 加载了模块, 不是泄漏

## 3. memtrack: 分配点归因

### 3.1 两种接入方式

| 方式 | 目标程序要不要改 | 适用场景 |
|---|---|---|
| **静态链接** | 要(链接 MemTrack.lib, 启动时调 memtrack::start) | 自己的工程, 能改构建 |
| **注入** | **不用** | 真实项目、别人的 exe |

### 3.2 注入方式(推荐, 目标程序零改动)

```powershell
# 一条命令: 启动目标 -> 注入 -> 采集 -> 落盘
powershell -ExecutionPolicy Bypass -File scripts\tools\09_memtrack_capture.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20

# 附加到已经在跑的进程
powershell -ExecutionPolicy Bypass -File scripts\tools\09_memtrack_capture.ps1 -TargetPid 12345 -DurationSec 20
```

底层两步(手工):

```powershell
.\build\bin\memtrack_inject.exe 12345 .\build\bin\MemTrack.dll
# ... 让程序跑一会儿 ...
.\build\bin\memtrack_inject.exe 12345 --stop
```

产物: `memtrack-<pid>.json`(完整) + `memtrack-<pid>.json.txt`(摘要)。

### 3.3 归因分析

```powershell
python scripts\analyze_alloc_trace.py results\chain\memtrack_image.json --vad results\chain\vad_image_04.json --md results\chain\attribution_image.md
```

报表里最关键的三列: **分配总量 / 存活量 / 次数**, 以及"疑似泄漏"标记。

### 3.4 环境变量

| 变量 | 作用 |
|---|---|
| `MEMTRACK_OUT` | 报告输出路径 |
| `MEMTRACK_MIN_BYTES` | 记录阈值(默认 1048576, 即只记 1 MB 以上的) |
| `MEMTRACK_STACK_DEPTH` | 栈帧数(默认 24) |
| `MEMTRACK_SYMBOL_PATH` | 符号搜索路径 |
| `MEMTRACK_FLUSH_SEC` | 定时落盘间隔秒数 |
| `MEMTRACK_VERBOSE` | 详细日志 |
| `MEMTRACK_NO_HOOK` / `MEMTRACK_HOOK_HEAP` / `MEMTRACK_HOOK_VIRTUAL` | 开关各类 hook |

> **调阈值很重要**: 默认只记 1 MB 以上的分配, 正好过滤掉 Qt 内部的小对象,
> 让"大块"显形。本工程实测把阈值调到 1 TB 可以看全部分配(很慢, 但能验证 hook 覆盖面)。

## 4. 本工程的实测结果(这是这一招的价值所在)

```
leak-mode = image, 16 步

提交量        118.78 MB  ->  1.14 GB
memvad 差分   Private RW 提交 +658.19 MB, 新增 10 个 64 MB 区域
memtrack      32 条记录, 总分配 1.25 GB, 存活 1.00 GB
              Qt6Gui!QImageData::create  存活 1.00 GB / 16 次 x 64 MB
              Qt6Core!QArrayData::allocate1  256 MB (已释放)
              Qt6Qml!QQmlJS::Parser::reparseAsQualifiedId  10 MB
```

**这条链路把用户描述的"约 1 GB 定位不到"完整闭环了**:
- 涨在哪: Private RW, 10 个 64 MB 区域
- 谁分配的: `Qt6Gui!QImageData::create`, 每次 64 MB, 一次都没释放

### 4.1 注入路径也实测通过

把 `MemTrack.dll` 注入到运行中的 harness:

```
LoadLibraryW returned 0x6F4F0000
Injected into PID 28304 and started recording.
Finish with:  memtrack_inject 28304 --stop
```

归因结果一致: `Qt6Gui!QImageData::create` 218 MB 分配 / 192 MB 存活。

### 4.2 注入器的一个硬骨头: 找导出函数地址

目标进程里的 DLL 在本进程**根本没加载**, 所以不能用 `GetModuleHandle` 拿基址。
两条走不通的路:

1. `LoadLibraryExW(..., DONT_RESOLVE_DLL_REFERENCES | LOAD_LIBRARY_AS_DATAFILE)`
   + `GetProcAddress` —— **本机实测失败**, 映射都建不起来
2. 用 DLL 名去枚举目标模块 —— **不可靠**, 因为 API set 转发会让 DLL 名对不上

**最终方案**: 直接解析 PE 文件的 `IMAGE_DIRECTORY_ENTRY_EXPORT`, 自己算函数 RVA,
再加到目标进程里的模块基址上。实现要点:

- PE 里的 `DataDirectory.VirtualAddress` 和导出表里的地址**全是 RVA, 不是文件偏移**,
  必须经节表换算(`VirtualAddress` + `PointerToRawData`)
- 用 `IMAGE_SECTION_HEADER` 的 `VirtualAddress`/`VirtualSize` 判断 RVA 落在哪个节
- 再加上 `IMAGE_EXPORT_DIRECTORY` 的 `AddressOfNames`/`AddressOfNameOrdinals`/
  `AddressOfFunctions` 三张表, 按序号索引取到函数 RVA
- 注意**转发导出**(函数 RVA 落在导出目录区间内)不能直接用

## 5. 局限与坑(全部是本工程实际踩过的)

| 坑 | 现象 | 正确做法 |
|---|---|---|
| **hook 里用 thread_local / __declspec(thread)** | 首次访问触发 TLS 分配 → 递归进 hook; 线程退出时 TLS 块已释放但 CRT 仍在 free → 访问违例 | 改用**线程 ID + 无锁槽位**(128 槽, InterlockedCompareExchange 占坑 + depth 计数) |
| **IAT 改写按 DLL 名匹配** | API set 转发导致 DLL 名不可靠, 匹配不到 | **按函数地址**匹配 |
| **hook 里做符号化 / CRT 分配** | 递归 + 进程堆锁 → 崩溃或死锁 | hook 路径零分配, 符号化挪到刷新线程(Detours 样例就是这么改的) |
| **`SYMBOL_INFO` 只声明结构体** | Name 只有 1 字节, `SymFromAddr` 越界写栈 → 0xC0000409 | 结构体与符号名缓冲区**连续分配** |
| **JSON 转义** | 生成的 JSON 解析失败 | 转义后要自己包引号, 调用点不能再加引号 |
| **归因点包含跟踪器自身帧** | 报表里出现 memtrack 自己的函数 | 用 `g_trackerLow/High` 地址区间跳过自身帧 |
| **符号化初始化失败** | SymInitialize 失败, 符号全空 | 符号搜索路径必须包含**主 exe 所在目录** |
| **Qt 目标用静态 CRT** | 随机崩溃 | 新增 C++ 目标用 `/MT`; **Qt 目标必须用默认动态 CRT(`/MD`)**, 混用会崩 |
| **Qt 运行库不在 exe 旁边 / PATH 里** | 进程以 `0xC0000135 STATUS_DLL_NOT_FOUND` **静默退出, 一行输出都没有** | 构建时用 `windeployqt` 把 Qt DLL + QML 模块部署到 `build\bin\`, 见 runbook 00 第 5.1 节 |
| **windeployqt 不带 `--qmldir`** | 只创建空的 `qml\` 目录, 运行时报 `module "QtQuick.Controls" is not installed` | 加 `--qmldir src\multipage\qml`, 因为 QML 是编译进 qrc 的, 默认扫不到 import |
| **PowerShell 读 UTF-8 文件用默认编码** | 中文全变乱码 | `Get-Content -Encoding UTF8`; Python 脚本里 `sys.stdout.reconfigure(encoding="utf-8")` |
| **落盘线程在持锁状态下拷贝 vector** | **被测进程直接 abort(0xC0000409)** —— 拷贝 `std::vector` 要分配内存, 重入 hook, 同一线程第二次 lock 同一个 `std::mutex`, MSVC 抛 `std::system_error` (resource deadlock), terminate | 落盘期间置一个 `g_paused` 原子标志让 hook 跳过记录; 并且先 `reserve` 再 `assign`, 保证持锁期间不发生重新分配。这条只有跑得够久才会暴露: 之前的用例都在 5 秒的自动落盘周期之前就结束了 |

## 6. 本次预研的验证结果

| 项 | 状态 | 说明 |
|---|---|---|
| memvad 快照/差分/守望 | **已实测** | 16 步守望, 提交量 118.78 MB → 1.14 GB, 分类差分 Private RW +658.19 MB |
| memvad 与 VMMap 口径一致性 | **已实测** | 同一次采集中两者分类数字吻合 |
| memtrack 静态链接路径 | **已实测** | 归因到 `Qt6Gui!QImageData::create`, 存活 1.00 GB / 16 次 x 64 MB |
| memtrack 注入路径 | **已实测** | 注入到运行中的 harness 成功, 归因结果一致(218 MB 分配 / 192 MB 存活) |
| 注入器导出 RVA 解析 | **已实测** | 手工解析 PE 导出目录后, LoadLibraryW 与 MemTrackStart 调用均成功 |
| 归因分析脚本 | **已实测** | `analyze_alloc_trace.py` 产出 md + json, 含覆盖率与疑似泄漏标记 |
| 归因点跳过自身帧 | **已实测** | 报表里没有 memtrack 内部帧 |
| **脱离 Qt PATH 独立运行** | **已实测** | 清空 PATH 里的 Qt 后跑 `validate_chain.ps1 -Mode image -Steps 16`, **退出码 0**, 归因结果与基线完全一致(`Qt6Gui!QImageData::create` 16 次 x 64 MB, 存活 1.00 GB) |
| **符号化到"文件:行"（应用自身帧）** | **已实测** | memtrack 的 `resolve()` 本身已调用 `SymFromAddr` + `SymGetLineFromAddr64`, 本轮**实测确认能输出 文件:行**: `--alloc-trace` 静态模式 + `--leak-mode image` 16 步 + `--alloc-min-bytes 1048576`, 产出 `results\memtrack_file_line\memtrack.json`, 5 个分配点, 栈里 memtrack 自己的帧带 `"file":"D:\\test\\Shining_QT\\src\\tools\\memtrack\\memtrack.cpp","line":269`(以及 297 / 346)。**前提是 exe 同目录有 PDB** —— 本工程 harness 一直带 `/Zi /DEBUG`, PDB 与 exe 同目录, 所以直接命中 |
| **符号化到"文件:行"（Qt 内部帧）** | **确认做不到** | `Qt6Gui!QImageData::create`(bytes 1,221,197,824 / liveBytes 1,073,741,824 / count 32)、`Qt6Core!QArrayData::allocate1`(bytes 268,435,456 / liveBytes 0 / count 16)只能到**函数名(导出表)** —— **Qt 官方包无 PDB**, 落不到文件:行。另有一条 `dbghelp!MakeSureDirectoryPathExists`(bytes 25,959,141 / liveBytes 0 / count 12), 属跟踪器自身开销 |
| **etlstack 的符号化经验（可复用）** | **已实测** | `etlstack` 复用本工程原生 `symaddr.exe` 做符号化(`src\tools\etlstack\SymbolService.cs`): TraceEvent 自带解析器依赖 DIA(`msdia140.dll`), 本机 DIA 未注册 COM → 所有帧只有模块名; C# 直接 P/Invoke DbgHelp 也失败(`SymFromAddr` / `SymGetModuleInfo64` 一律返回 **87 = ERROR_INVALID_PARAMETER**)。详见 05 篇第 6 节 |

| **盲测: 不知道答案时能不能定位未知泄漏** | **已实测** | `multipage_harness --leak-random <seed>` 让种子在进程内随机决定泄漏签名与量级, 真值写独立文件, 工具链看不到; 32 轮全部 PASS, 混淆矩阵为干净对角线。详见 `docs/blind-leak-verification.md` |

**还没做的**:
1. 覆盖**非 CRT 的分配路径**(自定义 operator new / 池分配 / DirectX 驱动内部分配)
2. **Qt 内部帧**落到**文件:行** —— 应用自身 PDB 这条**已实测可行**, 但 **Qt 官方包无 PDB**, 所以 `Qt6Gui` / `Qt6Core` 内部帧只能到函数名(导出表)。这是**边界, 不是待办**
3. 大规模压测下的 hook 开销测量

## 7. 离线复用清单

- [ ] `build\bin\memvad.exe` `build\bin\memtrack_inject.exe` `build\bin\MemTrack.dll` 就位
- [ ] `build\bin\pdbfetch.exe` `build\bin\symaddr.exe` 就位
- [ ] 目标程序与工具**同用户**(否则注入要管理员)
- [ ] 目标程序的 PDB 与 exe 同目录(想要"文件:行"就必须有)
- [ ] 符号缓存 `tools\symbols\` 就位
- [ ] 先跑一次 `scripts\validate_chain.ps1` 确认工具链本身是通的
- [ ] 用 `--stop-on-growth` 做守望, 不用手动掐时间
- [ ] 保留 jsonl/json 原文, 报表是派生产物
