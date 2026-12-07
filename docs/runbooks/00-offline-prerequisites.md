# 00. 离线机准备

> 目标: 拿到一台**不能上网**的 Windows 电脑, 把整套内存追踪流程跑起来。
> 这一篇是所有其他篇的前置。

## 1. 需要先想清楚的三件事

### 1.1 权限分三档

| 档位 | 能做什么 | 怎么拿 |
|---|---|---|
| **普通用户** | 自研 memvad / memtrack、VMMap、Process Explorer、PerfView 分析已有 ETL | 直接跑 |
| **普通用户 + 目标进程同用户** | 注入 memtrack (CreateRemoteThread) | 直接跑, 不需要管理员 |
| **管理员** | WinDbg !heap、UMDH、gflags/PageHeap、AppVerifier、WPR 采集、ProcMon 采集 | UAC 提权 |

**本工程实测**: 目标进程与工具**同用户**时, 注入不需要管理员
(OpenProcess 拿到 PROCESS_CREATE_THREAD|PROCESS_VM_WRITE|PROCESS_VM_READ 即可)。
但一旦要 gflags 写 HKLM 的 Image File Execution Options, 就必须管理员。

### 1.2 符号必须提前抓, 而且要抓两套

一套是**系统符号**(ntdll/kernel32/ucrtbase 等), 从微软符号服务器抓;
另一套是**你自己程序的 PDB**, 必须从构建机归档。

第二套经常被忽略, 但它才是最终能把调用栈落到"你自己的哪个函数"的东西。

### 1.3 工具本体也要提前抓

见第 4 节的"联网机一次性准备"。

## 2. 系统符号的离线化

### 2.1 联网机抓一次

```powershell
# 抓预置的系统模块符号 (ntdll/kernel32/kernelbase/ucrtbase/vcruntime140/msvcp140/win32u/combase/verifier)
powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1

# 顺带抓你自己程序的符号 (需要 Release 也带 PDB, 见第 3 节)
powershell -ExecutionPolicy Bypass -File scripts\tools\00_fetch_symbols.ps1 -TargetExe .\build\bin\your_app.exe
```

产出目录: tools\symbols\, 目录结构与符号服务器一致:

```
tools\symbols\
  ntdll.pdb\
    44294CBD55E8CD67B3D56B689F03152D1\
      ntdll.pdb
  kernel32.pdb\
    ...
```

> **本工程实测**: 本机 ntdll.pdb 的 GUID/Age = 44294CBD55E8CD67B3D56B689F03152D1,
> sha256 = 26D65EE88992AD9C3B258142F7DD3AAC3B56F9E271587D9043D01DAB3552163C,
> 大小 1,921,024 字节。用 DbgHelp 枚举出 **6225 个** ntdll 内部符号, 缓存可用。

### 2.2 离线机怎么用

```powershell
# 只查本地目录, 完全不联网 (不要写 srv* 元素)
$env:_NT_SYMBOL_PATH = "D:\test\Shining_QT\tools\symbols"
```

官方《Symbol Path》文档里的合法写法只有这些, **注意没有 srvCache***:

| 写法 | 含义 | 离线能用吗 |
|---|---|---|
| C:\Dir | 纯本地目录 | 可以 |
| srv* | 用默认符号服务器, 不落地缓存 | 会联网 |
| srv*C:\Cache*https://... | 在线取并缓存 | 会联网 |
| cache*C:\Dir; | 缓存到指定目录 | 只写缓存位置 |

调试器命令行等价写法:

```cmd
cdb -sins -y "D:\Symbols" -c "!heap -stat; q" -logo out.txt
```
- -sins: 忽略符号路径环境变量(只影响环境变量, 不影响 -y)
- -y: 命令行指定符号路径, 优先级高于环境变量

### 2.3 怎么确认符号真的能用

**判据是"能不能解析出符号", 不是"文件在不在"**。本工程的 pdbfetch 用 DbgHelp
(SymLoadModuleEx + SymEnumSymbols) 做权威校验:

