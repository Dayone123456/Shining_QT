# 03. VMMap 快照对比  (P1)

> VMMap 是"官方版的 memvad": 按 VAD 把进程内存分桶, 看哪些区域长大了。
> 成本极低(一个免安装的单文件), 不需要管理员, 而且**可以完全无头跑**。

## 1. 这一招能回答什么问题

| 能回答 | 不能回答 |
|---|---|
| 这 1 GB 长在**哪个地址区间**、属于**哪种类型** | 这块内存**是谁分配的**(没有调用栈) |
| Image / Mapped File / Private Data / Heap / Stack 各自占多少 | 哪个函数在分配 |
| 两次快照之间**哪些区域新增了** | 页面级驻留细节(memvad 更细) |

VMMap 的分类口径与自研 memvad **完全一致**(同一套 VAD 语义), 所以两者可以逐项对账。
本工程实测过: VMMap 报 Heap 提交 181.59 MB / Private Data 42.81 MB,
自研 memvad 报 Private RW 提交 +658.19 MB(跨 16 次快照累计), 分类语义对得上。

## 2. 前置条件

- **工具**: Sysinternals 里的 VMMap, 免安装单文件
  `tools\thirdparty\sysinternals\vmmap.exe`
  (或直接下 `https://download.sysinternals.com/files/SysinternalsSuite.zip`)
- **权限**: 读**本用户**的进程**不需要管理员**(读别的用户才要)
- **首次运行**: 需要 `-accepteula` 接受许可协议, 否则只打印 EULA 文本
- **本机现状**: 已下载, `tools\thirdparty\sysinternals\vmmap.exe` 存在

## 3. 操作步骤

### 3.1 官方命令行(取自官方 Vmmap.chm / Command Line Options)

```
usage: vmmap [-64] [-p <pid or process name> [outputfile]] [-o inputfile]
```

| 参数 | 含义 |
|---|---|
| `-64` | 用 64 位版分析 32 位进程 |
| `-p <pid 或进程名>` | 目标进程。给名字时匹配**开头相同**的第一个进程 |
| outputfile | **给文件名就扫描完直接退出**(可以完全无头跑)。扩展名决定格式: 不带扩展名存成 .mmp(原生, 可回读做 Show Changes); .csv 存 CSV; 其它扩展名存 .txt |
| `-o inputfile` | 启动时打开指定的 .mmp |

> **本工程实测**: 早期以为 VMMap 没有无头模式, 实际上 `-p <pid> <out.csv>` 是可用的,
> 扫描完就退出, 输出 CSV。这是本工程脚本 `03_vmmap_diff.ps1` 的基础。

### 3.2 一条命令跑完整流程(推荐)

```powershell
powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -TargetPid 12345 -DurationSec 20
# 只做差分
powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -DiffOnly -SnapA results\vmmap\snapA_xxx.csv -SnapB results\vmmap\snapB_xxx.csv
```

脚本做四件事: 启动(或附加)目标 → 拍第一份 CSV → 等 N 秒 → 拍第二份 CSV →
用 `scripts/tools/vmmap_diff.py` 产出 Markdown 报表。

### 3.3 手工命令

```cmd
:: 第一份快照 (CSV 便于做文本差分)
vmmap.exe -accepteula -p 12345 D:\out\snapA.csv

:: ... 复现问题 ...

:: 第二份快照
vmmap.exe -accepteula -p 12345 D:\out\snapB.csv

:: 差分报表
python scripts\tools\vmmap_diff.py D:\out\snapA.csv D:\out\snapB.csv --md D:\out\diff.md
```

原生 .mmp 格式(可以回读进 VMMap 用 Options -> Show Changes 看两次快照的差异):

```cmd
vmmap.exe -accepteula -p 12345 D:\out\snapA.mmp
:: 之后双击或在 VMMap 里: vmmap.exe -o D:\out\snapA.mmp
:: 菜单 Options -> Show Changes
```

> 官方文档说明: **保存的 .mmp 里包含最近两次快照**, 所以回读后可以直接用 Show Changes
> 看差异(绿色 = 新增的区间, 红色 = 消失的区间)。

## 4. 输出判读

### 4.1 CSV 的结构(本工程实测)

CSV 分三段:

