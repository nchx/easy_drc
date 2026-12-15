# ============================================================================
# odb_render_check.ps1 — 批量 GUI 渲染截图
#
# 对第 7 节全部真实 job 生成默认视图截图；关键样本额外抓取指定层。
# 需要图形会话，按仓库约定使用 escalated/GUI 权限运行。
#
# 用法:
#   .\scripts\odb_render_check.ps1
#   .\scripts\odb_render_check.ps1 -Include rk3368_v1_0 -Configuration Release
# ============================================================================

[CmdletBinding()]
param(
    [string]$DataRoot = "D:\data\ODB++",
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$OutDir = "",
    [string[]]$Include = @(),
    [string]$Size = "1600x930",
    [int]$TimeoutSec = 90
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Preset = if ($Configuration -eq "Debug") { "msvc-debug" } else { "msvc-release" }
$AppDir = Join-Path $RepoRoot "build\$Preset\src\app\$Configuration"
$Exe = Join-Path $AppDir "easy_drc.exe"
if (-not (Test-Path $Exe)) {
    throw "缺少 easy_drc.exe：$Exe；先运行 .\scripts\dev.ps1 -Configuration $Configuration -Task Build"
}
if (-not $OutDir) {
    $OutDir = Join-Path $RepoRoot "build\validation\screens_$($Configuration.ToLower())"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$TempRoot = Join-Path $RepoRoot "build\temp"
New-Item -ItemType Directory -Force -Path $TempRoot | Out-Null
$env:TEMP = $TempRoot
$env:TMP = $TempRoot
$env:TMPDIR = $TempRoot

# 默认视图覆盖全部验收样本。
$Jobs = @(
    @{ Name = "demo2"; Entry = "demo2" },
    @{ Name = "demo2.tgz"; Entry = "demo2.tgz" },
    @{ Name = "fpga_logic_pi"; Entry = "fpga_logic_pi" },
    @{ Name = "fpga_logic_pi.tgz"; Entry = "fpga_logic_pi.tgz" },
    @{ Name = "hqv6s_gf_vup_gcv02_05141330"; Entry = "hqv6s_gf_vup_gcv02_05141330" },
    @{ Name = "HQV6S_GF_VUP_GCV02-05141330.tgz"; Entry = "HQV6S_GF_VUP_GCV02-05141330.tgz" },
    @{ Name = "layout_eval_routed"; Entry = "layout_eval_routed" },
    @{ Name = "Layout_Eval_Routed.tgz"; Entry = "Layout_Eval_Routed.tgz" },
    @{ Name = "LDO"; Entry = "LDO" },
    @{ Name = "odb++_pcb_LDO.tgz"; Entry = "odb++_pcb_LDO.tgz" },
    @{ Name = "odb++_pcb_ldo"; Entry = "odb++_pcb_ldo" },
    @{ Name = "pads_with_cam"; Entry = "pads_with_cam" },
    @{ Name = "pads_with_cam.tgz"; Entry = "pads_with_cam.tgz" },
    @{ Name = "rk3368_v1_0"; Entry = "rk3368_v1_0" },
    @{ Name = "rk3368_v1_0.tar"; Entry = "rk3368_v1_0.tar" },
    @{ Name = "sailwind_nbiot-1"; Entry = "sailwind_nbiot-1" },
    @{ Name = "sailwind_nbiot-1.tgz"; Entry = "sailwind_nbiot-1.tgz" },
    @{ Name = "odb++_pcb_2026-11-19 (1).tgz"; Entry = "odb++_pcb_2026-11-19 (1).tgz" },
    @{ Name = "ZYNQ7035 internal tgz"; Entry = "ZYNQ7035\odb++_pcb_2026-11-30.tgz" }
)

# 关键样本的额外层截图。
$LayerShots = @(
    @{ Job = "rk3368_v1_0"; Layer = "TOP"; File = "rk3368_v1_0_TOP.png" },
    @{ Job = "rk3368_v1_0"; Layer = "DRILL.DOC"; File = "rk3368_v1_0_DRILL_DOC.png" },
    @{ Job = "hqv6s_gf_vup_gcv02_05141330"; Layer = "ART01"; File = "hqv6s_ART01.png" },
    @{ Job = "layout_eval_routed"; Layer = "top"; File = "layout_eval_routed_top.png" }
)

if ($Include.Count -gt 0) {
    $Jobs = $Jobs | Where-Object { $Include -contains $_.Name -or $Include -contains $_.Entry }
    $LayerShots = $LayerShots | Where-Object { $Include -contains $_.Job }
}

$Failed = @()
$Results = @()

function Quote-Argument {
    param([string]$Value)
    if ($Value -match '[\s"]') {
        return '"' + ($Value -replace '"', '\"') + '"'
    }
    return $Value
}

function Invoke-Screenshot {
    param([string]$Source, [string]$File, [string[]]$Extra = @())
    $fullFile = Join-Path $OutDir $File
    Remove-Item -LiteralPath $fullFile -ErrorAction SilentlyContinue
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $arguments = @($Source, "--panel", "图层", "--size", $Size, "--screenshot", $fullFile) + $Extra
    $psi.Arguments = ($arguments | ForEach-Object { Quote-Argument $_ }) -join ' '
    $psi.WorkingDirectory = $RepoRoot
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($psi)
    $finished = $process.WaitForExit($TimeoutSec * 1000)
    if (-not $finished) {
        try { $process.Kill() } catch {}
        return @{ Ok = $false; Detail = "timeout ${TimeoutSec}s"; File = $fullFile }
    }
    $stderr = $process.StandardError.ReadToEnd()
    if ($process.ExitCode -ne 0) {
        return @{ Ok = $false; Detail = "exit=$($process.ExitCode) $stderr"; File = $fullFile }
    }
    $image = Get-Item -LiteralPath $fullFile -ErrorAction SilentlyContinue
    if (-not $image -or $image.Length -le 0) {
        return @{ Ok = $false; Detail = "screenshot missing"; File = $fullFile }
    }
    return @{ Ok = $true; Detail = "$($image.Length) bytes"; File = $fullFile }
}

foreach ($job in $Jobs) {
    $source = Join-Path $DataRoot $job.Entry
    if (-not (Test-Path -LiteralPath $source)) {
        Write-Host "== $($job.Name): MISSING $source"
        $Failed += $job.Name
        continue
    }
    $file = (($job.Name -replace '[\\/:*?"<>|]', '_') + ".png")
    Write-Host "== $($job.Name) -> $file"
    $result = Invoke-Screenshot -Source $source -File $file
    $Results += [pscustomobject]@{ name = $job.Name; file = $file; ok = [int]$result.Ok; detail = $result.Detail }
    Write-Host "   $(if ($result.Ok) { 'ok' } else { 'FAILED' }) $($result.Detail)"
    if (-not $result.Ok) { $Failed += $job.Name }
}

foreach ($shot in $LayerShots) {
    $job = $Jobs | Where-Object { $_.Name -eq $shot.Job } | Select-Object -First 1
    if (-not $job) { continue }
    $source = Join-Path $DataRoot $job.Entry
    if (-not (Test-Path -LiteralPath $source)) { continue }
    Write-Host "== $($shot.Job) layer $($shot.Layer) -> $($shot.File)"
    $result = Invoke-Screenshot -Source $source -File $shot.File -Extra @("--layer", $shot.Layer)
    $Results += [pscustomobject]@{ name = "$($shot.Job) [$($shot.Layer)]"; file = $shot.File; ok = [int]$result.Ok; detail = $result.Detail }
    Write-Host "   $(if ($result.Ok) { 'ok' } else { 'FAILED' }) $($result.Detail)"
    if (-not $result.Ok) { $Failed += "$($shot.Job) [$($shot.Layer)]" }
}

$csv = Join-Path $OutDir "screens.csv"
$Results | Export-Csv -Encoding UTF8 -Path $csv
Write-Host "Screenshots: $OutDir"
Write-Host "CSV: $csv"

if ($Failed.Count -gt 0) {
    throw "渲染截图失败：$($Failed -join ', ')"
}