```powershell
.\build\bin\pdbfetch.exe --cache tools\symbols --verify C:\Windows\System32\ntdll.dll
```

输出里"枚举出 N 个符号"就说明缓存可用。文件存在但 GUID 不匹配(比如系统升级过)
同样会解析失败, 所以必须用这个命令验。

> **别用调试器里的 `x` 命令来判断符号在不在**: `x` 会匹配**导出表**, 没有 PDB 也照样"成功"。
> 判据看 `x` 输出的括号: `(<no parameter info>)` = 只命中导出表, **PDB 没加载**;
> 有真签名或 `$filt$` 克隆 = PDB 真的加载了。详见 01 篇 3.4 节的对照表。

> **页堆调试要额外抓 `verifier.dll`**: `!heap -p` 依赖 `verifier!_DPH_*` 类型。
> 实测公开的 `verifier.pdb` **确实带这些类型**(已抓取并二进制检索确认),
> 预置抓取列表里已经加上它。

## 3. 你自己程序的 PDB(最容易漏的一环)

### 3.1 Release 构建默认没有 PDB

MSVC 的 Release 默认关掉调试信息, 链接时也不生成 PDB。**没有 PDB, 任何调用栈归因都只能停在
"模块!导出名" 这一层, 落不到你自己的函数。**

要让 Release 也带 PDB, 在链接阶段加:

```cmake
target_compile_options(your_app PRIVATE /Zi)
target_link_options(your_app PRIVATE /DEBUG)
```

(MSVC 等价: /O2 /Zi 编译 + /DEBUG 链接。)

### 3.2 PDB 必须和 exe 放同一目录

调试器默认在 exe 旁边找同名 PDB。归档时把 your_app.pdb 和 your_app.exe 一起拷走。
如果 exe 改名了, 链接器会在 PDB 里写入原始名字, 路径对不上就找不到。

### 3.3 归档清单(每次发版都做)

| 文件 | 为什么 |
|---|---|
| your_app.exe | 被测对象 |
| your_app.pdb | 符号 |
| Qt 运行库 | Qt6Core.dll / Qt6Gui.dll / Qt6Quick.dll / Qt6Qml.dll ... |
| 插件目录 | imageformats / platforms / styles ... |

### 3.4 关于 Qt 自己的符号(现实很残酷)

**本工程实测**: D:\Qt\6.8.3\msvc2022_64\bin\Qt6Gui.dll 与 Qt6Quick.dll
**都没有 CodeView 记录**, 也就是官方预编译 Qt 包里既没有 PDB 引用也没有 PDB 文件。

后果:
- Qt 内部帧只能解析到**导出名**: Qt6Gui!QImageData::create、Qt6Quick!QSGRenderLoop::cleanup
- 拿不到 "文件:行"
- 调试版 Qt (Qt6Guid.dll) 同样没有 CodeView 记录

所以:
- **要定位到"你自己的哪个函数"** 必须有你自己的 PDB
- **要定位到"Qt 的哪个内部函数"** 到导出名这一层就够了, 本工程的实测就是靠这一层
  定位到 Qt6Gui!QImageData::create 的

## 4. 联网机一次性准备(工具本体)

```powershell
# 抓 Sysinternals / PerfView / Detours 源码, 并把 SHA256 回填到 lock 文件
powershell -ExecutionPolicy Bypass -File tools\setup\fetch_tools.ps1 -UpdateHash
```

产出: tools\thirdparty\

| 内容 | 大小 | 用途 |
|---|---|---|
| sysinternals\ | 约 375 MB | VMMap / Process Explorer / ProcDump / RAMMap |
| perfview\PerfView.exe | 约 23 MB | ETW 采集与堆栈分析 |
| detours\Detours-main\ | 约 1 MB | Detours 源码(需 nmake 编译) |