```
"Process:","multipage_harness.exe"
"PID:","49704"

"Type","Size","Committed","Private","Total WS","Private WS","Shareable WS","Shared WS","Locked WS","Blocks","Largest",
"Total","5,164,800","657,640","248,676",...
"Free","137,433,788,608",...
"Heap","210,560","185,952","185,888",...
"Image","248,128","246,624","9,892",...
"Mapped File","138,992","138,992",...
"Private Data","4,452,356","43,836","43,548",...
"Shareable","54,552","32,888",...
"Stack","46,080","9,348","9,348",...

"Address","Type","Size","Committed","Private","Total WS",...,"Protection","Details",
"0000000010000000","Image","4,728","4,728",...,"Read","D:\...\Resource.dll"
```

- **第 1 段**: 进程名与 PID
- **第 2 段**: 按类型汇总, **单位是 KB**(Total 5,164,800 KB ≈ 4.9 GB 保留空间)
- **第 3 段**: 按地址区间的明细, 最后一列是映射文件名

### 4.2 报表的四个部分

`scripts/tools/vmmap_diff.py` 产出:

1. **分类汇总对比** —— 各类型的 Committed/Private 的 A 与 B 与差值
2. **按 (类型/保护属性/映射文件) 聚合的增长** —— 这张表直接回答"什么涨了"
3. **B 快照里提交量最大的区域** —— Top N, 带地址/类型/保护属性/映射文件
4. **B 里新出现、A 里没有的地址区间** —— 直接的"新增块"清单

### 4.3 怎么读出结论

| 现象 | 结论 | 下一步 |
|---|---|---|
| 涨在 **Heap** | 堆分配 | 交给 UMDH / memtrack 看调用栈 |
| 涨在 **Private Data** 且保护属性 Read/Write | 大块 VirtualAlloc | 用 memvad 差分定位地址区间, 再用 symaddr 定位模块 |
| 涨在 **Mapped File** | 内存映射(大图/字体/shader) | 看 Details 列的文件名 |
| 涨在 **Image** | 加载了更多模块 | 不是泄漏 |
| 涨在 **Stack** | 线程栈 | 线程泄漏, 看线程数 |

## 5. 局限与坑

- **完全没有调用栈**, 只能告诉你"哪里"不能告诉你"谁"
- 单份 CSV 约 235 KB (本工程实测), 区域多时更大
- 附加到别的用户的进程需要管理员
- `-accepteula` 第一次必须加, 否则只打印许可文本就退出
- 进程正在剧烈变动时快照可能自相矛盾(同一区域在两次扫描里归属不同), 属正常

## 6. 本次预研的验证结果

| 项 | 状态 | 说明 |
|---|---|---|
| VMMap 命令行语法 | **已实测** | 从官方 Vmmap.chm 的 Command_Line_Options 页解包读取(用 hh.exe -decompile), 并实测 `vmmap.exe -accepteula -p <pid> out.csv` 可用 |
| CSV 格式 | **已实测** | 实测输出 235,986 字节 / 4,898 行, 结构如上, 单位 KB |
| 与自研 memvad 的口径一致性 | **已实测** | 同一次采集中 VMMap 的 Heap 提交 181.59 MB、Private Data 42.81 MB, 与 memvad 的 Private RW 分类一致 |
| 差分器 vmmap_diff.py | **已实测** | 对同一份 CSV 做 A/B 对比, 分类汇总表数字与原始 CSV 完全一致 |
| 用 .mmp 回读做 Show Changes | 未实测 | 官方文档有说明, 但本机走的是 CSV 路线 |
| 与官方 .mmp 格式的差异 | 未实测 | CSV 与 .mmp 内容等价, 但没验证过 .mmp 的回读 |

**还需在有权限的机器上验证**:
1. 用 `-p <pid> snap.mmp` 存原生格式并回读, 确认 Show Changes 的差异显示
2. 在 1 GB 级进程上跑, 看明细表会不会太大导致分析器卡顿

> **本轮(管理员权限下)未重跑 VMMap**, 以上结论沿用上一轮实测结果。

## 7. 离线复用清单

- [ ] `tools\thirdparty\sysinternals\vmmap.exe` 已就位(或在 PATH 里)
- [ ] 首次运行加 `-accepteula`
- [ ] 目标进程与工具**同用户**(否则要管理员)
- [ ] 采两次快照之间要有明确的"操作窗口"(切页/打开大图)
- [ ] 保留 CSV 原文, 报表是派生产物
