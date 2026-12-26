<#
.SYNOPSIS
  Gets an installed copy of Wizard101 ready to copy to an iPhone running Madeira.

.DESCRIPTION
  Finds Wizard101, checks that its client is the 64-bit one, and copies the game to
  <Output>\Wizard101. Run it again after a game patch: only what changed since the
  last run goes to <Output>\Wizard101-update, with an Apply-update.bat that puts it
  into the game on the phone.
  It only reads the installed game. It never touches your login.

.EXAMPLE
  .\Prepare-Wizard101.ps1 -CheckOnly
.EXAMPLE
  .\Prepare-Wizard101.ps1 -GamePath 'D:\Games\Wizard101' -Output 'D:\iphone'
#>
[CmdletBinding()]
param(
    [string]$GamePath,
    [string]$Output = (Join-Path ([Environment]::GetFolderPath('UserProfile')) 'Wizard101-iPhone'),
    [switch]$CheckOnly
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Get-Client([string]$Folder) { Join-Path (Join-Path $Folder 'Bin') 'WizardGraphicalClient.exe' }

function Get-PeMachine([string]$Path) {
    $stream = [IO.File]::Open($Path, 'Open', 'Read', 'ReadWrite')
    try {
        $reader = New-Object IO.BinaryReader($stream)
        if ($stream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D) { return 'not a program' }
        $stream.Position = 0x3C
        $header = $reader.ReadUInt32()
        if ($header + 6 -gt $stream.Length) { return 'not a program' }
        $stream.Position = $header
        if ($reader.ReadUInt32() -ne 0x4550) { return 'not a program' }
        switch ($reader.ReadUInt16()) {
            0x8664 { return '64-bit' }
            0x014C { return '32-bit' }
            default { return 'unknown' }
        }
    } finally { $stream.Dispose() }
}

function Find-Game {
    $candidates = @()
    if ($env:ProgramData) { $candidates += Join-Path $env:ProgramData 'KingsIsle Entertainment\Wizard101' }
    $steam = $null
    foreach ($key in 'HKCU:\Software\Valve\Steam', 'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam') {
        $item = Get-ItemProperty -Path $key -ErrorAction SilentlyContinue
        if (-not $item) { continue }
        foreach ($name in 'SteamPath', 'InstallPath') {
            if (-not $steam -and $item.PSObject.Properties[$name]) { $steam = $item.$name }
        }
    }
    if ($steam) {
        $libraries = @($steam)
        $list = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $list) {
            $libraries += [regex]::Matches((Get-Content -LiteralPath $list -Raw), '"path"\s+"([^"]+)"') |
                ForEach-Object { $_.Groups[1].Value -replace '\\\\', '\' }
        }
        foreach ($library in $libraries) { $candidates += Join-Path $library 'steamapps\common\Wizard101' }
    }
    $found = @($candidates | Select-Object -Unique | Where-Object { Test-Path -LiteralPath (Get-Client $_) })
    # With more than one install, the one patched last is the one being played.
    $found | Sort-Object { (Get-Item -LiteralPath (Get-Client $_)).LastWriteTimeUtc } -Descending | Select-Object -First 1
}

if (-not $GamePath) { $GamePath = Find-Game }
if (-not $GamePath) { throw "Wizard101 was not found. Pass its folder: -GamePath 'C:\...\Wizard101' (the folder that contains Bin)." }
$client = Get-Client $GamePath
if (-not (Test-Path -LiteralPath $client)) { throw "No Bin\WizardGraphicalClient.exe in $GamePath. Start Wizard101 once and let it finish updating." }
$GamePath = (Resolve-Path -LiteralPath $GamePath).ProviderPath.TrimEnd('\', '/')

$bits = Get-PeMachine $client
$skip = '\.(log|dmp|tmp)$'
$files = @(Get-ChildItem -LiteralPath $GamePath -Recurse -File -Force | Where-Object { $_.Name -notmatch $skip })
$bytes = 0
foreach ($file in $files) { $bytes += $file.Length }
Write-Host "Game:   $GamePath"
Write-Host "Client: $bits"
Write-Host ("Size:   {0:N1} GB in {1:N0} files" -f ($bytes / 1GB), $files.Count)
if ($bits -ne '64-bit') {
    Write-Warning "This client is $bits. Madeira has an open report of 32-bit games not starting on the iPhone 17 (issue 390). Update Wizard101 on 64-bit Windows, then run this again."
}
if ($CheckOnly) { return }
if (Get-Process -Name 'WizardGraphicalClient', 'WizardLauncher', 'Wizard101' -ErrorAction SilentlyContinue) {
    throw 'Close Wizard101 and its launcher first, so no file changes while it is copied.'
}

$manifestPath = Join-Path $Output 'manifest.json'
$full = Join-Path $Output 'Wizard101'
$update = Join-Path $Output 'Wizard101-update'
$before = @{}
if ((Test-Path -LiteralPath $manifestPath) -and (Test-Path -LiteralPath $full)) {
    (Get-Content -LiteralPath $manifestPath -Raw | ConvertFrom-Json).PSObject.Properties | ForEach-Object { $before[$_.Name] = [string]$_.Value }
}
$isUpdate = $before.Count -gt 0

$now = [ordered]@{}
$changed = @()
foreach ($file in $files) {
    $relative = $file.FullName.Substring($GamePath.Length + 1).Replace('\', '/')
    $stamp = '{0}:{1}' -f $file.Length, $file.LastWriteTimeUtc.Ticks
    $now[$relative] = $stamp
    if ($before[$relative] -ne $stamp) { $changed += [pscustomobject]@{ File = $file; Relative = $relative } }
}
$gone = @($before.Keys | Where-Object { -not $now.Contains($_) } | Sort-Object)

$need = 0
foreach ($entry in $changed) { $need += $entry.File.Length }
if ($isUpdate) { $need *= 2 }
New-Item -ItemType Directory -Force -Path $Output | Out-Null
$free = ([IO.DriveInfo](Resolve-Path -LiteralPath $Output).ProviderPath).AvailableFreeSpace
if ($free -lt $need) { throw ("Not enough space in {0}: needs {1:N1} GB, {2:N1} GB free." -f $Output, ($need / 1GB), ($free / 1GB)) }

# The update folder only ever holds the newest changes.
if (Test-Path -LiteralPath $update) { Remove-Item -LiteralPath $update -Recurse -Force }
$targets = @($full)
if ($isUpdate) { $targets += Join-Path $update 'files' }
$done = 0
foreach ($entry in $changed) {
    foreach ($target in $targets) {
        $destination = Join-Path $target $entry.Relative
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destination) | Out-Null
        Copy-Item -LiteralPath $entry.File.FullName -Destination $destination -Force
    }
    $done++
    Write-Progress -Activity 'Copying Wizard101' -Status $entry.Relative -PercentComplete (100 * $done / $changed.Count)
}
foreach ($relative in $gone) {
    $old = Join-Path $full $relative
    if (Test-Path -LiteralPath $old) { Remove-Item -LiteralPath $old -Force }
}
if ($isUpdate -and ($changed.Count -or $gone.Count)) {
    # Runs on the phone, in Madeira's cmd.exe. Files on iOS replaces a folder instead of merging
    # it, which would delete the rest of the game.
    New-Item -ItemType Directory -Force -Path $update | Out-Null
    $batch = @('@echo off', 'cd /d "%~dp0"', 'if not exist ..\Wizard101\Bin\WizardGraphicalClient.exe goto missing')
    # Only commands built into cmd: Madeira 0.3.6 hides xcopy and robocopy unless a setting shows them.
    $folders = @{}
    foreach ($entry in $changed) {
        $path = $entry.Relative.Replace('/', '\').Replace('%', '%%')
        $folder = if ($path.Contains('\')) { $path.Substring(0, $path.LastIndexOf('\')) } else { '' }
        if ($folder -and -not $folders[$folder]) {
            $folders[$folder] = $true
            $batch += 'if not exist "..\Wizard101\{0}\" md "..\Wizard101\{0}"' -f $folder
        }
        $batch += ('copy /y "files\{0}" "..\Wizard101\{0}"' -f $path), 'if errorlevel 1 goto failed'
    }
    foreach ($relative in $gone) { $batch += 'del /f /q "..\Wizard101\{0}"' -f $relative.Replace('/', '\').Replace('%', '%%') }
    $batch += 'echo Updated> result.txt', 'exit /b 0',
        ':missing', 'echo No game in drive_c\Wizard101> result.txt', 'exit /b 1',
        ':failed', 'echo Failed. Is the phone out of space?> result.txt', 'exit /b 1'
    [IO.File]::WriteAllText((Join-Path $update 'Apply-update.bat'), (($batch -join "`r`n") + "`r`n"), (New-Object Text.UTF8Encoding($false)))
}
# Written last: a run that was interrupted is redone from the start.
$now | ConvertTo-Json | Set-Content -LiteralPath $manifestPath -Encoding UTF8

if (-not $isUpdate) {
    Write-Host "Ready. Copy this folder to the phone, into Madeira > wine > drive_c:`n  $full"
} elseif ($changed.Count -or $gone.Count) {
    Write-Host ("{0} changed and {1} removed files. Copy this folder to the phone, into Madeira > wine > drive_c, then play Apply-update.bat in Madeira:`n  {2}" -f $changed.Count, $gone.Count, $update)
} else {
    Write-Host 'Nothing changed since the last run.'
}
