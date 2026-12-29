# Exercises real file replacement/recovery in a new temporary directory only.
param([string]$CrashRoot)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\..\src\update.ps1"
if($CrashRoot){
    if((Split-Path -Leaf $CrashRoot) -notmatch '^Dock recovery [0-9a-f]{32}$'){
        throw 'Unexpected child fixture'
    }
    $p=Start-DockTransaction $CrashRoot ([Text.Encoding]::UTF8.GetBytes('new DLL')) ([Text.Encoding]::UTF8.GetBytes('new manifest'))
    [IO.File]::Replace($p.NewDll,$p.Dll,[NullString]::Value)
    # Exit the test child without executing a catch/finally around the replacement.
    [Environment]::Exit(17)
}
$root=Join-Path ([IO.Path]::GetTempPath()) ('Dock recovery '+[guid]::NewGuid().ToString('N'))
$dir=$root+'\plugins\chatterino-plus-dock'
$dll=$dir+'\chatterino-plus-dock.dll'
$json=$dir+'\data\manifest.json'
$oldDll=[Text.Encoding]::UTF8.GetBytes('old DLL')
$oldJson=[Text.Encoding]::UTF8.GetBytes('old manifest')
$newDll=[Text.Encoding]::UTF8.GetBytes('new DLL')
$newJson=[Text.Encoding]::UTF8.GetBytes('new manifest')
function Assert-Pair($expectedDll,$expectedJson) {
    if([IO.File]::ReadAllText($dll) -cne $expectedDll -or [IO.File]::ReadAllText($json) -cne $expectedJson){
        throw 'Incorrect installed pair'
    }
}
function Reset-Pair {
    [IO.File]::WriteAllBytes($dll,$oldDll)
    [IO.File]::WriteAllBytes($json,$oldJson)
}
function Assert-Clean($p) {
    if(Test-Path -LiteralPath $p.Journal){throw 'Journal remains'}
    if(Get-ChildItem -LiteralPath $p.Dir -Recurse -File | Where-Object Extension -eq '.tmp'){
        throw 'Staging file remains'
    }
}
try {
    [void][IO.Directory]::CreateDirectory($dir+'\data')
    foreach($stage in 'before-first','after-dll','after-both','missing-dll'){
        Reset-Pair
        $p=Start-DockTransaction $root $newDll $newJson
        # Simulate sudden process termination without running the usual catch.
        if($stage -in 'after-dll','after-both'){
            [IO.File]::Replace($p.NewDll,$dll,[NullString]::Value)
        }
        if($stage -eq 'after-both'){[IO.File]::Replace($p.NewJson,$json,[NullString]::Value)}
        if($stage -eq 'missing-dll'){[IO.File]::Delete($dll)}
        $result=Repair-DockTransaction $root
        if($stage -eq 'after-both'){
            Assert-Pair 'new DLL' 'new manifest'
            if($result -cne 'Recovered completed update'){throw 'Completed pair not recognized'}
        } else {
            Assert-Pair 'old DLL' 'old manifest'
            if($result -cne 'Recovered interrupted update (rolled back)'){throw 'Wrong recovery result'}
        }
        Assert-Clean $p
        if(Repair-DockTransaction $root){throw 'Recovery is not idempotent'}
    }
    Reset-Pair
    & "$PSHOME\powershell.exe" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File $PSCommandPath -CrashRoot $root
    if($LASTEXITCODE -ne 17){throw 'Crash child did not reach the interruption point'}
    Assert-Pair 'new DLL' 'old manifest'
    if((Repair-DockTransaction $root) -cne 'Recovered interrupted update (rolled back)'){throw 'Child interruption not recovered'}
    Assert-Pair 'old DLL' 'old manifest'
    if(Test-Path -LiteralPath "$root\chatterino-plus-dock-backups\pending.json"){throw 'Crash journal remains'}
    Reset-Pair
    $p=Start-DockTransaction $root $newDll $newJson
    [IO.File]::Replace($p.NewDll,$dll,[NullString]::Value)
    [IO.File]::WriteAllText($p.OldDll,'corrupt')
    $failed=$false
    try { Repair-DockTransaction $root } catch { $failed=$true }
    if(!$failed -or !(Test-Path -LiteralPath $p.Journal)){throw 'Invalid backup accepted'}
    Assert-Pair 'new DLL' 'old manifest'
    [IO.File]::WriteAllBytes($p.OldDll,$oldDll)
    [void](Repair-DockTransaction $root)
    Assert-Pair 'old DLL' 'old manifest'
    Assert-Clean $p
    Reset-Pair
    $p=Start-DockTransaction $root $newDll $newJson
    [IO.File]::WriteAllText($dll,'other installer DLL')
    $failed=$false
    try { Repair-DockTransaction $root } catch { $failed=$true }
    if(!$failed -or !(Test-Path -LiteralPath $p.Journal)){throw 'Unrelated DLL overwritten'}
    Assert-Pair 'other installer DLL' 'old manifest'
    [IO.File]::WriteAllBytes($dll,$oldDll)
    [void](Repair-DockTransaction $root)
    Assert-Clean $p
    $status=$root+'\update-status.txt'
    Write-DockStatus $status 'First result'
    Write-DockStatus $status "Failed: locked`nfile"
    if([IO.File]::ReadAllText($status) -notmatch 'Failed: locked file$'){throw 'Wrong persisted status'}
    'PASS: interrupted transaction, abrupt child exit, completed pair, missing file, invalid backup, conflict, repeat recovery, status'
} finally {
    # Delete only the newly created fixture, never actual ProgramData/install.
    if(Test-Path -LiteralPath $root){
        $resolved=(Resolve-Path -LiteralPath $root).Path
        if($resolved -ne $root -or (Split-Path -Leaf $resolved) -notmatch '^Dock recovery [0-9a-f]{32}$'){
            throw 'Unexpected test fixture path'
        }
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}
