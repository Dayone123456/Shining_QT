# 01. ntdll.pdb + WinDbg !heap  (P0)

> 这一招是清单里**准备成本最低**的一条: 一条 symchk/pdbfetch 命令把 ntdll.pdb 抓到本地,
> 然后调试器的 `!heap` 扩展就能直接回答"这块内存在不在堆上"。

## 1. 这一招能回答什么问题

| 能回答 | 不能回答 |
|---|---|
| 某个地址**在不在 Windows 堆上**, 属于哪个堆、块多大、什么填充模式 | 这块内存**是谁分配的**(UMDH / memtrack 的活) |
| 堆使用统计: 已分配多少、空闲多少、按大小/块数排序 | 裸 `VirtualAlloc` 的大块(不在堆上) |
| 开了完整页堆时, 某个地址所在块的填充模式与栈回溯 | 页面级驻留/换页情况(memvad / WPA 的活) |
| `!heap -l`: 进程里已经没有指针引用的忙块(泄漏候选) | 跨进程的内存归属 |

**关键判据**: 如果 `!heap -x <地址>` **没有命中**, 那这块内存就**不是堆分配**,
大概率是裸 `VirtualAlloc` 或内存映射 —— 这时应该立刻转 WPR/ETW 或 memvad。
这个"排除法"本身就是这一招最大的价值。

## 2. 前置条件

- **工具**: Debugging Tools for Windows
  `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe`
  (安装 SDK 时只勾 "Debugging Tools for Windows")
- **权限**: 附加到别的进程、开启页堆跟踪需要**管理员**; 同用户进程通常不需要
- **符号**:
  - `ntdll.pdb` —— **必需**。堆的段/entry/free list/tag 结构定义都在 ntdll 里,
    没有它 `!heap` 的输出里会大量出现问号
  - 你自己程序的 `.pdb` —— 要把栈落到你的函数就必须有
- **本机现状**: 没有 cdb/windbg (Windows Kits 10.0.26100.0 未装 Debuggers 目录)

> 本工程的 `pdbfetch` 就是为了替代 symchk 写的(离线可跑 + 离线可验),
> 见 [00-offline-prerequisites.md](00-offline-prerequisites.md) 第 2 节。

## 3. 操作步骤

### 3.1 抓符号(联网机一次)

```powershell
# 抓系统符号
powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1

# 验证缓存真的能解析
.\build\bin\pdbfetch.exe --cache tools\symbols --verify C:\Windows\System32\ntdll.dll
```

### 3.2 一条命令跑完整流程(推荐)

```powershell
powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -TargetPid 12345
powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -ProcessName multipage_harness.exe
# 顺带查某个地址是不是在堆上
powershell -ExecutionPolicy Bypass -File scripts\tools\01_windbg_heap_stats.ps1 -TargetPid 12345 -Addr 0x000001F4C0000000
```

脚本会调 cdb 执行 `!heap -stat` / `!heap -s` / (有地址时) `!heap -x` / `!heap -p -a`,
把输出写进 `results\windbg\`。

### 3.3 手工命令(想自己控制时)

```cmd
set _NT_SYMBOL_PATH=D:\test\Shining_QT\tools\symbols
cdb -sins -p 12345 ^
    -y "D:\test\Shining_QT\tools\symbols" ^
    -c "!heap -stat; !heap -s; .echo ===END===; q" ^
    -logo "D:\out\heap.txt"
