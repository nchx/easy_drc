# ============================================================================
# dev.ps1 — 统一构建 / 测试 / 启动入口
#
# 只使用两个 preset：msvc-debug、msvc-release。
# 用法:
#   .\scripts\dev.ps1 -Configuration Release -Task Build
#   .\scripts\dev.ps1 -Configuration Release -Task Test
#   .\scripts\dev.ps1 -Configuration Release -Task Run
#   .\scripts\dev.ps1 -Configuration Release -Task Smoke
#
# Codex 默认沙箱中，vcpkg 配置会因写 buildtrees 失败，GUI 启动会挂起；
# Configure/Build/Test/Run/Smoke 都应使用 escalated 权限。
# ============================================================================

[CmdletBinding()]
param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",

    [ValidateSet("Configure", "Build", "Test", "Run", "Smoke")]
    [string]$Task = "Build",

    [string]$Target = "easy_drc",

    [string[]]$AppArguments = @(),

    [string]$Screenshot = "",

    [int]$TimeoutSec = 30
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$Preset = "msvc-release"
if ($Configuration -eq "Debug") {
    $Preset = "msvc-debug"
}
$BuildDir = Join-Path $RepoRoot "build\$Preset"
$AppDir = Join-Path $BuildDir "src\app\$Configuration"
$Exe = Join-Path $AppDir "easy_drc.exe"
$RuntimeTemp = Join-Path $BuildDir "temp"
New-Item -ItemType Directory -Force -Path $RuntimeTemp | Out-Null
$env:TEMP = $RuntimeTemp
$env:TMP = $RuntimeTemp
$env:TMPDIR = $RuntimeTemp
$RuntimeLoadFailure = -1073741502

function Test-RuntimeLoadFailure {
    param([int]$ExitCode)
    if ($ExitCode -eq $RuntimeLoadFailure) {
        throw "运行库加载失败（0xC0000142）。Codex 默认沙箱会阻止 KLayout/ODB 核心 DLL 初始化；" +
              "请在 escalated/GUI 权限下重新运行，不要通过修改 PATH 规避。"
    }
}

function Invoke-Checked {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$CmdArgs = @()
    )
    & $FilePath @CmdArgs
    $exitCode = $LASTEXITCODE
    Test-RuntimeLoadFailure $exitCode
    if ($exitCode -ne 0) {
        throw "$FilePath failed with exit code $exitCode ($($CmdArgs -join ' '))"
    }
}

function Quote-Argument {
    param([string]$Value)
    if ($Value -match '[\s"]') {
        return '"' + ($Value -replace '"', '\"') + '"'
    }
    return $Value
}

function Join-Arguments {
    param([string[]]$Values)
    return (($Values | ForEach-Object { Quote-Argument $_ }) -join ' ')
}

function Assert-Prerequisites {
    $klayoutConfig = Join-Path $RepoRoot "build\sdk\klayout\$Configuration\lib\cmake\KLayout\KLayoutConfig.cmake"
    if (-not (Test-Path $klayoutConfig)) {
        throw "缺少 $Configuration KLayout SDK：$klayoutConfig`n先运行 .\scripts\build_klayout_sdk.ps1 -Configuration $Configuration"
    }
}

function Invoke-Configure {
    Assert-Prerequisites
    Invoke-Checked "cmake" @("--preset", $Preset)
}

function Invoke-Build {
    param([string]$BuildTarget = "")
    $buildArgs = @("--build", "--preset", $Preset)
    if ($BuildTarget) {
        $buildArgs += @("--target", $BuildTarget)
    }
    Invoke-Checked "cmake" $buildArgs
}

function Assert-QtDeployed {
    $required = @(
        "Qt6Core.dll",
        "Qt6Gui.dll",
        "Qt6Qml.dll",
        "Qt6Quick.dll",
        "Qt6QuickControls2.dll",
        "Qt6QuickLayouts.dll",
        "Qt6QuickDialogs2.dll"
    )
    foreach ($name in $required) {
        $debugName = [System.IO.Path]::GetFileNameWithoutExtension($name) + "d.dll"
        $candidate = @($name, $debugName) |
            ForEach-Object { Join-Path $AppDir $_ } |
            Where-Object { Test-Path $_ } |
            Select-Object -First 1
        if (-not $candidate) {
            throw "Qt 运行库未部署到 ${AppDir}：缺少 $name；重新执行 -Task Build。"
        }
    }
    $qwindows = @("qwindows.dll", "qwindowsd.dll") |
        ForEach-Object { Join-Path $AppDir "platforms\$_" } |
        Where-Object { Test-Path $_ } |
        Select-Object -First 1
    if (-not $qwindows) {
        throw "Qt 运行库未部署到 $AppDir；重新执行 -Task Build，确认 windeployqt 成功。"
    }
    $controls = Join-Path $AppDir "qml\QtQuick\Controls\Basic\qmldir"
    if (-not (Test-Path $controls)) {
        throw "Qt Quick Controls 未部署到 $AppDir；重新执行 -Task Build，确认 windeployqt 成功。"
    }
    $dialogs = Join-Path $AppDir "qml\QtQuick\Dialogs\qmldir"
    if (-not (Test-Path $dialogs)) {
        throw "Qt Quick Dialogs 未部署到 $AppDir；重新执行 -Task Build，确认 windeployqt 成功。"
    }
}

