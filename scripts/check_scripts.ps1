# =============================================================================
# check_scripts.ps1 —— 静态语法检查 (PowerShell + Python)
#
# Windows PowerShell 5.1 读无 BOM 的 UTF-8 脚本时会按 ANSI 解码, 中文注释
# 里的字节可能造成续行, 把后面的语句吞掉 —— 表现为"莫名其妙的语法错误"
# 或者"$env:PATH = ..." 之类的行莫名消失。所以这个脚本顺便检查 BOM。
#
# 用法:
#   powershell -ExecutionPolicy Bypass -File scripts\check_scripts.ps1
# =============================================================================
param(
    [switch]$SkipBomCheck
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$failed = 0

Write-Host "=== PowerShell 语法检查 ===" -ForegroundColor Cyan
$ps1 = Get-ChildItem $root -Recurse -Include '*.ps1' -File -ErrorAction SilentlyContinue |
       Where-Object { $_.FullName -notmatch '\\tools\\thirdparty\\' -and
                      $_.FullName -notmatch '\\build\\' }
foreach ($f in $ps1) {
    $errors = $null
    $tokens = $null
    [void][System.Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$tokens, [ref]$errors)
    $rel = $f.FullName.Substring($root.Length + 1)

    $bomNote = ""
    if (-not $SkipBomCheck) {
        $bytes = [IO.File]::ReadAllBytes($f.FullName)
        $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
        $hasChinese = $false
        $text = [IO.File]::ReadAllText($f.FullName)
        if ($text -match '[\u4e00-\u9fff]') { $hasChinese = $true }
        if ($hasChinese -and -not $hasBom) {
            $bomNote = "  <== 缺 BOM! (含中文, PS5.1 会按 GBK 读)"
            $failed++
        }
    }

    if ($errors -and $errors.Count -gt 0) {
        $failed++
        Write-Host ("[X] " + $rel) -ForegroundColor Red
        foreach ($e in $errors) {
            Write-Host ("      行 " + $e.Extent.StartLineNumber + ": " + $e.Message)
        }
    } else {
        Write-Host ("[OK] " + $rel + $bomNote) -ForegroundColor Green
    }
}

Write-Host ""
Write-Host "=== Python 语法检查 ===" -ForegroundColor Cyan
$py = Get-Command python -ErrorAction SilentlyContinue
if (-not $py) {
    Write-Warn "没找到 python, 跳过"
} else {
    $pys = Get-ChildItem $root -Recurse -Include '*.py' -File -ErrorAction SilentlyContinue |
           Where-Object { $_.FullName -notmatch '\\tools\\thirdparty\\' -and
                          $_.FullName -notmatch '\\build\\' -and
                          $_.FullName -notmatch '__pycache__' }
    foreach ($f in $pys) {
        $rel = $f.FullName.Substring($root.Length + 1)
        & python -m py_compile $f.FullName
        if ($LASTEXITCODE -eq 0) {
            Write-Host ("[OK] " + $rel) -ForegroundColor Green
        } else {
            $failed++
            Write-Host ("[X] " + $rel) -ForegroundColor Red
        }
    }
}

Write-Host ""
if ($failed -eq 0) {
    Write-Host "全部通过" -ForegroundColor Green
} else {
    Write-Host ("有问题: " + $failed + " 处") -ForegroundColor Red
}
exit $failed