```

PowerShell 版(写成一行, 避免续行转义踩坑):

```powershell
& "C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\cdb.exe" -sins -p 12345 -y "D:\test\Shining_QT\tools\symbols" -c "!heap -stat; !heap -s; .echo ===END===; q" -logo "D:\out\heap.txt"
```

> **纠错**: 网上常见的 `!heap -p -stats` **不是有效写法**。
> `-p` 是 **page heap** 选项组, 统计要用 `!heap -stat` 或 `!heap -s`。

### 3.4 确认符号已加载(第一检查点)

```
x ntdll!*RtlAllocateHeap*
x ntdll!RtlAllocateHeap
x kernel32!*VirtualAlloc*
```

`x` 命令(Examine Symbols)支持通配符、不区分大小写; 单个前导下划线代表任意多个前导下划线。
**`x` 什么都不输出 = 该模块符号没加载上**(路径没生效 / PDB 不匹配)。

## 4. 输出判读

### 4.1 `!heap -stat`

- `Allocated` 列 = 当前占用, `Free` = 空闲
- 加上 `-grp A`(按分配大小)/ `-grp B`(按块数)/ `-grp S`(按每块总大小) 排序
- `!heap -stat -h <Handle>` 只看某个堆

### 4.2 `!heap -x <地址>`

命中时给出: 块地址、所属堆句柄、块大小、entry flags
(`HEAP_ENTRY_BUSY` / `HEAP_ENTRY_EXTRA_PRESENT` / `HEAP_ENTRY_FILL_PATTERN` / `HEAP_ENTRY_VIRTUAL_ALLOC`)。

**没命中 = 这块内存不在堆上**, 立刻转 VirtualAlloc 路线。

### 4.3 `!heap -p -a <地址>`

完整页堆下的块详情: 在块内的偏移、已分配/已释放, 有栈时给栈回溯。
**要求目标进程启动前就开了 page heap**, 运行中开不生效。

### 4.4 `!heap -l`

用 GC 算法检测"进程里已无任何指针引用的忙块"。这是**官方自带的泄漏检查**,
但 Qt/QML 的复杂引用环容易误报/漏报, 结果只能当候选, 不能当结论。

## 5. 局限与坑

- `!heap` 只看**用户态堆**; 内核池是 `!pool`
- `!heap -a` 等价 `-h -f -m`, 在 1 GB 级进程上可能跑到分钟级
- `!heap -l` 是可达性分析, 复杂对象图上误报率高
- **不区分裸 `VirtualAlloc`** —— 这是它最大的盲区
- `!heap -p ...` 要求目标**启动前**开启页堆
- `!heap -p -t/-tc/-ts` 只有 Windows XP 支持, 现代系统用 UMDH
- 附加调试会**暂停目标进程**, 采集窗口要短

## 6. 本次预研的验证结果

| 项 | 状态 | 说明 |
|---|---|---|
| 符号抓取与离线校验 | 已实测 | ntdll.pdb GUID/Age = 44294CBD55E8CD67B3D56B689F03152D1, sha256 = 26D65EE8...3552163C, 1,921,024 字节, DbgHelp 枚举出 6225 个符号 |
| !heap -stat 等命令语法 | 依据官方文档 | 逐条核对 Microsoft Learn 的 !heap 与 CDB Command-Line Options, **未在本机实测** |
| 符号路径写法 | 依据官方文档 | 官方当前文档只有本地目录 / srv* / cache* 三类, **没有 srvCache***; 本工程的 Set-SymbolPathEnv 已改成纯本地目录 |
| x 命令 | 依据官方文档 | 语法与选项已核对, 未实测 |
| 端到端 !heap 产出 | 无法在本机验证 | 本机未安装 Debugging Tools, 且非管理员 |

**还需在有权限的机器上验证**:
1. `!heap -stat` 在 1 GB 级 Qt 进程上的输出规模与耗时
2. `!heap -x` 对本工程 harness 泄漏地址(64 MB Private RW 块)是否命中
3. `!heap -l` 在 Qt/QML 对象图上的误报率

## 7. 离线复用清单

- [ ] 安装 Debugging Tools for Windows (联网机装好, 带 Debuggers\x64\cdb.exe)
- [ ] tools\symbols\ 里有 ntdll.pdb / kernel32.pdb 等系统符号
- [ ] tools\symbols\ 里有你自己程序的 PDB
- [ ] 目标程序的 PDB 与 exe 同目录
- [ ] 能以管理员身份运行 cdb
- [ ] 采集前确认目标程序已经**启动**(!heap 是附加到活进程)
- [ ] 记下要查的地址(用 memvad 取, 见 09 篇)
