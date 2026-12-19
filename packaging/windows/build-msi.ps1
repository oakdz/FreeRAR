#requires -Version 5.1
<#
.SYNOPSIS
  Build the FreeRAR Windows MSI installer (WiX Toolset v4 CLI).

.DESCRIPTION
  1. Runs packaging/windows/build-stage-msys2.sh inside MSYS2 (UCRT64 for x64,
     CLANGARM64 for ARM64) to build frar.exe, freerar-gui.exe, freerar_ffi.dll,
     Qt runtime and toolchain DLLs into packaging/windows/stage/.
  2. Generates a WiX source file listing every staged file with deterministic
     GUIDs, a Start Menu folder (FreeRAR + frar command prompt shortcut), a
     Desktop shortcut, per-machine install into Program Files\FreeRAR, and a
     MajorUpgrade rule keyed on a fixed UpgradeCode.
  3. Runs `wix build` to produce dist/FreeRAR-<Version>-x64.msi.

.PREREQUISITES
  - MSYS2 installed (default C:\msys64) with UCRT64 packages:
      pacman -S --needed base-devel make cmake ninja ^
        mingw-w64-ucrt-x86_64-rust ^
        mingw-w64-ucrt-x86_64-libarchive ^
        mingw-w64-ucrt-x86_64-qt6-base ^
        mingw-w64-ucrt-x86_64-qt6-declarative ^
        mingw-w64-ucrt-x86_64-qt6-tools
  - WiX Toolset v4 CLI on PATH:  dotnet tool install --global wix --version 4.0.5
    (WiX v7 fails with WIX7015 unless the Open Source Maintenance Fee EULA
    is accepted; v4.0.5 is the last plain open-source MS-RL release).
    (adds %USERPROFILE%\.dotnet\tools to PATH; this script also probes there)
  - .NET 6+ (ships with the dotnet SDK used for the global tool).

.EXAMPLE
  pwsh -File packaging\windows\build-msi.ps1
  pwsh -File packaging\windows\build-msi.ps1 -Version 0.1.0 -StageOnly
  pwsh -File packaging\windows\build-msi.ps1 -NoStage -MsiName FreeRAR-custom.msi
#>
[CmdletBinding()]
param(
    [string]$Version = "0.1.0",
    [ValidateSet("x64", "arm64")]
    [string]$Arch = "x64",
    [string]$MsiName = "",
    [string]$Msys2Root = "",
    [switch]$StageOnly,
    [switch]$NoStage,
    [switch]$KeepWxs
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Stage = Join-Path $PSScriptRoot "stage"
$Dist = Join-Path $Root "dist"
if (-not $MsiName) { $MsiName = "FreeRAR-$Version-$Arch.msi" }
$MsiPath = Join-Path $Dist $MsiName

# Fixed identifiers (never change the UpgradeCode between releases).
$UpgradeCode = "{7C4E9A52-3B8D-4F1A-9E2C-6D5B8A1F0C37}"

function New-StableGuid([string]$seed) {
    $md5 = [System.Security.Cryptography.MD5]::Create()
    try {
        $hash = $md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes("FreeRAR:" + $seed))
        return "{" + ([System.Guid]::new([byte[]]$hash)).ToString().ToUpperInvariant() + "}"
    } finally {
        $md5.Dispose()
    }
}

function Escape-Xml([string]$text) {
    return [System.Security.SecurityElement]::Escape($text)
}

