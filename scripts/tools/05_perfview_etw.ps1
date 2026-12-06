# =============================================================================
# 05_perfview_etw.ps1 —— 用 PerfView 采集 VirtualAlloc 调用栈, 并离线转 CSV (P2)
#
# PerfView 的命令行开关 (依据官方 UsersGuide.htm 的 Command Line Reference):
#   /LogFile:<file>     不开 GUI, 把输出写到文件 (脚本化必备)
#   /AcceptEula         静默接受使用协议 (脚本里必须加, 否则第一次跑会弹窗)
#   /MaxCollectSec:<N>  采集 N 秒后自动停止
#   /KernelEvents:...   内核事件组, 其中 VirtualAlloc 就是
#                       "Fires when the Virtual memory allocation or free
#                        operation occurs"
#   /Providers:<guid>   追加 provider
#   /NoRundown          不做 rundown 事件 (能省时间, 但部分栈会缺)
#
# 典型用法:
#   PerfView /LogFile=collect.log /AcceptEula /MaxCollectSec:30 collect app.exe
#   PerfView /LogFile=collect.log /AcceptEula /MaxCollectSec:30 \
#            /KernelEvents:VirtualAlloc collect app.exe
#
# PerfView 不需要管理员就能采自己启动的程序; 采别人的进程需要提权。
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\05_perfview_etw.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 30
#   powershell -ExecutionPolicy Bypass -File scripts\tools\05_perfview_etw.ps1 -TargetExe app.exe -DurationSec 30 -KernelEvents VirtualAlloc
# =============================================================================
param(
    [string]$TargetExe = "",
    [string[]]$ExeArgs = @(),
    [int]$DurationSec = 30,
    [string]$KernelEvents = "VirtualAlloc",
    [string]$OutDir = "",
    [string]$SymbolDir = ""
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$perfview = Find-Tool 'PerfView.exe'
if (-not $perfview) {
    Write-Err "找不到 PerfView.exe, 需要先跑 tools\setup\fetch_tools.ps1"
    Write-Err "参考 docs/runbooks/05-perfview-etw.md"
    exit 1
}
if (-not $OutDir) { $OutDir = New-ResultDir 'perfview' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'
$log = Join-Path $OutDir ("perfview_" + $stamp + ".log")

$sym = Set-SymbolPathEnv -SymbolDir (Get-SymbolDir $SymbolDir)

Write-Step "PerfView : $perfview"
Write-Step "内核事件 : $KernelEvents"
Write-Step "符号路径 : $sym"
Write-Step "日志     : $log"

# PerfView 需要 .NET Framework 4.7.2+
$fw = Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\NET Framework Setup\NDP\v4\Full' -ErrorAction SilentlyContinue
if ($fw) {
    Write-Ok (".NET Framework Release = " + $fw.Release + " (需要 >= 461808, 即 4.7.2)")
} else {
    Write-Warn "读不到 .NET Framework 版本, PerfView 可能起不来"
}

if (-not $TargetExe) { $TargetExe = Join-Path (Get-RepoRoot) 'build\bin\multipage_harness.exe' }
if (-not (Test-Path $TargetExe)) { Write-Err "找不到 $TargetExe"; exit 1 }
$exe = (Resolve-Path $TargetExe).Path

# 组装命令行:
#   PerfView /LogFile:<log> /AcceptEula /MaxCollectSec:<N> /KernelEvents:<ev> collect <exe> [args]
$cmdArgs = @()
$cmdArgs += '/LogFile:' + $log
$cmdArgs += '/AcceptEula'
$cmdArgs += '/MaxCollectSec:' + $DurationSec
if ($KernelEvents -and $KernelEvents -ne 'none') {
    $cmdArgs += '/KernelEvents:' + $KernelEvents
}
$cmdArgs += 'collect'
$cmdArgs += $exe
$cmdArgs += $ExeArgs

Write-Step "命令行: PerfView " + ($cmdArgs -join ' ')
Write-Host ""

Write-Step ("采集 " + $DurationSec + " 秒 (PerfView 会自己启动目标程序)")
& $perfview @cmdArgs
$rc = $LASTEXITCODE
Write-Host ("PerfView 退出码: " + $rc)

if (Test-Path $log) {
    Write-Ok ("PerfView 日志: " + $log)
    Get-Content $log -TotalCount 40 | ForEach-Object { Write-Host ("    " + $_) }
}

# 找产出的 ETL
$etls = @(Get-ChildItem $OutDir -Include '*.etl', '*.etl.zip' -Recurse -ErrorAction SilentlyContinue)
if ($etls.Count -eq 0) {
    $etls = @(Get-ChildItem (Get-Location).Path -Filter '*.etl*' -ErrorAction SilentlyContinue)
}
if ($etls.Count -eq 0) {
    Write-Warn "没找到 ETL 产物, 检查上面的日志"
    exit 2
}
foreach ($e in $etls) {
    Write-Ok ("ETL: " + $e.FullName + "  (" + (Format-Bytes $e.Length) + ")")
}

# 用 tracefmt / tracerpt 转成文本与 CSV
$tracefmt = Find-Tool 'tracefmt.exe'
$tracerpt = Find-Tool 'tracerpt.exe'
if (-not $tracefmt) {
    $kitBin = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\bin' -Directory -ErrorAction SilentlyContinue |
              Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
    if ($kitBin) {
        $c = Join-Path (Join-Path $kitBin.FullName 'x64') 'tracefmt.exe'
        if (Test-Path $c) { $tracefmt = $c }
    }
}
$etl = $etls[0].FullName
$stem = [IO.Path]::GetFileNameWithoutExtension($etl)
if ($etl.EndsWith('.zip')) { $stem = [IO.Path]::GetFileNameWithoutExtension($stem) }

if ($tracefmt) {
    $csv = Join-Path $OutDir ($stem + ".csv")
    Write-Step ("tracefmt 转 CSV: " + $csv)
    & $tracefmt $etl -o $csv -csv -csvheader 2>&1 | Select-Object -First 8 | ForEach-Object { Write-Host ("    " + $_) }
    if (Test-Path $csv) {
        Write-Ok ("CSV: " + $csv + "  (" + (Format-Bytes (Get-Item $csv).Length) + ")")
        Write-Host ""
        Write-Host "怎么读这份 CSV:" -ForegroundColor Cyan
        Write-Host "  * 找含 'VirtualAlloc' / 'Alloc' 的行, 同行的 Stack 列就是调用栈"
        Write-Host "  * 把 Stack 列按出现次数或字节数聚合, 就是分配点排名"
        Write-Host "  * 有 PerfView GUI 的话直接双击 ETL 看 内存 -> VirtualAlloc 图更直观"
    }
}
if ($tracerpt) {
    $csv2 = Join-Path $OutDir ($stem + "_tracerpt.csv")
    & $tracerpt $etl -o $csv2 -of CSV -y 2>&1 | Out-Null
    if (Test-Path $csv2) { Write-Ok ("CSV: " + $csv2) }
}
