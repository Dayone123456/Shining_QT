# =============================================================================
# 03_vmmap_diff.ps1 —— VMMap 无头快照 + 差分 (P1)
#
# VMMap 官方命令行 (取自 Vmmap.chm / Command Line Options):
#     vmmap [-64] [-p <pid or process name> [outputfile]] [-o inputfile]
# 指定 outputfile 时, VMMap 扫描完目标就退出 —— 所以可以完全无头跑。
# 扩展名决定输出格式: 不带扩展名 -> .mmp (原生, 可回读做 Show Changes);
#                   .csv -> CSV (本脚本用这个, 便于做文本差分);
#                   其它 -> .txt
#
# 首次运行需要 -accepteula (EULA 接受标记会写进 HKCU)。
# VMMap 不需要管理员, 同用户进程即可。
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -TargetExe .\build\bin\multipage_harness.exe -DurationSec 20
#   powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -TargetPid 12345 -DurationSec 20
#   powershell -ExecutionPolicy Bypass -File scripts\tools\03_vmmap_diff.ps1 -DiffOnly -SnapA a.csv -SnapB b.csv
# =============================================================================
param(
    [string]$TargetExe = "",
    [int]$TargetPid = 0,
    [string]$ProcessName = "",
    [int]$DurationSec = 20,
    [string]$OutDir = "",
    [string]$SnapA = "",
    [string]$SnapB = "",
    [switch]$DiffOnly
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '_common.ps1')

$vmmap = Find-Tool 'vmmap.exe'
if (-not $vmmap) { $vmmap = Find-Tool 'vmmap64.exe' }
if (-not $vmmap) {
    Write-Err "找不到 vmmap.exe, 需要先跑 tools\setup\fetch_tools.ps1 抓 Sysinternals"
    Write-Err "参考 docs/runbooks/03-vmmap-snapshot-diff.md"
    exit 1
}
if (-not $OutDir) { $OutDir = New-ResultDir 'vmmap' }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$stamp = Get-Date -Format 'yyyyMMdd_HHmmss'

function Take-Snapshot {
    param([int]$TargetPid, [string]$Path)
    Write-Step ("VMMap 扫描 PID " + $TargetPid + " -> " + $Path)
    & $vmmap -accepteula -p $TargetPid $Path 2>&1 | Select-Object -First 6 | ForEach-Object { Write-Host ("    " + $_) }
    if (-not (Test-Path $Path)) {
        Write-Err "快照没生成: $Path"
        return $false
    }
    Write-Ok ("快照: " + $Path + "  (" + (Format-Bytes (Get-Item $Path).Length) + ")")
    return $true
}

# ---------------- 只做差分 ----------------
if ($DiffOnly) {
    if (-not $SnapA -or -not $SnapB) { Write-Err "-DiffOnly 需要 -SnapA 与 -SnapB"; exit 1 }
    $md = Join-Path $OutDir ("vmmap_diff_" + $stamp + ".md")
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) { Write-Err "没找到 python"; exit 2 }
    & python (Join-Path (Get-RepoRoot) 'scripts\tools\vmmap_diff.py') $SnapA $SnapB --md $md --top 30
    exit 0
}

# ---------------- 采两份快照 ----------------
$started = $null
if ($TargetPid -gt 0) {
    $pid0 = $TargetPid
    Write-Step "附加到已有进程 PID $pid0"
} else {
    if (-not $TargetExe) { $TargetExe = Join-Path (Get-RepoRoot) 'build\bin\multipage_harness.exe' }
    if (-not (Test-Path $TargetExe)) { Write-Err "找不到 $TargetExe"; exit 1 }
    $exe = (Resolve-Path $TargetExe).Path
    Write-Step ("启动 " + $exe)
    $started = Start-Process -FilePath $exe -PassThru
    $pid0 = $started.Id
    Start-Sleep -Seconds 2
    Write-Ok ("PID = " + $pid0)
}
$pid0 = Resolve-TargetPid -TargetPid $pid0 -ProcessName $ProcessName

$csvA = Join-Path $OutDir ("snapA_" + $stamp + ".csv")
$csvB = Join-Path $OutDir ("snapB_" + $stamp + ".csv")

if (-not (Take-Snapshot -TargetPid $pid0 -Path $csvA)) { exit 3 }

Write-Step ("等待 " + $DurationSec + " 秒")
$commit0 = Get-ProcessCommit -TargetPid $pid0
for ($i = 1; $i -le $DurationSec; $i++) {
    Start-Sleep -Seconds 1
    if ($i % 5 -eq 0) {
        $c = Get-ProcessCommit -TargetPid $pid0
        Write-Host ("    ..." + $i + "s 提交 " + (Format-Bytes $c))
    }
}
$commit1 = Get-ProcessCommit -TargetPid $pid0
if ($commit0 -gt 0 -and $commit1 -gt 0) {
    Write-Step ("期间提交量: " + (Format-Bytes $commit0) + " -> " + (Format-Bytes $commit1) +
                " (净增 " + (Format-Bytes ($commit1 - $commit0)) + ")")
}

if (-not (Take-Snapshot -TargetPid $pid0 -Path $csvB)) { exit 4 }
if ($started) { Stop-TargetProcess -TargetPid $pid0 -Force }

# ---------------- 差分 ----------------
Write-Step "对比两份快照"
$md = Join-Path $OutDir ("vmmap_diff_" + $stamp + ".md")
$python = Get-Command python -ErrorAction SilentlyContinue
if (-not $python) {
    Write-Warn "没找到 python, 跳过自动差分, 请人工对比 $csvA 与 $csvB"
    exit 0
}
& python (Join-Path (Get-RepoRoot) 'scripts\tools\vmmap_diff.py') $csvA $csvB --md $md --top 30
if (Test-Path $md) {
    Write-Ok ("报表: " + $md)
    Get-Content $md -TotalCount 45 -Encoding UTF8 | ForEach-Object { Write-Host $_ }
}