# ---- 1. Stage the payload --------------------------------------------------
if (-not $NoStage) {
    if (-not $Msys2Root) {
        $candidates = @()
        if ($env:MSYS2_ROOT) { $candidates += $env:MSYS2_ROOT }
        if ($env:RUNNER_TEMP) { $candidates += (Join-Path $env:RUNNER_TEMP "msys64") }
        $candidates += "C:\msys64"
        foreach ($cand in $candidates) {
            if (Test-Path (Join-Path $cand "usr\bin\bash.exe")) { $Msys2Root = $cand; break }
        }
    }
    if (-not $Msys2Root) {
        throw "MSYS2 not found (tried `$env:MSYS2_ROOT, `$env:RUNNER_TEMP\msys64, C:\msys64). Pass -Msys2Root <path>."
    }
    $Bash = Join-Path $Msys2Root "usr\bin\bash.exe"
    if (-not (Test-Path $Bash)) {
        throw "MSYS2 bash not found at '$Bash'. Install MSYS2 or pass -Msys2Root <path>."
    }
    Write-Host "==> Using MSYS2 at $Msys2Root"
    $msystem = if ($Arch -eq "arm64") { "CLANGARM64" } else { "UCRT64" }
    Write-Host "==> Building Windows $Arch payload in MSYS2 $msystem..."
    $env:FREERAR_ROOT = $Root
    $env:MSYSTEM = $msystem
    & $Bash -lc 'cd "$(cygpath -u "$FREERAR_ROOT")" && bash packaging/windows/build-stage-msys2.sh'
    if ($LASTEXITCODE -ne 0) { throw "Payload staging failed (exit $LASTEXITCODE)." }
}

if (-not (Test-Path $Stage)) {
    throw "Stage directory '$Stage' does not exist. Run without -NoStage first."
}
if ($StageOnly) {
    Write-Host "Stage ready at $Stage (-StageOnly; skipping MSI)."
    exit 0
}

# ---- 2. Generate the WiX source -------------------------------------------
Write-Host "==> Generating WiX source..."
$files = Get-ChildItem -Path $Stage -Recurse -File | Sort-Object FullName
if ($files.Count -eq 0) { throw "Stage directory is empty." }
foreach ($required in @("frar.exe", "freerar-gui.exe", "freerar_ffi.dll")) {
    if (-not (Test-Path (Join-Path $Stage $required))) {
        throw "Required staged file missing: $required"
    }
}

