# ============================================================================
# build_odbdesign_sdk.ps1 — 构建 OdbDesign Core SDK
#
# 独立 overlay，不 add_subdirectory 上游；依赖由仓库根 vcpkg.json 自动安装。
# 用法: .\scripts\build_odbdesign_sdk.ps1 [-Configuration Release|Debug]
# 前置: VCPKG_ROOT 指向 vcpkg 根目录；CMake >= 3.25。
# ============================================================================

param(
    [ValidateSet("Release", "Debug")]
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
# OdbDesign 兼容补丁（大小写/目录 rootDir/STEP-REPEAT getter），幂等应用。
& (Join-Path $PSScriptRoot "patch_odbdesign_compat.ps1")
$Overlay = Join-Path $RepoRoot "cmake\thirdparty\odbdesign"
$VcpkgRoot = $env:VCPKG_ROOT
if (-not $VcpkgRoot) { $VcpkgRoot = "D:\Software\vcpkg" }
if (-not (Test-Path (Join-Path $VcpkgRoot "vcpkg.exe"))) {
    throw "未找到 vcpkg.exe: $(Join-Path $VcpkgRoot 'vcpkg.exe')（可设置 VCPKG_ROOT）"
}

$BuildDir = Join-Path $RepoRoot "build\odbdesign-$($Configuration.ToLower())"
$SdkDir   = Join-Path $RepoRoot "build\sdk\odbdesign\$Configuration"

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$toolchain = Join-Path $VcpkgRoot "scripts\buildsystems\vcpkg.cmake"

$cmakeArgs = @(
    "-S", $Overlay,
    "-B", $BuildDir,
    "-G", "Visual Studio 17 2022",
    "-A", "x64",
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
    "-DVCPKG_MANIFEST_DIR=$RepoRoot",
    "-DVCPKG_TARGET_TRIPLET=x64-windows",
    "-DVCPKG_INSTALLED_DIR=$(Join-Path $RepoRoot 'vcpkg_installed')",
    "-DCMAKE_INSTALL_PREFIX=$SdkDir"
)
if ($env:VS_INSTANCE) {
    $cmakeArgs += "-DCMAKE_GENERATOR_INSTANCE=$env:VS_INSTANCE"
}
& cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw "OdbDesign SDK 配置失败。" }

cmake --build $BuildDir --config $Configuration --parallel
if ($LASTEXITCODE -ne 0) { throw "OdbDesign SDK 构建失败。" }

cmake --install $BuildDir --config $Configuration
if ($LASTEXITCODE -ne 0) { throw "OdbDesign SDK 安装失败。" }

Write-Host "OdbDesign SDK 构建完成: $SdkDir"
