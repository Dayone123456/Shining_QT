# =============================================================================
# verify_tools.ps1 —— 离线机执行, 检查整套内存追踪流程所需的东西是否齐备
#
#   powershell -ExecutionPolicy Bypass -File tools\setup\verify_tools.ps1
#
# 输出是一张"手段 -> 是否可用"的矩阵, 缺什么一目了然。
# =============================================================================
param(
    [string]$CacheDir = "",
    [string]$SymbolDir = "",
    [string]$BuildDir = ""
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$setupDir = Split-Path -Parent $PSScriptRoot
if (-not $CacheDir) { $CacheDir = Join-Path $setupDir 'thirdparty' }
if (-not $SymbolDir) { $SymbolDir = Join-Path $setupDir 'symbols' }
if (-not $BuildDir) { $BuildDir = Join-Path $repoRoot 'build\bin' }

function Find-Exe([string]$name) {
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    foreach ($dir in @($CacheDir, $BuildDir, 'C:\Program Files (x86)\Windows Kits\10\Debuggers\x64')) {
        if (-not $dir) { continue }
        $p = Join-Path $dir $name
        if (Test-Path $p) { return $p }
        $hit = Get-ChildItem $dir -Filter $name -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { return $hit.FullName }
    }
    return $null
}

$rows = @()

# ---- 自研工具 (零依赖, 永远可用) ----
$rows += [pscustomobject]@{
    手段 = '自研 VAD 地址映射 (memvad)'
    工具 = 'memvad.exe'
    状态 = if (Find-Exe 'memvad.exe') { '可用' } else { '缺失(需编译)' }
    备注 = '纯 Win32, 不需要管理员; 可附加任意同用户 PID'
}
$rows += [pscustomobject]@{
    手段 = '自研分配点归因 (memtrack)'
    工具 = 'MemTrack.dll / memtrack_inject.exe'
    状态 = if ((Find-Exe 'MemTrack.dll') -and (Find-Exe 'memtrack_inject.exe')) { '可用' } else { '缺失(需编译)' }
    备注 = 'IAT hook + 调用栈 + DbgHelp 符号化; 可注入运行中进程'
}
$rows += [pscustomobject]@{
    手段 = '自研符号抓取/校验 (pdbfetch)'
    工具 = 'pdbfetch.exe'
    状态 = if (Find-Exe 'pdbfetch.exe') { '可用' } else { '缺失(需编译)' }
    备注 = '抓 ntdll.pdb 等符号到本地缓存, 离线可用'
}

# ---- 系统自带 ----
$rows += [pscustomobject]@{
    手段 = 'ETW 采集 (WPR)'
    工具 = 'wpr.exe'
    状态 = if (Get-Command wpr.exe -ErrorAction SilentlyContinue) { '可用' } else { '缺失' }
    备注 = '系统自带; Heap / VirtualAllocation 配置; 通常需要管理员'
}
$rows += [pscustomobject]@{
    手段 = 'ETL 转 CSV (离线替代 WPA)'
    工具 = 'tracerpt.exe'
    状态 = if (Get-Command tracerpt.exe -ErrorAction SilentlyContinue) { '可用' } else { '缺失' }
    备注 = '系统自带; 用来在没有 WPA 的离线机上解析 ETL'
}

# ---- 需要外部安装 ----
$rows += [pscustomobject]@{
    手段 = '调试器扩展 !heap -p -stats'
    工具 = 'cdb.exe / windbg.exe'
    状态 = if (Find-Exe 'cdb.exe') { '可用' } else { '需安装(Debugging Tools for Windows)' }
    备注 = '需要管理员; 需要 ntdll.pdb'
}
$rows += [pscustomobject]@{
    手段 = 'UMDH 堆快照 (按栈聚合)'
    工具 = 'umdh.exe'
    状态 = if (Find-Exe 'umdh.exe') { '可用' } else { '需安装(Debugging Tools for Windows)' }
    备注 = '需要管理员 + ustrace 注册'
}
$rows += [pscustomobject]@{
    手段 = 'PageHeap (gflags)'
    工具 = 'gflags.exe'
    状态 = if (Find-Exe 'gflags.exe') { '可用' } else { '需安装(Debugging Tools for Windows)' }
    备注 = '需要管理员; 给目标 exe 写注册表 Image File Execution Options'
}
$rows += [pscustomobject]@{
    手段 = 'VMMap 快照对比'
    工具 = 'VMMap.exe'
    状态 = if (Find-Exe 'VMMap.exe') { '可用' } else { '需下载(Sysinternals)' }
    备注 = '便携, 不需要管理员'
}
$rows += [pscustomobject]@{
    手段 = 'PerfView (ETW + 堆栈)'
    工具 = 'PerfView.exe'
    状态 = if (Find-Exe 'PerfView.exe') { '可用' } else { '需下载(GitHub release)' }
    备注 = '单文件, 便携'
}
$rows += [pscustomobject]@{
    手段 = 'Application Verifier'
    工具 = 'appverifier.exe'
    状态 = if (Find-Exe 'appverifier.exe') { '可用' } else { '需安装(SDK/独立包)' }
    备注 = '需要管理员; 提供堆/句柄/锁检查'
}
$rows += [pscustomobject]@{
    手段 = 'Detours (真 API 拦截)'
    工具 = 'detours 源码'
    状态 = if (Test-Path (Join-Path $CacheDir 'detours')) { '可用(源码)' } else { '需下载' }
    备注 = '源码包, 需 nmake 编译'
}

# ---- 符号缓存 ----
$ntdllPdb = Get-ChildItem $SymbolDir -Filter 'ntdll.pdb' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
$rows += [pscustomobject]@{
    手段 = '本地符号缓存 (离线可用)'
    工具 = if ($ntdllPdb) { $ntdllPdb.FullName } else { "$SymbolDir\ntdll.pdb\..." }
    状态 = if ($ntdllPdb) { '可用' } else { '缺失(联网机跑 pdbfetch --preset --fetch)' }
    备注 = 'WinDbg: set _NT_SYMBOL_PATH=srvCache*<符号目录>'
}

$rows | Format-Table -AutoSize -Wrap | Out-String -Width 200 | Write-Host

$missing = $rows | Where-Object { $_.状态 -like '缺失*' -or $_.状态 -like '需*' }
Write-Host ("可用: " + ($rows | Where-Object { $_.状态 -eq '可用' }).Count + " / " + $rows.Count) -ForegroundColor Cyan
if ($missing) {
    Write-Host "缺失项:" -ForegroundColor Yellow
    $missing | ForEach-Object { Write-Host ("  - " + $_.手段 + " -> " + $_.状态) }
}