# Collect the directory tree from the staged file paths so subdirectories
# (platforms\, imageformats\, qml\...) are preserved in Program Files\FreeRAR.
$dirId = @{ "" = "INSTALLFOLDER" }
$dirParent = @{}
$dirName = @{}
$allDirs = New-Object System.Collections.Generic.HashSet[string]
[void]$allDirs.Add("")
$fileInfo = @()
foreach ($f in $files) {
    $rel = ($f.FullName.Substring($Stage.Length).TrimStart('\', '/') -replace '/', '\')
    $parts = $rel.Split('\')
    $cur = ""
    for ($k = 0; $k -lt ($parts.Count - 1); $k++) {
        $parent = $cur
        $cur = if ($cur -eq "") { $parts[$k] } else { "$cur\$($parts[$k])" }
        if ($allDirs.Add($cur)) {
            $dirParent[$cur] = $parent
            $dirName[$cur] = $parts[$k]
        }
    }
    $dirPath = if ($parts.Count -gt 1) { $parts[0..($parts.Count - 2)] -join '\' } else { "" }
    $fileInfo += [pscustomobject]@{ File = $f; Rel = $rel; Dir = $dirPath }
}
$sortedDirs = @($allDirs | Where-Object { $_ -ne "" } | Sort-Object @{ Expression = { ($_.Split('\')).Count } }, @{ Expression = { $_ } })
$di = 0
foreach ($d in $sortedDirs) { $dirId[$d] = "dir_$di"; $di++ }

$iconPath = Join-Path $Root "packaging\freerar.ico"
if (-not (Test-Path $iconPath)) { throw "Icon not found: $iconPath" }

$wxsPath = Join-Path $PSScriptRoot "FreeRAR.generated.wxs"
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('<?xml version="1.0" encoding="UTF-8"?>')
[void]$sb.AppendLine('<Wix xmlns="http://wixtoolset.org/schemas/v4/wxs">')
[void]$sb.AppendLine("  <Package Name=`"FreeRAR`" Manufacturer=`"FreeRAR contributors`" Version=`"$Version`" UpgradeCode=`"$UpgradeCode`" Scope=`"perMachine`" Language=`"1033`">")
[void]$sb.AppendLine('    <MajorUpgrade DowngradeErrorMessage="A newer version of FreeRAR is already installed. Uninstall it first." />')
[void]$sb.AppendLine('    <MediaTemplate EmbedCab="yes" />')
[void]$sb.AppendLine("    <Icon Id=`"FreeRAR.ico`" SourceFile=`"$(Escape-Xml $iconPath)`" />")
[void]$sb.AppendLine('    <Property Id="ARPPRODUCTICON" Value="FreeRAR.ico" />')
[void]$sb.AppendLine('    <StandardDirectory Id="ProgramFiles64Folder">')
[void]$sb.AppendLine('      <Directory Id="INSTALLFOLDER" Name="FreeRAR" />')
[void]$sb.AppendLine('    </StandardDirectory>')
[void]$sb.AppendLine('    <StandardDirectory Id="ProgramMenuFolder">')
[void]$sb.AppendLine('      <Directory Id="ApplicationProgramsFolder" Name="FreeRAR" />')
[void]$sb.AppendLine('    </StandardDirectory>')
[void]$sb.AppendLine('    <StandardDirectory Id="DesktopFolder" />')
[void]$sb.AppendLine('    <Feature Id="MainFeature" Title="FreeRAR" Description="FreeRAR archive manager, frar CLI and runtime" Level="1">')
for ($fi = 0; $fi -lt $fileInfo.Count; $fi++) {
    [void]$sb.AppendLine("      <ComponentRef Id=`"cmp_$fi`" />")
}
[void]$sb.AppendLine('      <ComponentRef Id="StartMenuShortcuts" />')
[void]$sb.AppendLine('      <ComponentRef Id="DesktopShortcut" />')
[void]$sb.AppendLine('    </Feature>')
[void]$sb.AppendLine('  </Package>')

# Subdirectory declarations (each parent DirectoryRef exists in an earlier fragment
# because $sortedDirs is ordered by depth, then name).
foreach ($d in $sortedDirs) {
    $id = $dirId[$d]
    $parentId = $dirId[$dirParent[$d]]
    $nm = Escape-Xml $dirName[$d]
    [void]$sb.AppendLine('  <Fragment>')
    [void]$sb.AppendLine("    <DirectoryRef Id=`"$parentId`">")
    [void]$sb.AppendLine("      <Directory Id=`"$id`" Name=`"$nm`" />")
    [void]$sb.AppendLine('    </DirectoryRef>')
    [void]$sb.AppendLine('  </Fragment>')
}

# Components, grouped by target directory; stable GUIDs keyed only on the relative path.
$byDir = @{}
$i = 0
foreach ($item in $fileInfo) {
    if (-not $byDir.ContainsKey($item.Dir)) { $byDir[$item.Dir] = New-Object System.Collections.ArrayList }
    [void]$byDir[$item.Dir].Add([pscustomobject]@{ File = $item.File; Rel = $item.Rel; Index = $i })
    $i++
}
foreach ($d in ($byDir.Keys | Sort-Object)) {
    [void]$sb.AppendLine('  <Fragment>')
    [void]$sb.AppendLine("    <DirectoryRef Id=`"$($dirId[$d])`">")
    foreach ($item in $byDir[$d]) {
        $idx = $item.Index
        $guid = New-StableGuid $item.Rel
        [void]$sb.AppendLine("      <Component Id=`"cmp_$idx`" Guid=`"$guid`">")
        [void]$sb.AppendLine("        <File Id=`"fil_$idx`" Source=`"$(Escape-Xml $item.File.FullName)`" KeyPath=`"yes`" />")
        [void]$sb.AppendLine('      </Component>')
    }
    [void]$sb.AppendLine('    </DirectoryRef>')
    [void]$sb.AppendLine('  </Fragment>')
}

$startGuid = New-StableGuid "shortcuts:startmenu"
$deskGuid = New-StableGuid "shortcuts:desktop"
[void]$sb.AppendLine('  <Fragment>')
[void]$sb.AppendLine('    <DirectoryRef Id="ApplicationProgramsFolder">')
[void]$sb.AppendLine("      <Component Id=`"StartMenuShortcuts`" Guid=`"$startGuid`">")
[void]$sb.AppendLine('        <Shortcut Id="AppMenuShortcut" Name="FreeRAR" Description="FreeRAR archive manager" Target="[INSTALLFOLDER]freerar-gui.exe" WorkingDirectory="INSTALLFOLDER" Icon="FreeRAR.ico" />')
[void]$sb.AppendLine('        <Shortcut Id="FrarMenuShortcut" Name="FreeRAR Command Line (frar)" Description="Open a command prompt with frar on PATH" Target="[System64Folder]cmd.exe" Arguments="/K &quot;set PATH=[INSTALLFOLDER];%PATH% &amp;&amp; frar --help&quot;" WorkingDirectory="INSTALLFOLDER" />')
[void]$sb.AppendLine('        <RemoveFolder Id="RemoveProgramsFolder" On="uninstall" />')
[void]$sb.AppendLine('        <RegistryValue Root="HKCU" Key="Software\FreeRAR" Name="StartMenuShortcuts" Type="integer" Value="1" KeyPath="yes" />')
[void]$sb.AppendLine('      </Component>')
[void]$sb.AppendLine('    </DirectoryRef>')
[void]$sb.AppendLine('  </Fragment>')

[void]$sb.AppendLine('  <Fragment>')
[void]$sb.AppendLine('    <DirectoryRef Id="DesktopFolder">')
[void]$sb.AppendLine("      <Component Id=`"DesktopShortcut`" Guid=`"$deskGuid`">")
[void]$sb.AppendLine('        <Shortcut Id="DesktopShortcut" Name="FreeRAR" Description="FreeRAR archive manager" Target="[INSTALLFOLDER]freerar-gui.exe" WorkingDirectory="INSTALLFOLDER" Icon="FreeRAR.ico" />')
[void]$sb.AppendLine('        <RegistryValue Root="HKCU" Key="Software\FreeRAR" Name="DesktopShortcut" Type="integer" Value="1" KeyPath="yes" />')
[void]$sb.AppendLine('      </Component>')
[void]$sb.AppendLine('    </DirectoryRef>')
[void]$sb.AppendLine('  </Fragment>')
[void]$sb.AppendLine('</Wix>')
Set-Content -Path $wxsPath -Value $sb.ToString() -Encoding UTF8
Write-Host "    WXS: $wxsPath ($($files.Count) files)"

# ---- 3. Build the MSI ------------------------------------------------------
$wix = Get-Command wix -ErrorAction SilentlyContinue
if (-not $wix) {
    $fallback = Join-Path $env:USERPROFILE ".dotnet\tools\wix.exe"
    if (Test-Path $fallback) {
        $wix = Get-Item $fallback
    } else {
        throw "WiX Toolset v4 CLI ('wix') not found. Install with: dotnet tool install --global wix --version 4.0.5"
    }
}
New-Item -ItemType Directory -Force -Path $Dist | Out-Null
Write-Host "==> Building $MsiPath"
$wixExe = if ($wix -is [System.Management.Automation.CommandInfo]) { $wix.Source } else { $wix.FullName }
$wixArgs = @("build", $wxsPath, "-arch", $Arch, "-o", $MsiPath)
# WiX 4.0.5 targets .NET 6; allow it to run on newer runtimes (e.g. the ARM64
# Windows runner may only ship .NET 8/9).
if (-not $env:DOTNET_ROLL_FORWARD) { $env:DOTNET_ROLL_FORWARD = "LatestMajor" }
& $wixExe @wixArgs
if ($LASTEXITCODE -ne 0) { throw "wix build failed (exit $LASTEXITCODE)." }

if (-not $KeepWxs) { Remove-Item -Force -ErrorAction SilentlyContinue $wxsPath }

if (-not (Test-Path $MsiPath)) { throw "MSI was not produced at $MsiPath" }
$msi = Get-Item $MsiPath
Write-Host ("Done: {0} ({1:N1} MiB)" -f $msi.FullName, ($msi.Length / 1MB))
