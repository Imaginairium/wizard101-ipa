# Runs tools/Prepare-Wizard101.ps1 on a made-up install: first copy, a patch, no change, a 32-bit client.
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot '../tools/Prepare-Wizard101.ps1'
$root = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid())
$game = Join-Path $root 'My Games/Wizard101'
$out = Join-Path $root 'out'
$failed = 0
function Need($ok, $what) { if ($ok) { "ok    $what" } else { "FAIL  $what"; $script:failed++ } }
function Write-Client([int]$Machine) {
    $b = New-Object byte[] 256
    $b[0] = 0x4D; $b[1] = 0x5A; $b[0x3C] = 0x80; $b[0x80] = 0x50; $b[0x81] = 0x45
    [BitConverter]::GetBytes([uint16]$Machine).CopyTo($b, 0x84)
    [IO.File]::WriteAllBytes((Join-Path $game 'Bin/WizardGraphicalClient.exe'), $b)
}
try {
    foreach ($d in 'Bin', 'Data/GameData') { New-Item -ItemType Directory -Force (Join-Path $game $d) | Out-Null }
    Write-Client 0x8664
    Set-Content (Join-Path $game 'Data/GameData/Root.wad') 'one'
    [IO.File]::WriteAllText((Join-Path $game 'Data/GameData/[Old] Zone.wad'), 'old')
    Set-Content (Join-Path $game 'Bin/WizardClient.log') 'private'

    $text = & $script -GamePath $game -Output $out -CheckOnly 6>&1 | Out-String
    Need ($text -match '64-bit') 'reads a 64-bit client'
    Need (-not (Test-Path $out)) '-CheckOnly copies nothing'

    & $script -GamePath $game -Output $out 6>$null
    Need (Test-Path "$out/Wizard101/Data/GameData/Root.wad") 'first run copies the game'
    Need (Test-Path -LiteralPath "$out/Wizard101/Data/GameData/[Old] Zone.wad") 'brackets in a file name are fine'
    Need (-not (Test-Path "$out/Wizard101/Bin/WizardClient.log")) 'logs stay behind'
    Need (-not (Test-Path "$out/Wizard101-update")) 'no update folder on the first run'

    Set-Content (Join-Path $game 'Data/GameData/Root.wad') 'two, patched'
    New-Item -ItemType Directory (Join-Path $game 'Data/GameData/100% New') | Out-Null
    Set-Content (Join-Path $game 'Data/GameData/100% New/New.wad') 'new'
    Set-Content (Join-Path $game 'top.txt') 'top'
    Remove-Item -LiteralPath (Join-Path $game 'Data/GameData/[Old] Zone.wad')
    $text = & $script -GamePath $game -Output $out 6>&1 | Out-String
    $names = @(Get-ChildItem "$out/Wizard101-update" -Recurse -File | ForEach-Object Name | Sort-Object)
    Need (($names -join ',') -eq 'Apply-update.bat,New.wad,Root.wad,top.txt') 'a patch copies only what changed'
    Need ((Get-Content "$out/Wizard101/Data/GameData/Root.wad") -eq 'two, patched') 'the full copy is patched too'
    Need (-not (Test-Path -LiteralPath "$out/Wizard101/Data/GameData/[Old] Zone.wad")) 'a removed file leaves the full copy'
    $batch = Get-Content -Raw "$out/Wizard101-update/Apply-update.bat"
    Need ($batch.Contains('del /f /q "..\Wizard101\Data\GameData\[Old] Zone.wad"')) 'and the update deletes it on the phone'
    if ($env:KEEP_UPDATE) { Copy-Item -Recurse "$out/Wizard101-update" $env:KEEP_UPDATE }

    $text = & $script -GamePath $game -Output $out 6>&1 | Out-String
    Need ($text -match 'Nothing changed') 'a third run finds nothing to do'

    Write-Client 0x014C
    $text = & $script -GamePath $game -Output $out -CheckOnly 3>&1 6>&1 | Out-String
    Need ($text -match '32-bit' -and $text -match '390') 'warns about a 32-bit client'

    $message = ''
    try { & $script -GamePath $root -Output $out 6>$null } catch { $message = "$_" }
    Need ($message -match 'No Bin') 'says so when the folder is wrong'
} finally { Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue }
exit $failed