function Assert-TestRuntime {
    $probe = Join-Path $BuildDir "tests\$Configuration\db_tests.exe"
    if (-not (Test-Path $probe)) {
        return
    }
    & $probe --gtest_list_tests | Out-Null
    $exitCode = $LASTEXITCODE
    Test-RuntimeLoadFailure $exitCode
    if ($exitCode -ne 0) {
        throw "无法启动 $probe（退出码 $exitCode）"
    }
}

function Start-App {
    param(
        [string[]]$ExtraArgs = @(),
        [bool]$Wait = $false
    )

    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $Exe
    $psi.Arguments = Join-Arguments $ExtraArgs
    $psi.WorkingDirectory = $RepoRoot

    if (-not $Wait) {
        $psi.UseShellExecute = $true
        $process = [System.Diagnostics.Process]::Start($psi)
        if ($process.WaitForExit(1500)) {
            Test-RuntimeLoadFailure $process.ExitCode
            throw "easy_drc 启动后立即退出，退出码 $($process.ExitCode)"
        }
        Write-Host "已启动 easy_drc，PID=$($process.Id)"
        Write-Host "命令: `"$Exe`" $($psi.Arguments)"
        return
    }

    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $process = [System.Diagnostics.Process]::Start($psi)
    $finished = $process.WaitForExit($TimeoutSec * 1000)
    if (-not $finished) {
        try { $process.Kill() } catch {}
        throw "GUI 启动在 $TimeoutSec 秒内未退出。请用 escalated/GUI 权限运行；默认沙箱中 GUI 进程会挂起。"
    }

    $stdout = $process.StandardOutput.ReadToEnd()
    $stderr = $process.StandardError.ReadToEnd()
    if ($stdout) { Write-Host $stdout }
    if ($stderr) { Write-Host $stderr }
    Test-RuntimeLoadFailure $process.ExitCode
    if ($process.ExitCode -ne 0) {
        throw "easy_drc 退出码 $($process.ExitCode)"
    }
}

Push-Location $RepoRoot
try {
    Write-Host "EasyDRC: Task=$Task Configuration=$Configuration Preset=$Preset"

    switch ($Task) {
        "Configure" {
            Invoke-Configure
        }
        "Build" {
            Invoke-Configure
            Invoke-Build $Target
            Write-Host "产物: $Exe"
        }
        "Test" {
            Invoke-Configure
            Invoke-Build ""
            Assert-TestRuntime
            Invoke-Checked "ctest" @("--preset", $Preset, "--output-on-failure")
        }
        "Run" {
            Invoke-Configure
            Invoke-Build "easy_drc"
            Assert-QtDeployed
            Start-App -ExtraArgs $AppArguments -Wait $false
        }
        "Smoke" {
            Invoke-Configure
            Invoke-Build "easy_drc"
            Assert-QtDeployed

            if (-not $Screenshot) {
                $Screenshot = Join-Path $RepoRoot "build\smoke-$($Configuration.ToLower()).png"
            } elseif (-not [System.IO.Path]::IsPathRooted($Screenshot)) {
                $Screenshot = Join-Path $RepoRoot $Screenshot
            }
            Remove-Item -LiteralPath $Screenshot -ErrorAction SilentlyContinue

            $smokeArgs = @("--screenshot", $Screenshot, "--size", "1200x800") + $AppArguments
            Start-App -ExtraArgs $smokeArgs -Wait $true

            $image = Get-Item -LiteralPath $Screenshot -ErrorAction SilentlyContinue
            if (-not $image -or $image.Length -le 0) {
                throw "截图未生成：$Screenshot"
            }
            Write-Host "Smoke OK: $Screenshot ($($image.Length) bytes)"
        }
    }
} finally {
    Pop-Location
}
