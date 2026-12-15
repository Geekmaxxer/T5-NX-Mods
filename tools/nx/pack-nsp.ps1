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
  # Split mode (1 shared Switch 1/2 Assets DLC NSP + tiny ~42 MiB Launcher NSP):
  .\tools\nx\pack-nsp.ps1 -PackMode Split -Platform switch1 -GameDir "C:\Games\Call of Duty Black Ops" -NoMods -OutPath ".\build-nx\out" -KeysPath "$env:USERPROFILE\.switch\prod.keys"

.EXAMPLE
  # Post-install override compression (smart routing: .kbz/.ff -> KBZZ .kbz; .iwd/.bmp -> OPLZ .lz4; mod folder -> both):
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\iw_animatedcamos.iwd -OutFile .\iw_animatedcamos.iwd.lz4
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\zombie_custom.kbz
  .\tools\nx\pack-nsp.ps1 -CompressOverride -InFile .\mods\MyCustomMap -OutFile .\out\mods\MyCustomMap
#>
[CmdletBinding()]
param(
    [ValidateSet("switch1", "switch2", "")]
    [string]$Platform = "",
    [ValidateSet("All", "Split", "Launchers", "Assets")]
    [string]$PackMode = "All",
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

$needAssets = ($PackMode -ne "Launchers")
$needLaunchers = ($PackMode -ne "Assets")

if ([string]::IsNullOrWhiteSpace($Platform)) {
    if ($needLaunchers) {
        Write-Host "=== OpenBLOPS-NX Multi-Title LZ4 NSP Packer ===" -ForegroundColor Cyan
        Write-Host "  [1] Nintendo Switch   (0100B01015000000 / 0100B01015002000 / Shared DLC 0100B01015001001)"
        Write-Host "  [2] Nintendo Switch 2 (0100B01025000000 / 0100B01025002000 / Shared DLC 0100B01015001001)"
        $choice = Read-Host "Select target platform [1/2] (default 1)"
        $Platform = if ($choice -eq "2" -or $choice -eq "switch2") { "switch2" } else { "switch1" }
        $modeAns = Read-Host "Pack mode [All/Split/Launchers/Assets] (default: $PackMode)"
        if ($modeAns -in @("All", "Split", "Launchers", "Assets", "all", "split", "launchers", "assets")) {
            $PackMode = (Get-Culture).TextInfo.ToTitleCase($modeAns.ToLower())
            $needAssets = ($PackMode -ne "Launchers")
            $needLaunchers = ($PackMode -ne "Assets")
        }
    } else {
        $Platform = "switch1"
    }
}

$interactive = $false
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
    if ($needLaunchers -and -not $AllCores) {
        $coresAns = Read-Host "Enable all 4 CPU cores in NPDM (experimental)? [y/N]"
        if ($coresAns -match '^(y|yes)$') { $AllCores = $true }
    }
    if ($needAssets -and -not $NoMods) {
        $modsAns = Read-Host "Include mods/ folder if present? [Y/n]"
        if ($modsAns -match '^(n|no)$') { $NoMods = $true }
    }
    if ($needLaunchers -and $WithSubsdks -eq "none") {
        $subAns = Read-Host "Export Build-ID-matched Atmosphere mods next to NSP? [none/zmsaver/animated-camos/both] (default: none)"
        if ($subAns -in @("zmsaver", "animated-camos", "both")) { $WithSubsdks = $subAns }
    }
}

if ([string]::IsNullOrWhiteSpace($OutPath)) {
    if ($PackMode -eq "Split") {
        $defaultOut = Join-Path $RepoRoot "build-nx\out"
    } elseif ($PackMode -eq "Launchers") {
        $defaultName = if ($Platform -eq "switch2") { "OpenBLOPS-NX2-Launchers.nsp" } else { "OpenBLOPS-NX-Launchers.nsp" }
        $defaultOut = Join-Path $RepoRoot "build-nx\out\$defaultName"
    } elseif ($PackMode -eq "Assets") {
        $suffix = if ($NoMods) { "Base-Clean-DLC-LZ4.nsp" } else { "Complete-DLC-LZ4.nsp" }
        $defaultOut = Join-Path $RepoRoot "build-nx\out\OpenBLOPS-Assets-$suffix"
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
