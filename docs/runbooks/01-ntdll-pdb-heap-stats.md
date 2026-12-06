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

> **本轮换了环境**: 管理员权限 + 已安装 Debugging Tools for Windows(Windows 11 26300, VS18 Community / MSVC 14.52.37025)。
> 下面标 ✅ 的是本轮真跑出来的输出; 标 📄 / ⚠️ 的**没有**跑过, 不要当成结论。

| 项 | 状态 | 说明 |
|---|---|---|
| 符号抓取与离线校验 | ✅ 已实测 | ntdll.pdb GUID/Age = 44294CBD55E8CD67B3D56B689F03152D1, sha256 = 26D65EE8...3552163C, 1,921,024 字节, DbgHelp 枚举出 6225 个符号 |
| Debugging Tools for Windows 安装 | ✅ 已实测 | `winsdksetup.exe` 版本 10.1.22621.755, sha256 `73FE3CC0E50D946D0C0A83A1424111E60DEE23F0803E305A8974A963B58290C0`, 下载自 `https://go.microsoft.com/fwlink/?linkid=2196241`; 静默安装 `winsdksetup.exe /q /features OptionId.WindowsDesktopDebuggers /ceip off /norestart` → **rc=0**; 落地 `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\`(cdb/kd/ntsd/windbg/symchk/umdh/gflags.exe; gflags 在 `Debuggers\x64\gflags.exe`, 32 位 umdh 在 `Debuggers\x86`) |
| 用 symchk 校验离线符号缓存 | ✅ 已实测 | `symchk.exe C:\Windows\System32\ntdll.dll /s D:\test\Shining_QT\tools\symbols` → `SYMCHK: FAILED files = 0` / `SYMCHK: PASSED + IGNORED files = 1`(0 秒, 纯本地缓存) → **一条命令就能确认缓存够不够用** |
| `!heap -stat` 命令语法 + 端到端产出 | ✅ 已实测 | `cdb.exe -sins -p <pid> -y D:\test\Shining_QT\tools\symbols -c "!heap -stat; .echo ===END===; q" -logo <log>` → 符号路径校验 `Path validation summary: OK  D:\test\Shining_QT\tools\symbols`, 堆头 `LFH Key : 0x156924cca65f9750` / `Termination on corruption : ENABLED`, 数据行 `0000026a61630000 00000002 16756 13776 16364 522 166 5 6 27 LFH`(证据 `results\windbg\heap_stat.txt`) |
| 符号路径写法 | 📄 依据官方文档, 未实测 | 官方当前文档只有本地目录 / srv* / cache* 三类, **没有 srvCache***; 本工程的 Set-SymbolPathEnv 已改成纯本地目录 |
| `x` 命令 | 📄 依据官方文档, 未实测 | 语法与选项已核对 Microsoft Learn, 本轮**没有实际敲过** |
| `!heap -s` | ⚠️ 已实测, 但输出为空 | 本进程下 `!heap -s` **一行输出都没有** → 别指望它给数据 |
| 刚启动时 `!heap -stat` 无数据行 | ⚠️ 已实测(坑) | 进程刚起来时 `!heap -stat` **只输出表头没有数据行**, 需等约 8 秒再附加才有堆数据 |
| `-logo <file>` 的位置 | ⚠️ 已实测(坑) | `-logo` 必须放在 **exe 之前**; 放在后面会被当成目标程序的参数, **日志根本不生成** |
| `!heap -x` / `!heap -l` / `!heap -p` | 📄 依据官方文档, 未实测 | 这三条本轮**没有实际跑过** |
| 堆违规触发器 `heapbug` | ✅ 已实测 | 新增 `src\tools\heapbug\heapbug.cpp`(模式 `overflow` / `doublefree` / `uaf` / `leak` / `loop <ms>` / `--list`), 已接入 CMakeLists(`/MT` 静态 CRT、`/utf-8 /W4 /permissive- /Zi` + `/DEBUG`)。**坑**: 必须用 `GetProcessHeap()` 的**默认进程堆**, 不能 `HeapCreate` 私有堆; 另一个坑是漏 `#include <stdlib.h>` 导致 `atoi` 未声明、编译失败, 跑起来的还是旧二进制 |

**还需在有权限的机器上验证**:
1. `!heap -x` 对本工程 harness 泄漏地址(64 MB Private RW 块)是否命中 —— 本轮仍未实测
2. `!heap -l` 在 Qt/QML 对象图上的误报率 —— 本轮仍未实测
3. `!heap -p -a <地址>` 的实际输出排版(需要目标启动前就开页堆) —— 本轮仍未实测

## 7. 离线复用清单

- [ ] 安装 Debugging Tools for Windows (联网机装好, 带 Debuggers\x64\cdb.exe)
- [ ] tools\symbols\ 里有 ntdll.pdb / kernel32.pdb 等系统符号
- [ ] tools\symbols\ 里有你自己程序的 PDB
- [ ] 目标程序的 PDB 与 exe 同目录
- [ ] 能以管理员身份运行 cdb
- [ ] 采集前确认目标程序已经**启动**(!heap 是附加到活进程)
- [ ] 记下要查的地址(用 memvad 取, 见 09 篇)
