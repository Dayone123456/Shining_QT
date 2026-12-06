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
# ---------------------------------------------------------------------------
# 本机实测踩到的三个坑 (2026-12-06), 三条都必须遵守, 否则脚本静默失败:
#
# [坑 1] 必须用 run 子命令, 不能写 "collect <exe> <args>"
#   PerfView 的参数解析器把以 - 或 / 开头的参数一律当成【自己的 qualifier】,
#   所以 "collect app.exe --leak-mode image" 会直接失败:
#       Error: Unexpected qualifier: --leak-mode.
#   正确写法: 所有 qualifier 放前面, 再用 run 启动程序, run 之后的参数原样传给程序
#       PerfView /LogFile:x.log /AcceptEula /MaxCollectSec:30 /KernelEvents:VirtualAlloc #                run app.exe --leak-mode image
#   依据 PerfView 源码 CommandLineArgs.SetupCommandLine:
#       parser.ParameterSetsWhereQualifiersMustBeFirst = { "run", "UserCommand" }
#   —— 解析器遇到 "run" 之后就不再按 qualifier 解析后面的参数。
#
# [坑 2] PerfView.exe 是 GUI 子系统程序
#   用 & PerfView.exe ... 直接调用会【立刻返回】, $LASTEXITCODE 为空,
#   脚本会在采集还没结束时就去检查 ETL, 结果永远找不到。
#   必须用 Start-Process -Wait -PassThru 等待真正的结束。
#
# [坑 3] 合并后的 ETL 不写到 /LogFile 指定的路径
#   /LogFile 收的是【文本日志】; 合并压缩后的 ETL 写在【当前工作目录】下,
#   文件名固定为 PerfViewData.etl.zip。
#   所以必须把工作目录设成输出目录 (-WorkingDirectory $OutDir),
#   否则 ETL 会落在脚本启动时的当前目录里, 找不到。
#
# PerfView 会自动提权: 日志里会看到
#   "Need Elevation, but this process is not Elevated, Relaunching process as Elevated"
# 采集内核事件(VirtualAlloc)本质上需要管理员。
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

# PerfView 启动被测程序时是继承当前环境的, 所以这里先把 Qt 运行库兜底到 PATH。
# 正常情况 build\bin 里已经用 windeployqt 部署好 Qt DLL 与 QML 模块, 不需要这一步。
Ensure-QtOnPath -ExeDir (Split-Path $exe -Parent) | Out-Null

# 组装命令行 (注意是 run, 不是 collect):
#   PerfView <qualifier...> run <exe> [程序自己的参数]
$cmdArgs = @()
$cmdArgs += '/LogFile:' + $log
$cmdArgs += '/AcceptEula'
$cmdArgs += '/MaxCollectSec:' + $DurationSec
if ($KernelEvents -and $KernelEvents -ne 'none') {
    $cmdArgs += '/KernelEvents:' + $KernelEvents
}
$cmdArgs += 'run'
$cmdArgs += $exe
$cmdArgs += $ExeArgs

Write-Step ("命令行: PerfView " + ($cmdArgs -join ' '))
Write-Host ""

# Start-Process 的 -ArgumentList 传数组时, 含空格的元素不会被自动加引号,
# 所以这里自己拼一行并手动加引号。
$argLine = ($cmdArgs | ForEach-Object {
    if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
}) -join ' '

Write-Step ("采集 " + $DurationSec + " 秒 (PerfView 会自己启动目标程序, 需要 UAC 提权)")
$proc = $null
try {
    $proc = Start-Process -FilePath $perfview -ArgumentList $argLine -Wait -PassThru -NoNewWindow -WorkingDirectory $OutDir
    $rc = $proc.ExitCode
} catch {
    Write-Err ("启动 PerfView 失败: " + $_.Exception.Message)
    exit 3
}
Write-Host ("PerfView 退出码: " + $rc)
if ($rc -ne 0) { Write-Warn ("PerfView 返回非 0 退出码, 下面检查日志里的错误行") }

if (Test-Path $log) {
    Write-Ok ("PerfView 日志: " + $log)
    Get-Content $log -TotalCount 40 -Encoding UTF8 | ForEach-Object { Write-Host ("    " + $_) }
}

# ---------------- 找产出的 ETL ----------------
# PerfView 把合并后的 ETL 写在【工作目录】下, 文件名固定 PerfViewData.etl.zip
$etls = @(Get-ChildItem $OutDir -Include '*.etl', '*.etl.zip' -Recurse -ErrorAction SilentlyContinue |
          Where-Object { $_.Name -like 'PerfViewData*' })
