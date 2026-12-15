<#
.SYNOPSIS
  Interactive & CLI Multi-Title LZ4 NSP Packer and OPLZ Override Compressor for OpenBLOPS-NX.

.EXAMPLE
  # Interactive mode (prompts for Platform, BO1 game folder, Output path, prod.keys):
  .\tools\nx\pack-nsp.ps1

.EXAMPLE
  # Non-interactive CLI mode (combined all-in-one NSP):
  .\tools\nx\pack-nsp.ps1 -Platform switch1 -GameDir "C:\Games\Call of Duty Black Ops" -OutPath ".\build-nx\out\OpenBLOPS-NX-Complete-LZ4.nsp" -KeysPath "$env:USERPROFILE\.switch\prod.keys"

.EXAMPLE
  # Split mode (1 shared OpenBLOPS-Assets.nsp + OpenBLOPS-NX.nsp and/or OpenBLOPS-NX2.nsp):
  .\tools\nx\pack-nsp.ps1 -PackMode Split -Platform both -GameDir "C:\Games\Call of Duty Black Ops" -NoMods -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"

.EXAMPLE
  # Post-install override compression (smart routing: .kbz/.ff -> KBZZ .kbz; .iwd/.bmp -> OPLZ .lz4; mod folder -> both):
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\iw_animatedcamos.iwd -OutFile .\iw_animatedcamos.iwd.lz4
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\zombie_custom.kbz
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\mods\MyCustomMap -OutFile .\out\mods\MyCustomMap
#>
[CmdletBinding()]
param(
    [ValidateSet("switch1", "switch2", "both", "")]
    [string]$Platform = "",
    [ValidateSet("All", "Split", "Launchers", "Assets", "")]
    [string]$PackMode = "",
    [string]$GameDir = "",
    [string]$OutPath = "",
    [string]$KeysPath = "",
    [string]$SpNso = "",
    [string]$MpNso = "",
    [string]$SpIcon = "",
    [string]$MpIcon = "",
    [string]$StageDir = "",
    [string]$AcOverlayDir = "",
    [string[]]$ExtraDir = @(),
    [int]$Threads = 0,
    [ValidateRange(1, 19)]
    [int]$KbzZstdLevel = 9,
    [switch]$NoKbzz,
    [switch]$AllCores,
    [switch]$NoMods,
    [ValidateSet("none", "zmsaver", "animated-camos", "both")]
    [string]$WithSubsdks = "none",
    [switch]$SkipVerify,
    [switch]$CompressOverride,
    [string]$InFile = "",
    [string]$OutFile = ""
)

$ErrorActionPreference = "Stop"
$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$NspPack  = Join-Path $RepoRoot "tools\nx\nsppack\nsppack.exe"
$PackPy   = Join-Path $RepoRoot "tools\nx\pack-nsp.py"

if (-not (Test-Path $NspPack)) {
    throw "Missing nsppack.exe at $NspPack. Compile tools/nx/nsppack/nsppack.cpp first."
}

if ($CompressOverride) {
    if ([string]::IsNullOrWhiteSpace($InFile)) {
        $InFile = Read-Host "Enter path to file (.kbz/.ff/.iwd/...) or mod folder to compress"
    }
    $InFile = $InFile.Trim('"')
    $ovArgs = @(
        $PackPy,
        "--compress-override",
        "--in", $InFile,
        "--kbz-zstd-level", $KbzZstdLevel.ToString()
    )
    if (-not [string]::IsNullOrWhiteSpace($OutFile)) { $ovArgs += @("--out", $OutFile.Trim('"')) }
    if ($NoKbzz)                                     { $ovArgs += @("--no-kbzz") }
    if ($Threads -gt 0)                              { $ovArgs += @("--threads", $Threads.ToString()) }
    & python @ovArgs
    exit $LASTEXITCODE
}

$interactive = [string]::IsNullOrWhiteSpace($PackMode) -and [string]::IsNullOrWhiteSpace($Platform) -and [string]::IsNullOrWhiteSpace($GameDir) -and [string]::IsNullOrWhiteSpace($OutPath)

