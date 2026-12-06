# =============================================================================
# 02_wpr_ram_trace.ps1 —— 用 WPR 采集 VirtualAlloc / 堆事件, 离线转文本 (P0)
#
# WPR 是系统自带的 ETW 记录器。内置 profile 里跟内存相关的有 (本机
# wpr -profiles 实测确认):
#   VirtualAllocation  VirtualAlloc/VirtualFree 的调用与栈
#   Heap               堆事件
#   HeapSnapshot       堆快照
#   ResidentSet        驻留集
#
# 没有 WPA 时, 用 Windows Kits 里的 tracefmt.exe / tracelog.exe 或系统自带的
# tracerpt.exe 把 ETL 转成文本/CSV 离线分析。
#
# 前置条件:
#   * 管理员权限 (本机实测: 非管理员下 wpr -start Heap 直接 0x80070005 被拒)
#   * tracefmt/tracelog 在 "C:\Program Files (x86)\Windows Kits\10\bin\<ver>\x64"
#     (不在 PATH 里, 本脚本会自动找)
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -Profile VirtualAllocation -DurationSec 30
#   powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -Profile Heap -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
#   powershell -ExecutionPolicy Bypass -File scripts\tools\02_wpr_ram_trace.ps1 -ConvertOnly -Etl results\wpr\trace.etl
# =============================================================================
param(
    [string]$Profile = "VirtualAllocation",
    [int]$DurationSec = 30,
    [string]$TargetExe = "",
    [string[]]$ExeArgs = @(),
    [string]$OutDir = "",
    [string]$Etl = "",
    [switch]$ConvertOnly
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

# ---- ETL 离线转文本/CSV ----
# 注意: 函数必须定义在使用点之前 —— PowerShell 顶层语句按文件顺序执行
function Convert-Etl {
    param(
        [string]$EtlPath,
        [string]$OutDir,
        $TraceFmt,
        $TraceRpt
    )
    Write-Step "离线解析 ETL: $EtlPath"
    $stem = [IO.Path]::GetFileNameWithoutExtension($EtlPath)

    if ($TraceFmt) {
        $txt = Join-Path $OutDir ($stem + ".txt")
        $csv = Join-Path $OutDir ($stem + ".csv")
        Write-Step ("tracefmt: " + $TraceFmt)
        & $TraceFmt $EtlPath -o $txt 2>&1 | Select-Object -First 10 | ForEach-Object { Write-Host ("    " + $_) }
        if (Test-Path $txt) {
            Write-Ok ("文本: " + $txt + "  (" + (Format-Bytes (Get-Item $txt).Length) + ")")
            Write-Host "    用记事本/VS Code 打开, 搜 'VirtualAlloc' 或你的函数名"
        } else {
            Write-Warn "tracefmt 没产出文本 (ETL 里可能全是 GUID 事件, 需要 -i 提供镜像与 PDB)"
        }
        & $TraceFmt $EtlPath -o $csv -csv -csvheader 2>&1 | Out-Null
        if (Test-Path $csv) {
            Write-Ok ("CSV : " + $csv + "  (" + (Format-Bytes (Get-Item $csv).Length) + ")")
            Write-Host "    CSV 里按 Stack 字段聚合就能得到调用点排名"
        }
    }

    if ($TraceRpt) {
        $csv2 = Join-Path $OutDir ($stem + "_tracerpt.csv")
        Write-Step ("tracerpt: " + $TraceRpt)
        & $TraceRpt $EtlPath -o $csv2 -of CSV -y 2>&1 | Select-Object -First 8 | ForEach-Object { Write-Host ("    " + $_) }
        if (Test-Path $csv2) {
            Write-Ok ("CSV : " + $csv2 + "  (" + (Format-Bytes (Get-Item $csv2).Length) + ")")
        }
    }

    Write-Host ""
    Write-Host "判读要点:" -ForegroundColor Cyan
    Write-Host "  * 有 WPA 的话直接用 WPA 打开 ETL: 内存 -> VirtualAlloc 分配, 按调用栈分组"
    Write-Host "  * 没有 WPA 就用上面的 CSV 做事件平铺统计"
    Write-Host "  * ⚠️【本机实测纠正】别指望在 tracerpt/tracefmt 转出来的 CSV 里按 Stack 聚合:"
    Write-Host "    现代内核内存事件(Microsoft-Windows-Kernel-Memory)的字段与栈解不开, User Data 只剩 DataSize=N"
    Write-Host "    要还原调用栈只能用 WPA / PerfView GUI, 或自己写 TraceEvent 解析器"
    Write-Host "  * ETL 里如果没有调用栈, 说明采集时没开 StackWalk, 换 profile 或用自定义 wprp"
}

$wpr = Find-Tool 'wpr.exe'
if (-not $wpr) { Write-Err "找不到 wpr.exe"; exit 1 }

# 找 tracefmt / tracelog / tracerpt
$tracefmt = Find-Tool 'tracefmt.exe'
$tracelog = Find-Tool 'tracelog.exe'
$tracerpt = Find-Tool 'tracerpt.exe'
if (-not $tracefmt) {
    # Kits 的 bin 目录下混着 'x64' 这类架构目录, 不能直接对目录名做 [version] 转换,
    # 必须由 Find-KitTool 先过滤出版本目录再排序。
    if (-not $tracefmt) { $tracefmt = Find-KitTool 'tracefmt.exe' }
    if (-not $tracelog) { $tracelog = Find-KitTool 'tracelog.exe' }
}

if (-not $OutDir) { $OutDir = New-ResultDir 'wpr' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'

# ---------------- 只做转换 ----------------
if ($ConvertOnly) {
    if (-not $Etl) { Write-Err "-ConvertOnly 需要 -Etl"; exit 1 }
    Convert-Etl -EtlPath $Etl -OutDir $OutDir -TraceFmt $tracefmt -TraceRpt $tracerpt
    exit 0
}

# ---------------- 采集 ----------------
if (-not (Test-Admin)) {
    Write-Err "WPR 采集需要管理员权限"
    Write-Err "本机实测: 非管理员下 'wpr -start Heap' 返回 0x80070005, 'GeneralProfile' 返回 0xc5585011"
    exit 2
}

Write-Step "wpr     : $wpr"
Write-Step "profile : $Profile"
Write-Step "输出目录: $OutDir"

$etl = Join-Path $OutDir ("trace_" + $Profile + "_" + $stamp + ".etl")

Write-Step "启动采集 (filemode)"
& $wpr -cancel 2>&1 | Out-Null
& $wpr -start $Profile -filemode
if ($LASTEXITCODE -ne 0) {
    Write-Err ("wpr -start 返回 " + $LASTEXITCODE)
    Write-Err "把错误码记下来: 0x80070005 = 权限不足; 0xc5585011 = 配置不可用"
    exit 3
}
Write-Ok "采集已开始"

$started = $null
if ($TargetExe -and (Test-Path $TargetExe)) {
    Write-Step ("启动目标 " + $TargetExe)
    if ($ExeArgs.Count -gt 0) {
        $started = Start-Process -FilePath (Resolve-Path $TargetExe).Path -ArgumentList $ExeArgs -PassThru
    } else {
        $started = Start-Process -FilePath (Resolve-Path $TargetExe).Path -PassThru
    }
    Write-Ok ("PID = " + $started.Id)
}

Write-Step ("采集 " + $DurationSec + " 秒")
for ($i = 1; $i -le $DurationSec; $i++) {
    Start-Sleep -Seconds 1
    if ($i % 5 -eq 0) { Write-Host ("    ..." + $i + "s") }
}

Write-Step "停止采集并保存 ETL"
& $wpr -stop $etl
if ($LASTEXITCODE -ne 0) {
    Write-Err ("wpr -stop 返回 " + $LASTEXITCODE)
    exit 4
}
if (-not (Test-Path $etl)) { Write-Err "ETL 没生成"; exit 5 }
Write-Ok ("ETL: " + $etl + "  (" + (Format-Bytes (Get-Item $etl).Length) + ")")

if ($started) { Stop-TargetProcess -TargetPid $started.Id -Force }

Convert-Etl -EtlPath $etl -OutDir $OutDir -TraceFmt $tracefmt -TraceRpt $tracerpt