if ($etls.Count -eq 0) {
    $etls = @(Get-ChildItem $OutDir -Include '*.etl', '*.etl.zip' -Recurse -ErrorAction SilentlyContinue)
}
if ($etls.Count -eq 0) {
    Write-Err "没找到 ETL 产物。"
    Write-Err "排查顺序: 1) 日志里有没有 'Error:'  2) PerfView 是否弹了 UAC 没被确认  3) 工作目录是否可写"
    Write-Err ("完整日志: " + $log)
    exit 2
}

# 改成有意义的名字, 免得多个采集结果互相覆盖
$etl = $etls[0]
$ext = if ($etl.Name.EndsWith('.zip')) { '.etl.zip' } else { '.etl' }
$etlFinal = Join-Path $OutDir ("perfview_" + $stamp + $ext)
if ($etl.FullName -ne $etlFinal) {
    Move-Item $etl.FullName $etlFinal -Force
}
$etl = $etlFinal
Write-Ok ("ETL: " + $etl + "  (" + (Format-Bytes (Get-Item $etl).Length) + ")")

# ---------------- 离线转 CSV ----------------
$tracefmt = Find-Tool 'tracefmt.exe'
$tracerpt = Find-Tool 'tracerpt.exe'
# Kits 的 bin 目录下混着 'x64' 这类架构目录, 不能直接对目录名做 [version] 转换,
# 必须由 Find-KitTool 先过滤出版本目录再排序。
if (-not $tracefmt) { $tracefmt = Find-KitTool 'tracefmt.exe' }

# tracerpt / tracefmt 读不了 .etl.zip, 先解开
$etlForConvert = $etl
if ($etl.EndsWith('.zip')) {
    $exDir = Join-Path $OutDir ("etl_" + $stamp)
    New-Item -ItemType Directory -Force -Path $exDir | Out-Null
    try {
        Expand-Archive -Path $etl -DestinationPath $exDir -Force
        $plain = Get-ChildItem $exDir -Filter '*.etl' -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($plain) { $etlForConvert = $plain.FullName }
    } catch {
        Write-Warn ("解压 ETL 失败: " + $_.Exception.Message)
    }
}

$stem = [IO.Path]::GetFileNameWithoutExtension($etl)
if ($stem.EndsWith('.etl')) { $stem = [IO.Path]::GetFileNameWithoutExtension($stem) }

if ($tracefmt) {
    $csv = Join-Path $OutDir ($stem + ".csv")
    Write-Step ("tracefmt 转 CSV: " + $csv)
    & $tracefmt $etlForConvert -o $csv -csv -csvheader 2>&1 | Select-Object -First 8 | ForEach-Object { Write-Host ("    " + $_) }
    if (Test-Path $csv) {
        Write-Ok ("CSV: " + $csv + "  (" + (Format-Bytes (Get-Item $csv).Length) + ")")
        Write-Host ""
        Write-Host "怎么读这份 CSV:" -ForegroundColor Cyan
        Write-Host "  * 这是【逐事件平铺表】, 没有按调用栈聚合的能力"
        Write-Host "  * 现代内核内存事件(Microsoft-Windows-Kernel-Memory)用 tracerpt/tracefmt 转出来"
        Write-Host "    只会剩下 'DataSize=N', 字段解不开 —— 栈要靠 PerfView GUI 或 WPA 还原"
        Write-Host "  * 要做栈聚合, 正确做法: 用 PerfView GUI 打开 ETL -> 内存 -> VirtualAlloc -> 按栈分组"
        Write-Host "  * 或者用 Microsoft.Diagnostics.Tracing.TraceEvent 自己写解析器(需 .NET 6+)"
    }
}
if ($tracerpt) {
    $csv2 = Join-Path $OutDir ($stem + "_tracerpt.csv")
    Write-Step ("tracerpt 转 CSV: " + $csv2)
    & $tracerpt $etlForConvert -o $csv2 -of CSV -y 2>&1 | Select-Object -Last 3 | ForEach-Object { Write-Host ("    " + $_) }
    if (Test-Path $csv2) { Write-Ok ("CSV: " + $csv2 + "  (" + (Format-Bytes (Get-Item $csv2).Length) + ")") }
}

Write-Host ""
Write-Ok ("完成。下一步: 用 PerfView GUI 打开 " + $etl + " -> 内存 -> VirtualAlloc, 按调用栈分组")
exit 0