if ($interactive) {
    Write-Host ""
    Write-Host "=== OpenBLOPS-NX Compressed NSP Packer ===" -ForegroundColor Cyan
    Write-Host "Step 1: What would you like to build?"
    Write-Host "  [1] All-in-One NSP           (1 file: SP + MP + Game Assets for your console)"
    Write-Host "  [2] Split NSPs (Recommended) (OpenBLOPS-Assets.nsp + OpenBLOPS-NX.nsp and/or OpenBLOPS-NX2.nsp)"
    Write-Host "  [3] Console Launcher Only    (Tiny ~42 MiB OpenBLOPS-NX.nsp / OpenBLOPS-NX2.nsp; no game files needed)"
    Write-Host "  [4] Shared Assets Only       (OpenBLOPS-Assets.nsp; works on both Switch 1 & Switch 2)"
    $modeChoice = (Read-Host "Choose [1-4] (default 2)").Trim()
    switch ($modeChoice) {
        "1" { $PackMode = "All" }
        "3" { $PackMode = "Launchers" }
        "4" { $PackMode = "Assets" }
        default { $PackMode = "Split" }
    }

    if ($PackMode -ne "Assets") {
        $hasSw1 = (Test-Path (Join-Path $RepoRoot "build-nx\NX-build\OpenBLOPS-NX.nso")) -and (Test-Path (Join-Path $RepoRoot "build-nx\NX-build\OpenBLOPS-NX-MP.nso"))
        $hasSw2 = (Test-Path (Join-Path $RepoRoot "build-nx\NX2-build\OpenBLOPS-NX2.nso")) -and (Test-Path (Join-Path $RepoRoot "build-nx\NX2-build\OpenBLOPS-NX2-MP.nso"))
        $sw1Tag = if ($hasSw1) { "[built]" } else { "[not built]" }
        $sw2Tag = if ($hasSw2) { "[built]" } else { "[not built]" }
        Write-Host ""
        Write-Host "Step 2: Which console(s)?"
        Write-Host "  [1] Nintendo Switch          (OpenBLOPS-NX.nsp)  $sw1Tag"
        Write-Host "  [2] Nintendo Switch 2        (OpenBLOPS-NX2.nsp) $sw2Tag"
        Write-Host "  [3] Both Switch 1 & Switch 2 (OpenBLOPS-NX.nsp + OpenBLOPS-NX2.nsp)"
        $platChoice = (Read-Host "Choose [1-3] (default 1)").Trim()
        switch ($platChoice) {
            "2" { $Platform = "switch2" }
            "3" { $Platform = "both" }
            default { $Platform = "switch1" }
        }
    } else {
        $Platform = "switch1"
    }
} else {
    if ([string]::IsNullOrWhiteSpace($PackMode)) { $PackMode = "All" }
    if ([string]::IsNullOrWhiteSpace($Platform)) { $Platform = "switch1" }
}

$needAssets = ($PackMode -ne "Launchers")
$needLaunchers = ($PackMode -ne "Assets")

if ($needAssets -and [string]::IsNullOrWhiteSpace($GameDir)) {
    $interactive = $true
    $GameDir = Read-Host "Enter path to PC Call of Duty: Black Ops folder (containing main/, zone/, localization.txt)"
}
if (-not [string]::IsNullOrWhiteSpace($GameDir)) {
    $GameDir = $GameDir.Trim('"')
    if (-not (Test-Path $GameDir)) {
        throw "Game directory not found: $GameDir"
    }
}

if ($interactive) {
    if ($needAssets -and -not $NoMods) {
        $modsAns = Read-Host "Include mods/ folder if present? [Y/n]"
        if ($modsAns -match '^(n|no)$') { $NoMods = $true }
    }
    if ($needLaunchers -and -not $AllCores) {
        $coresAns = Read-Host "Enable all 4 CPU cores in NPDM (experimental)? [y/N]"
        if ($coresAns -match '^(y|yes)$') { $AllCores = $true }
    }
    if ($needLaunchers -and $WithSubsdks -eq "none") {
        $subAns = Read-Host "Export Build-ID-matched Atmosphere mods next to NSP? [none/zmsaver/animated-camos/both] (default: none)"
        if ($subAns -in @("zmsaver", "animated-camos", "both")) { $WithSubsdks = $subAns }
    }
}

if ([string]::IsNullOrWhiteSpace($OutPath)) {
    if ($PackMode -eq "Split" -or ($needLaunchers -and $Platform -eq "both")) {
        $defaultOut = Join-Path $RepoRoot "build-nx\out"
    } elseif ($PackMode -eq "Launchers") {
        $defaultName = if ($Platform -eq "switch2") { "OpenBLOPS-NX2.nsp" } else { "OpenBLOPS-NX.nsp" }
        $defaultOut = Join-Path $RepoRoot "build-nx\out\$defaultName"
    } elseif ($PackMode -eq "Assets") {
        $defaultOut = Join-Path $RepoRoot "build-nx\out\OpenBLOPS-Assets.nsp"
    } else {
        $suffix = if ($NoMods) { "Base-Clean-LZ4.nsp" } else { "Complete-LZ4.nsp" }
        $defaultName = if ($Platform -eq "switch2") { "OpenBLOPS-NX2-$suffix" } else { "OpenBLOPS-NX-$suffix" }
        $defaultOut = Join-Path $RepoRoot "build-nx\out\$defaultName"
    }
    $entered = Read-Host "Enter output .nsp path or folder (default: $defaultOut)"
    $OutPath = if ([string]::IsNullOrWhiteSpace($entered)) { $defaultOut } else { $entered.Trim('"') }
}

