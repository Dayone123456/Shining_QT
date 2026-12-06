# 内存追踪 Runbook 索引

> 这套文档的目标: 让你在**离线电脑**上, 从"某进程提交内存涨了 1 GB 但定位不到"出发,
> 用一套互相印证的工具链把这 1 GB 指到具体的函数。

## 文档地图

| 文件 | 手段 | 优先级 | 回答什么 | 本机验证程度 |
|---|---|---|---|---|
| [00-offline-prerequisites.md](00-offline-prerequisites.md) | 离线准备 | — | 离线机要先准备什么 | ✅ 已实测 |
| [01-ntdll-pdb-heap-stats.md](01-ntdll-pdb-heap-stats.md) | ntdll.pdb + WinDbg !heap | P0 | 堆统计、地址→堆块、页堆块详情 | 📄 依据官方文档, 未实测(缺工具/权限) |
| [02-wpt-wpr-wpa.md](02-wpt-wpr-wpa.md) | WPR + WPA (VirtualAlloc 调用栈) | P0 | 谁在申请大块内存 | ✅ 部分实测(非管理员下被拒, 语法已核实) |
| [03-vmmap-snapshot-diff.md](03-vmmap-snapshot-diff.md) | VMMap 快照对比 | P1 | 哪些地址区域增长了 | ✅ 已实测跑通 |
| [04-umdh-gflags-ust.md](04-umdh-gflags-ust.md) | UMDH + gflags +ust | P1 | 堆分配的调用栈排名 | 📄 依据官方文档, 未实测 |
| [05-perfview-etw.md](05-perfview-etw.md) | PerfView | P2 | ETW 采集 + 符号化 + 调用栈 | 📄 依据官方源码, 未实测 |
| [06-appverifier-pmm.md](06-appverifier-pmm.md) | Application Verifier + PMM | P2 | 是不是"用错了"而非"用多了" | 📄 依据官方文档, 未实测 |
| [07-detours-inline-hook.md](07-detours-inline-hook.md) | Detours 进程内 hook | P3 | IAT hook 拦不到的内部调用 | ✅ 已实测跑通 |
| [08-pageheap-verifier.md](08-pageheap-verifier.md) | gflags PageHeap | P3 | 越界写(内存写坏了) | 📄 依据官方文档, 未实测 |
| [09-memvad-memtrack-selfbuilt.md](09-memvad-memtrack-selfbuilt.md) | **自研 memvad + memtrack** | **主线** | 地址分类 + 分配点归因 | ✅ 已实测跑通 |

命令语法的权威核对稿在 [../reference/official-tool-commands.md](../reference/official-tool-commands.md),
每一条官方命令都标了"本机实测 / 官方文档 / 需实测确认"。

## 手段分工

```text
                     ┌─────────────────────────────────────────┐
   "1 GB 去哪了" ───▶│  memvad  (地址视角)                     │
                     │  内存长在哪个地址区间? 属于什么类别?       │
                     │  Image / MappedFile / Shared /           │
                     │  Private RW|RX|RWX|RO / ThreadStack      │
                     └───────────────┬─────────────────────────┘
                                     │  拿到"涨了"的具体地址区间
                                     ▼
                     ┌─────────────────────────────────────────┐
                     │  memtrack (调用栈归因)                  │
                     │  这块内存是谁分配的?                     │
                     │  静态链接 or 注入到运行中的进程           │
                     └─────────────────────────────────────────┘

   官方工具是同一件事的另外几个视角, 用来交叉验证:
     WPR/WPA  →  ETW 视角的 VirtualAlloc 调用栈(内核级, 不用改代码)
     UMDH     →  堆分配栈的官方实现(比自研 hook 更完整, 但要管理员)
     VMMap    →  官方版的 memvad(可与自研结果逐项对账)
     WinDbg   →  地址级下钻(某个地址到底在不在堆上)
     Detours  →  进程内真拦截(IAT hook 拦不到的那些调用)
     PageHeap →  "写坏了"而不是"用多了"
```

