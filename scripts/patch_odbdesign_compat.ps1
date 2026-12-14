# ============================================================================
# patch_odbdesign_compat.ps1 — OdbDesign 对真实厂商 ODB++ 的兼容补丁
#
# 1) 真实样本的 eda/data 使用小写平面/焊盘/板面标记（如 "SNT PLN s c 0"），
#    上游 OdbDesign 只接受大写；这里仅放宽单字符标记大小写。
# 2) 上游 FileArchive 只对归档设置 rootDir；为目录入口补上 rootDir，
#    目录与归档都交给 OdbDesign/libarchive 读取，适配器不再自行打包。
# 3) 上游 Pad 分支没有读取 orient_def=8/9 后的旋转角，导致任意角度焊盘
#    被当成 0°；这里对齐 Text 分支的解析行为。
# 补丁在 submodule 源码上幂等应用。
# ============================================================================
param(
    [string]$OdbDesignSrc = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $OdbDesignSrc) {
    $OdbDesignSrc = Join-Path $RepoRoot "3rdParty\OdbDesign"
}

$edaFile = Join-Path $OdbDesignSrc "OdbDesignLib\FileModel\Design\EdaDataFile.cpp"
if (-not (Test-Path $edaFile)) {
    throw "OdbDesign EdaDataFile.cpp not found: $edaFile (run git submodule update --init)"
}

$content = Get-Content $edaFile -Raw
$pairs = @(
    @('if (token == "S")', 'if (token == "S" || token == "s")'),
    @('else if (token == "O")', 'else if (token == "O" || token == "o")'),
    @('else if (token == "R")', 'else if (token == "R" || token == "r")'),
    @('else if (token == "E")', 'else if (token == "E" || token == "e")'),
    @('if (token == "C")', 'if (token == "C" || token == "c")'),
    @('if (token == "T")', 'if (token == "T" || token == "t")'),
    @('else if (token == "B")', 'else if (token == "B" || token == "b")')
)
$changed = $false
foreach ($pair in $pairs) {
    if ($content.Contains($pair[0])) {
        $content = $content.Replace($pair[0], $pair[1])
        $changed = $true
    }
}
if ($changed) {
    [System.IO.File]::WriteAllText($edaFile, $content, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Applied OdbDesign case-insensitivity compatibility patch."
} else {
    Write-Host "OdbDesign case-insensitivity patch already applied."
}

$fileArchive = Join-Path $OdbDesignSrc "OdbDesignLib\FileModel\Design\FileArchive.cpp"
if (-not (Test-Path $fileArchive)) {
    throw "OdbDesign FileArchive.cpp not found: $fileArchive"
}
$archiveText = Get-Content $fileArchive -Raw
if (-not $archiveText.Contains("m_rootDir = m_filePath;")) {
    $needle = "`t`t`tif (is_directory(m_rootDir))"
    $index = $archiveText.IndexOf($needle)
    if ($index -lt 0) {
        throw "unexpected FileArchive.cpp layout; cannot apply directory rootDir patch"
    }
    $replacement = "`t`t`tif (is_directory(m_filePath))`r`n`t`t`t{`r`n`t`t`t`tm_rootDir = m_filePath;`r`n`t`t`t}`r`n`r`n`t`t`tif (is_directory(m_rootDir))"
    $archiveText = $archiveText.Substring(0, $index) + $replacement + $archiveText.Substring($index + $needle.Length)
    [System.IO.File]::WriteAllText($fileArchive, $archiveText, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Applied OdbDesign directory rootDir compatibility patch."
} else {
    Write-Host "OdbDesign directory rootDir patch already applied."
}

$featuresFile = Join-Path $OdbDesignSrc "OdbDesignLib\FileModel\Design\FeaturesFile.cpp"
if (-not (Test-Path $featuresFile)) {
    throw "OdbDesign FeaturesFile.cpp not found: $featuresFile"
}
$featuresText = Get-Content $featuresFile -Raw
$padNeedle = @'
						if (!(lineStream >> pFeatureRecord->orient_def))
						{
							throw_parse_error(m_path, line, token, lineNumber);
						}

						std::string attrIdString;
'@
$padNeedle = $padNeedle.Replace("`r`n", "`n")
$normalizedFeatures = $featuresText.Replace("`r`n", "`n")
if ($normalizedFeatures.Contains($padNeedle)) {
    $padReplacement = @'
						if (!(lineStream >> pFeatureRecord->orient_def))
						{
							throw_parse_error(m_path, line, token, lineNumber);
						}

						if (pFeatureRecord->orient_def == 8 ||
							pFeatureRecord->orient_def == 9)
						{
							if (!(lineStream >> pFeatureRecord->orient_def_rotation))
							{
								throw_parse_error(m_path, line, token, lineNumber);
							}
						}

						std::string attrIdString;
'@
    $padReplacement = $padReplacement.Replace("`r`n", "`n")
    $normalizedFeatures = $normalizedFeatures.Replace($padNeedle, $padReplacement)
    [System.IO.File]::WriteAllText($featuresFile, $normalizedFeatures, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Applied OdbDesign pad orientation rotation compatibility patch."
} else {
    Write-Host "OdbDesign pad orientation rotation patch already applied."
}

$stepHdr = Join-Path $OdbDesignSrc "OdbDesignLib\FileModel\Design\StepHdrFile.h"
$stepHdrText = Get-Content $stepHdr -Raw
if (-not $stepHdrText.Contains("GetStepRepeatRecords")) {
    $needle = "`t`tvoid from_protobuf(const Odb::Lib::Protobuf::StepHdrFile& message) override;`r`n`r`n`tprivate:"
    $index = $stepHdrText.IndexOf($needle)
    if ($index -lt 0) {
        throw "unexpected StepHdrFile.h layout; cannot add STEP-REPEAT getter"
    }
    $replacement = "`t`tvoid from_protobuf(const Odb::Lib::Protobuf::StepHdrFile& message) override;`r`n`r`n`t`tconst StepRepeatRecord::Vector& GetStepRepeatRecords() const;`r`n`r`n`tprivate:"
    $stepHdrText = $stepHdrText.Substring(0, $index) + $replacement + $stepHdrText.Substring($index + $needle.Length)
    [System.IO.File]::WriteAllText($stepHdr, $stepHdrText, (New-Object System.Text.UTF8Encoding($false)))

    $stepHdrCpp = Join-Path $OdbDesignSrc "OdbDesignLib\FileModel\Design\StepHdrFile.cpp"
    $stepHdrCppText = Get-Content $stepHdrCpp -Raw
    $needle = "`tStepHdrFile::~StepHdrFile()`r`n`t{"
    $index = $stepHdrCppText.IndexOf($needle)
    if ($index -lt 0) {
        throw "unexpected StepHdrFile.cpp layout; cannot define STEP-REPEAT getter"
    }
    $insertAt = $stepHdrCppText.IndexOf("`r`n", $stepHdrCppText.IndexOf("}", $index)) + 2
    $definition = "`r`n`tconst StepHdrFile::StepRepeatRecord::Vector& StepHdrFile::GetStepRepeatRecords() const`r`n`t{`r`n`t`treturn m_stepRepeatRecords;`r`n`t}`r`n"
    $stepHdrCppText = $stepHdrCppText.Substring(0, $insertAt) + $definition + $stepHdrCppText.Substring($insertAt)
    [System.IO.File]::WriteAllText($stepHdrCpp, $stepHdrCppText, (New-Object System.Text.UTF8Encoding($false)))
    Write-Host "Added OdbDesign STEP-REPEAT getter."
} else {
    Write-Host "OdbDesign STEP-REPEAT getter already present."
}