> **本工程实测**: Sysinternals 官方现在发的是 SysinternalsSuite.zip, **实测 374,682,911 字节**
> (不是早年流传的几十 MB), 离线拷贝时留够空间。
> 下载后 SHA256 已回填到 tools/setup/tools.lock.json, 离线机可用 verify_tools.ps1 校验。

需要**管理员安装**的(无法靠拷贝离线复用, 必须在联网机装好再带过去):

| 工具 | 安装方式 | 用途 |
|---|---|---|
| Debugging Tools for Windows | winsdksetup.exe /features Debuggers /q /ceip off /norestart | cdb / umdh / gflags |
| Windows Performance Toolkit | adksetup.exe /features Windows Performance Toolkit /q /ceip off | WPR UI + WPA |
| Application Verifier | 随 Windows SDK | appverif.exe |

### 4.1 离线机自检

```powershell
powershell -ExecutionPolicy Bypass -File tools\setup\verify_tools.ps1
```

输出一张"手段 → 是否可用"的矩阵, 缺什么一目了然。

## 5. 把整个工程搬到离线机

```
需要拷走的:
  build\bin\*.exe            (自研工具, 或者在离线机重新编)
  build\bin\MemTrack.dll
  tools\symbols\             (系统符号缓存)
  tools\thirdparty\          (第三方工具)
  你的应用 exe + pdb + Qt 运行库
不需要拷走的:
  build\                      (中间产物)
  tools\thirdparty\_downloads\  (下载归档, 可删)
```

### 5.1 ⚠️ Qt 运行库必须一起走, 而且不能只拷 DLL

本工程的 `multipage_harness.exe` 依赖 `Qt6Core.dll` / `Qt6Gui.dll` / `Qt6Qml.dll` / `Qt6Quick.dll`,
QML 引擎还需要 `QtQuick.Controls` / `QtQuick.Window` 这些 **QML 模块**。

**只把 Qt 的 `bin` 目录拷过去、指望靠 PATH 找**, 会出现两种失败:

| 失败形态 | 现象 |
|---|---|
| DLL 找不到 | 进程以 `0xC0000135 STATUS_DLL_NOT_FOUND` **静默退出, 一行输出都没有** |
| DLL 找到了但 QML 模块没找到 | 启动后报 `module "QtQuick.Controls" is not installed`, 根对象数 = 0 |

正确做法是**构建时就把运行库部署到 exe 旁边**(`scripts\build.ps1` 第 8 步已经做了):

```powershell
# windeployqt 必须带 --qmldir 指向本工程的 QML 源码目录
# (我们的 QML 是 qt_add_qml_module 编译进 qrc 的, 默认扫不到 import,
#  不加 --qmldir 它只会创建空的 qml 目录, 运行时报 module ... is not installed)
& "D:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --qmldir ".\src\multipage\qml" ".\build\bin\multipage_harness.exe"
```

