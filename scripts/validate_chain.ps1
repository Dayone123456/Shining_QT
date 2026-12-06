# =============================================================================
# validate_chain.ps1 —— 端到端验证脚本
#
#   1) 启动多页面 harness (故意泄漏, 模拟"1G 提交量不知道谁分配的")
#   2) 运行期间用 memvad 连续采 VAD 快照 (地址视角)
#   3) 首尾快照做差分 (哪块地址涨了)
#   4) memtrack 给出"这块内存是谁分配的"(调用栈视角)
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\validate_chain.ps1
#   powershell -ExecutionPolicy Bypass -File scripts\validate_chain.ps1 -Mode component -Steps 8
# =============================================================================
param(
    [ValidateSet('none', 'image', 'component', 'object', 'window')]
    [string]$Mode = 'image',
    [int]$Steps = 16,
    [int]$IntervalMs = 600,
    [int]$AllocMinBytes = 16777216,
    [string]$OutDir = 'results\chain',
    [string]$BinDir = 'build\bin',
    [string]$QtBin = 'D:\Qt\6.8.3\msvc2022_64\bin'
)

$ErrorActionPreference = 'Stop'
try { [Console]::OutputEncoding = [System.Text.Encoding]::UTF8 } catch { }
$root = Split-Path -Parent $PSScriptRoot
Set-Location $root
$outFull = Join-Path $root $OutDir
New-Item -ItemType Directory -Force -Path $outFull | Out-Null

$pages = @('home', 'list', 'gallery', 'heavy')
$script = @()
for ($i = 0; $i -lt $Steps; $i++) { $script += $pages[$i % $pages.Count] }
$scriptStr = $script -join ','

Write-Host "== 启动 harness (leak-mode=$Mode, 步数=$Steps) ==" -ForegroundColor Cyan
$harnessArgs = @(
    '--leak-mode', $Mode,
    '--script', $scriptStr,
    '--interval-ms', "$IntervalMs",
    '--json', "$OutDir\harness_$Mode.json",
    '--alloc-trace',
    '--alloc-out', "$OutDir\memtrack_$Mode.json",
    '--alloc-min-bytes', "$AllocMinBytes"
)
$exe = Join-Path $root "$BinDir\multipage_harness.exe"
# Qt 运行库必须在 PATH 里, 否则子进程会以 STATUS_DLL_NOT_FOUND 退出
if (Test-Path $QtBin) { $env:PATH = $QtBin + ';' + $env:PATH }
$proc = Start-Process -FilePath $exe -ArgumentList $harnessArgs -PassThru -NoNewWindow -RedirectStandardOutput "$OutDir\harness_$Mode.log" -RedirectStandardError "$OutDir\harness_$Mode.err"
Write-Host "   PID = $($proc.Id)"
Write-Host "   exe = $exe"
Write-Host "   PATH head = $($env:PATH.Substring(0, [Math]::Min(60, $env:PATH.Length)))"

Start-Sleep -Milliseconds 1200

$watchCount = [Math]::Max(4, [int]($Steps * $IntervalMs / 900))
Write-Host "== memvad 守望 $watchCount 次 (地址快照) ==" -ForegroundColor Cyan
& (Join-Path $root "$BinDir\memvad.exe") --pid $proc.Id --watch $watchCount --interval-ms 900 --json "$OutDir\vad_$Mode.json" --text "$OutDir\vad_$Mode.txt" --top 15

Wait-Process -Id $proc.Id -ErrorAction SilentlyContinue
Write-Host "== harness 结束 ==" -ForegroundColor Cyan

$first = Join-Path $OutDir ("vad_{0}_00.json" -f $Mode)
$last = Join-Path $OutDir ("vad_{0}_{1:d2}.json" -f $Mode, ($watchCount - 1))
if ((Test-Path $first) -and (Test-Path $last)) {
    Write-Host ""
    Write-Host "==================== VAD 差分 (地址视角) ====================" -ForegroundColor Yellow
    & (Join-Path $root "$BinDir\memvad.exe") --diff $first $last
}

$track = Join-Path $OutDir ("memtrack_{0}.json.txt" -f $Mode)
if (Test-Path $track) {
    Write-Host ""
    Write-Host "==================== memtrack 归因 (调用栈视角) ====================" -ForegroundColor Yellow
    # memtrack 的 txt 是 UTF-8, 必须显式指定编码, 否则按 GBK 读出来是乱码
    Get-Content $track -TotalCount 40 -Encoding UTF8
}
Write-Host ""
Write-Host "产物目录: $outFull" -ForegroundColor Green