if ([string]::IsNullOrWhiteSpace($KeysPath)) {
    $defaultKeys = Join-Path $env:USERPROFILE ".switch\prod.keys"
    if (-not (Test-Path $defaultKeys) -and $env:APPDATA) {
        $altKeys = Join-Path $env:APPDATA "eden\keys\prod.keys"
        if (Test-Path $altKeys) { $defaultKeys = $altKeys }
    }
    $enteredKeys = Read-Host "Enter path to Switch prod.keys (default: $defaultKeys)"
    $KeysPath = if ([string]::IsNullOrWhiteSpace($enteredKeys)) { $defaultKeys } else { $enteredKeys.Trim('"') }
}
if (-not (Test-Path $KeysPath)) {
    throw "prod.keys not found: $KeysPath"
}

if ($interactive) {
    $planned = @()
    if ($PackMode -eq "Split" -or $PackMode -eq "Assets") { $planned += "OpenBLOPS-Assets.nsp" }
    if ($PackMode -eq "Split" -or $PackMode -eq "Launchers") {
        if ($Platform -eq "switch1" -or $Platform -eq "both") { $planned += "OpenBLOPS-NX.nsp" }
        if ($Platform -eq "switch2" -or $Platform -eq "both") { $planned += "OpenBLOPS-NX2.nsp" }
    } elseif ($PackMode -eq "All") {
        $sfx = if ($NoMods) { "Base-Clean-LZ4.nsp" } else { "Complete-LZ4.nsp" }
        if ($Platform -eq "switch1" -or $Platform -eq "both") { $planned += "OpenBLOPS-NX-$sfx" }
        if ($Platform -eq "switch2" -or $Platform -eq "both") { $planned += "OpenBLOPS-NX2-$sfx" }
    }
    Write-Host ""
    Write-Host "Plan: Mode=$PackMode | Console=$Platform" -ForegroundColor Green
    Write-Host "  Files  : $($planned -join ' + ')"
    Write-Host "  Output : $OutPath"
    Write-Host ""
}

$pyArgs = @(
    $PackPy,
    "--platform", $Platform,
    "--pack-mode", $PackMode.ToLower(),
    "--out", $OutPath,
    "--keys", $KeysPath
)
if (-not [string]::IsNullOrWhiteSpace($GameDir))     { $pyArgs += @("--game-dir", $GameDir) }
if (-not [string]::IsNullOrWhiteSpace($SpNso))       { $pyArgs += @("--sp-nso", $SpNso) }
if (-not [string]::IsNullOrWhiteSpace($MpNso))       { $pyArgs += @("--mp-nso", $MpNso) }
if (-not [string]::IsNullOrWhiteSpace($SpIcon))      { $pyArgs += @("--sp-icon", $SpIcon) }
if (-not [string]::IsNullOrWhiteSpace($MpIcon))      { $pyArgs += @("--mp-icon", $MpIcon) }
if (-not [string]::IsNullOrWhiteSpace($StageDir))    { $pyArgs += @("--stage-dir", $StageDir) }
if (-not [string]::IsNullOrWhiteSpace($AcOverlayDir)){ $pyArgs += @("--ac-overlay-dir", $AcOverlayDir) }
foreach ($ed in $ExtraDir) {
    if (-not [string]::IsNullOrWhiteSpace($ed))      { $pyArgs += @("--extra-dir", $ed) }
}
if ($Threads -gt 0)                                  { $pyArgs += @("--threads", $Threads.ToString()) }
$pyArgs += @("--kbz-zstd-level", $KbzZstdLevel.ToString())
if ($NoKbzz)                                         { $pyArgs += @("--no-kbzz") }
if ($AllCores)                                       { $pyArgs += @("--all-cores") }
if ($NoMods)                                         { $pyArgs += @("--no-mods") }
if ($WithSubsdks -ne "none")                         { $pyArgs += @("--with-subsdks", $WithSubsdks) }
if ($SkipVerify)                                     { $pyArgs += @("--skip-verify") }

& python @pyArgs
exit $LASTEXITCODE