产物(`build\bin\` 下):

```text
Qt6Core.dll  Qt6Gui.dll  Qt6Qml.dll  Qt6Quick.dll  Qt6Network.dll  Qt6OpenGL.dll ...
qml\QtQuick\Controls\  qml\QtQuick\Window\  qml\QtQuick\Templates\ ...
platforms\qwindows.dll
```

> ✅ **本机实测**: 部署后把 PATH 里的 Qt 全部去掉, `multipage_harness.exe` 依然能完整跑完
> 页面切换并输出 JSON 报告; `validate_chain.ps1 -Mode image -Steps 16` 退出码 0,
> 归因结果与带 PATH 时完全一致。**这意味着离线机上不需要装 Qt, 也不需要配 PATH。**

## 6. 离线机上的第一轮自检(10 分钟)

按这个顺序跑, 每一步都该看到明确的成功信号:

```powershell
# 1) 自研工具能跑
.\build\bin\memvad.exe --self --json s1.json --text s1.txt

# 2) 符号缓存可用 (应该报"枚举出 N 个符号")
.\build\bin\pdbfetch.exe --cache tools\symbols --verify C:\Windows\System32\ntdll.dll

# 3) 第三方工具在位
.\tools\thirdparty\sysinternals\vmmap.exe /accepteula /?

# 4) 端到端: 造 1 GB 泄漏并归因
powershell -ExecutionPolicy Bypass -File scripts\validate_chain.ps1 -Mode image -Steps 16

# 5) 官方手段(需要管理员)
powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -Profile VirtualAllocation -DurationSec 30
```

第 4 步是**整个流程的标尺**: 它会自己造出 1 GB 泄漏, 然后把 1 GB 指到
Qt6Gui!QImageData::create。如果这一步在你的离线机上跑不通, 后面所有官方工具都无从谈起。

> **如果第 4 步报"找不到 Qt6Core.dll"或者进程直接没输出就退出了**,
> 99% 是 Qt 运行库没部署到位, 去看第 5.1 节。
>
> 想确认"到底是不是 Qt 的问题", 用这一招——把 Qt 从 PATH 里彻底去掉再跑:
>
> ```powershell
> $env:PATH = (($env:PATH -split ';') | Where-Object { $_ -notlike '*Qt*' }) -join ';'
> powershell -ExecutionPolicy Bypass -File scripts\validate_chain.ps1 -Mode image -Steps 16 -QtBin 'C:\nonexistent'
> ```
>
> 本机实测: 这样还能跑通(退出码 0), 说明 Qt 运行库已经部署到 `build\bin\` 了。

### 6.1 本轮新增的离线前置(2026-12-06 管理员实测)

上面的自检清单覆盖的是"自研工具 + 第三方工具"。本轮补上三样**必须提前准备**的东西:

| 新增前置 | 版本 / 校验 | 落地位置 | 为什么必须有 |
|---|---|---|---|
| **Debugging Tools for Windows** | `winsdksetup.exe` 版本 10.1.22621.755, sha256 `73FE3CC0E50D946D0C0A83A1424111E60DEE23F0803E305A8974A963B58290C0`, 下载自 `https://go.microsoft.com/fwlink/?linkid=2196241` | 静默安装 `winsdksetup.exe /q /features OptionId.WindowsDesktopDebuggers /ceip off /norestart` → **rc=0**; 落地 `C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\` | 01 / 02 / 04 / 05 / 06 / 08 篇的 `cdb` / `umdh` / `gflags` / `symchk` 全部靠它 |
| **私有 .NET 8 SDK** | `dotnet-install.ps1 -Channel 8.0 -InstallDir tools\thirdparty\dotnet` → **8.0.428** | `tools\thirdparty\dotnet\`(私有目录, 不装进系统) | `etlstack`(离线 ETL 栈聚合器)必须跑在 **.NET 8** 上: TraceEvent 在 .NET Framework 4.8 上加载会缺 `System.Memory` 4.0.1.2 / `System.Text.Json` 8.0.0.0 |
| **`build\bin\symaddr.exe`** | 本工程自研工具 | `build\bin\symaddr.exe` | `etlstack` 复用它做符号化(见 05 篇), 它不在就解析不出函数名, 更落不到 文件:行 |

装完后确认:

```powershell
# Debugging Tools: 这几个工具应该在同一目录下
Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64\' -Filter *.exe |
  Where-Object { $_.Name -in 'cdb.exe','kd.exe','ntsd.exe','windbg.exe','symchk.exe','umdh.exe','gflags.exe' } |
  Select-Object -ExpandProperty Name

# 私有 .NET 8
& tools\thirdparty\dotnet\dotnet.exe --version

# etlstack 的符号化依赖
Test-Path .\build\bin\symaddr.exe
```

> `gflags.exe` 在 `Debuggers\x64\gflags.exe`(与其它工具同目录), 32 位 `umdh.exe` 在 `Debuggers\x86`。
> 离线脚本的 `Find-Tool` 仍要同时搜 `Debuggers\x64\gflags\` 子目录(部分 Windows SDK 版本把 gflags 放在那里)。