## 从现象出发的决策树

| 你观察到的 | 先用哪一招 | 为什么 |
|---|---|---|
| 提交量涨, 但任务管理器里看不出是堆还是映射 | `memvad` 或 VMMap | 先把"地址"分桶, 确定类别 |
| 涨的是 **Private RW** 区域, 每块 64 MB 之类 | `memtrack` 静态/注入 | 大块堆分配, 调用栈直接能指到函数 |
| 涨的是 **Mapped File** | 看映射文件名 | 大概率是图片/字体/shader 资源 |
| 涨的是 **Image** | 不是泄漏 | 加载了更多模块 |
| 怀疑是 Qt 内部缓存但函数名停在 `Qt6Gui!` | 看 09 篇的"符号能力边界" | 官方 Qt 包没有 PDB, 只能到导出名 |
| 怀疑越界写 | PageHeap / AppVerifier | 写坏了会在释放时炸 |
| 要给别人看一份"可复现的证据" | WPR + WPA | ETL 可归档, 别人能自己开 |

## 通用约定

1. **所有脚本都不需要你改代码就能先跑起来**; 对真实项目, 优先用 `scripts/tools/09_memtrack_capture.ps1`
   (注入模式), 目标程序不需要重新编译。
2. **离线机一律不写 `srv*` 符号路径**, 只用本地目录, 保证完全不联网。
   符号用 `scripts/tools/00_fetch_symbols.ps1` 在联网机抓一次。
3. **Release 构建默认没有 PDB**, 内存归因就无从谈起。必须给目标程序开
   `/Zi` 并链接 `/DEBUG`, 且 PDB 与 exe 放同一目录。见 00 篇。
4. **每招跑完都要清理**: PageHeap / +ust / AppVerifier 都会长期拖慢程序,
   用完立刻关(各篇都给了清理命令)。
5. **保留原始产物**: ETL / .ump / .mmp / .jsonl 都别删, 它们是复查的依据。

## 已知的坑(不要重复踩)

这些是本工程预研过程中**实际踩到并修掉**的, 详细背景见
[../windows-memory-investigation-report.md](../windows-memory-investigation-report.md)。

- 在 hook 里访问 `thread_local` / `__declspec(thread)` 会崩:
  首次访问触发 TLS 分配 → 递归进 hook; 线程退出时 TLS 块已释放但 CRT 仍在 free。
  **解法**: 改用"线程 ID + 无锁槽位"。
- hook 里做任何 CRT 分配或符号化都会崩或死锁: 递归 + 进程堆锁。
  **解法**: hook 路径零分配, 符号化挪到刷新线程。
- `SYMBOL_INFO` 的 `Name` 只有 1 字节, 必须与符号名缓冲区连续分配,
  否则 `SymFromAddr` 越界写栈 → `0xC0000409`。
- 窄版 `_snprintf_s` **不支持 `%ls`**, 宽字符路径要用 `swprintf_s` 系。
- MSVC 编译含中文的源文件必须加 `/utf-8`, 否则按 GBK 读, 汉字字节可能造成续行。
- PowerShell 脚本必须存成 **UTF-8 with BOM**, 否则 PS 5.1 按 ANSI 读, 中文注释里的
  字节会把后面的语句吞掉(表现为"莫名其妙的语法错误")。
- 新增 C++ 目标用静态 CRT(`/MT`); Qt 目标必须用默认动态 CRT(`/MD`), 混用会随机崩溃。
- Detours 的 `detours.lib` 是 `/MT`, 你的 hook DLL 也必须 `/MT`。
- 官方 Qt 二进制包里 `Qt6*.dll` **没有 CodeView 记录**, 所以没有 PDB 可抓,
  只能解析到导出名(如 `Qt6Gui!QImageData::create`)。
