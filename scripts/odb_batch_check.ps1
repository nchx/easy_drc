# ============================================================================
# odb_batch_check.ps1 — 批量 ODB++ 导入验收
#
# 遍历 D:\data\ODB++ 的目录/归档样本，调用 easydrc_odb_inspect 并汇总
# ok/features/entities/symbols/unknown/objects/missing/rotated_pads。
# 每个样本的完整日志（含每层对象数/缺失数）保存在输出目录。
#
# 用法:
#   .\scripts\odb_batch_check.ps1
#   .\scripts\odb_batch_check.ps1 -DataRoot D:\data\ODB++ -Configuration Release
# ============================================================================

[CmdletBinding()]
param(
    [string]$DataRoot = "D:\data\ODB++",
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$OutDir = "",
    [string[]]$Include = @()
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Inspect = Join-Path $RepoRoot "build\msvc-release\tools\$Configuration\easydrc_odb_inspect.exe"
if ($Configuration -eq "Debug") {
    $Inspect = Join-Path $RepoRoot "build\msvc-debug\tools\$Configuration\easydrc_odb_inspect.exe"
}
if (-not (Test-Path $Inspect)) {
    throw "缺少诊断工具：$Inspect；先运行 .\scripts\dev.ps1 -Configuration $Configuration -Task Build"
}
if (-not $OutDir) {
    $OutDir = Join-Path $RepoRoot "build\validation\odb_batch_$($Configuration.ToLower())"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$TempRoot = Join-Path $RepoRoot "build\temp"
New-Item -ItemType Directory -Force -Path $TempRoot | Out-Null
$env:TEMP = $TempRoot
$env:TMP = $TempRoot
$env:TMPDIR = $TempRoot

# 第 7 节验收样本；目录与归档都必须覆盖。
$Samples = @(
    @{ Name = "demo2"; Entry = "demo2"; Kind = "directory" },
    @{ Name = "demo2.tgz"; Entry = "demo2.tgz"; Kind = "archive" },
    @{ Name = "fpga_logic_pi"; Entry = "fpga_logic_pi"; Kind = "directory" },
    @{ Name = "fpga_logic_pi.tgz"; Entry = "fpga_logic_pi.tgz"; Kind = "archive" },
    @{ Name = "hqv6s_gf_vup_gcv02_05141330"; Entry = "hqv6s_gf_vup_gcv02_05141330"; Kind = "directory" },
    @{ Name = "HQV6S_GF_VUP_GCV02-05141330.tgz"; Entry = "HQV6S_GF_VUP_GCV02-05141330.tgz"; Kind = "archive" },
    @{ Name = "layout_eval_routed"; Entry = "layout_eval_routed"; Kind = "directory" },
    @{ Name = "Layout_Eval_Routed.tgz"; Entry = "Layout_Eval_Routed.tgz"; Kind = "archive" },
    @{ Name = "LDO"; Entry = "LDO"; Kind = "directory" },
    @{ Name = "odb++_pcb_LDO.tgz"; Entry = "odb++_pcb_LDO.tgz"; Kind = "archive" },
    @{ Name = "odb++_pcb_ldo"; Entry = "odb++_pcb_ldo"; Kind = "directory" },
    @{ Name = "pads_with_cam"; Entry = "pads_with_cam"; Kind = "directory" },
    @{ Name = "pads_with_cam.tgz"; Entry = "pads_with_cam.tgz"; Kind = "archive" },
    @{ Name = "rk3368_v1_0"; Entry = "rk3368_v1_0"; Kind = "directory" },
    @{ Name = "rk3368_v1_0.tar"; Entry = "rk3368_v1_0.tar"; Kind = "archive" },
    @{ Name = "sailwind_nbiot-1"; Entry = "sailwind_nbiot-1"; Kind = "directory" },
    @{ Name = "sailwind_nbiot-1.tgz"; Entry = "sailwind_nbiot-1.tgz"; Kind = "archive" },
    @{ Name = "odb++_pcb_2026-11-19 (1).tgz"; Entry = "odb++_pcb_2026-11-19 (1).tgz"; Kind = "archive" },
    @{ Name = "ZYNQ7035 internal tgz"; Entry = "ZYNQ7035\odb++_pcb_2026-11-30.tgz"; Kind = "archive" }
)

if ($Include.Count -gt 0) {
    $Samples = $Samples | Where-Object { $Include -contains $_.Name -or $Include -contains $_.Entry }
}

$Rows = @()
$Failed = @()

foreach ($sample in $Samples) {
    $source = Join-Path $DataRoot $sample.Entry
    $safeName = ($sample.Name -replace '[\\/:*?"<>|]', '_')
    $log = Join-Path $OutDir ($safeName + ".log")

    Write-Host "== $($sample.Name) [$($sample.Kind)]"
    if (-not (Test-Path -LiteralPath $source)) {
        Write-Host "   MISSING: $source"
        $Failed += $sample.Name
        $Rows += [pscustomobject]@{
            name = $sample.Name; kind = $sample.Kind; ok = 0
            features = 0; entities = 0; symbols = 0; unknown = 0
            objects = 0; missing = 0; rotated_pads = 0
        }
        continue
    }

    & $Inspect $source *> $log
    $exitCode = $LASTEXITCODE
    $summary = Select-String -Path $log -Pattern '^summary ' | Select-Object -First 1
    if (-not $summary) {
        Write-Host "   FAILED (exit=$exitCode): no summary"
        $Failed += $sample.Name
        $Rows += [pscustomobject]@{
            name = $sample.Name; kind = $sample.Kind; ok = 0
            features = 0; entities = 0; symbols = 0; unknown = 0
            objects = 0; missing = 0; rotated_pads = 0
        }
        continue
    }

    $fields = @{}
    foreach ($match in [regex]::Matches($summary.Line, '(\w+)=([0-9]+)')) {
        $fields[$match.Groups[1].Value] = [int64]$match.Groups[2].Value
    }
    $row = [pscustomobject]@{
        name = $sample.Name
        kind = $sample.Kind
        ok = [int]$fields["ok"]
        features = $fields["features"]
        entities = $fields["entities"]
        symbols = $fields["symbols"]
        unknown = $fields["unknown"]
        objects = $fields["objects"]
        missing = $fields["missing"]
        rotated_pads = $fields["rotated_pads"]
    }
    $Rows += $row
    Write-Host ("   ok={0} features={1} entities={2} symbols={3} unknown={4} objects={5} missing={6} rotated_pads={7}" -f `
        $row.ok, $row.features, $row.entities, $row.symbols, $row.unknown, $row.objects, $row.missing, $row.rotated_pads)
    if ($exitCode -ne 0 -or $row.ok -ne 1 -or $row.missing -ne 0) {
        $Failed += $sample.Name
    }
}

$csv = Join-Path $OutDir "summary.csv"
$Rows | Export-Csv -Encoding UTF8 -Path $csv
Write-Host "CSV: $csv"
Write-Host "Logs: $OutDir"

if ($Failed.Count -gt 0) {
    throw "ODB++ 批量验收失败：$($Failed -join ', ')"
}
