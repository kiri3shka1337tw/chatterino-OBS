param([string]$Package=(Split-Path $PSScriptRoot))
$ErrorActionPreference='Stop'
$root=Join-Path ([IO.Path]::GetTempPath()) ("Dock install "+[guid]::NewGuid())
$src=Join-Path $root 'package'
$oldData=$env:ProgramData
$name='chatterino-plus-dock'
$dll="$name.dll"
$json='data\manifest.json'
function Run-Installer($script,[bool]$success) {
    Push-Location $src
    try {
        $output=& $env:ComSpec /d /c "$script <nul 2>&1"
        if(($LASTEXITCODE -eq 0) -ne $success){throw "$script returned $LASTEXITCODE : $output"}
    } finally { Pop-Location }
}
function Check-OldFiles {
    if([IO.File]::ReadAllText("$dst\$dll") -ne 'old DLL' -or
       [IO.File]::ReadAllText("$dst\$json") -ne 'old JSON'){throw 'Previous installation changed'}
}
try {
    $env:ProgramData=Join-Path $root 'sandbox'
    $dst="$env:ProgramData\obs-studio\plugins\$name"
    $payload="$src\plugin\$name"
    [void][IO.Directory]::CreateDirectory("$payload\data")
    [void][IO.Directory]::CreateDirectory("$dst\data")
    foreach($file in 'INSTALL.cmd','UNINSTALL.cmd'){Copy-Item -LiteralPath "$Package\$file" -Destination $src}
    [void][IO.Directory]::CreateDirectory("$src\src")
    Copy-Item -LiteralPath "$Package\src\update.ps1" -Destination "$src\src"
    Copy-Item -LiteralPath "$Package\plugin\$name\$dll" -Destination $payload
    [IO.File]::WriteAllText("$dst\$dll",'old DLL')
    [IO.File]::WriteAllText("$dst\$json",'old JSON')
    [IO.File]::WriteAllText("$dst\keep.txt",'unrelated')
    Run-Installer INSTALL.cmd $false
    Check-OldFiles
    [IO.File]::WriteAllText("$payload\$json",'{}')
    Run-Installer INSTALL.cmd $false
    Check-OldFiles
    Copy-Item -LiteralPath "$Package\plugin\$name\$json" -Destination "$payload\data" -Force
    [IO.File]::WriteAllText("$payload\$dll",'bad DLL')
    Run-Installer INSTALL.cmd $false
    Check-OldFiles
    Copy-Item -LiteralPath "$Package\plugin\$name\$dll" -Destination $payload -Force
    $lock=[IO.File]::Open("$dst\$json",'Open','Read','Read')
    try { Run-Installer INSTALL.cmd $false } finally { $lock.Dispose() }
    Check-OldFiles
    $backupRoot="$env:ProgramData\obs-studio\$name-backups"
    if(!(Get-ChildItem -LiteralPath $backupRoot -Recurse -Filter $dll -File)){
        throw 'The test did not reach the rollback after DLL replacement'
    }
    # A previous process stopped after replacing only the DLL. The real installer
    # must recover first rather than overwrite or discard the pending journal.
    . "$Package\src\update.ps1"
    $transaction=Start-DockTransaction "$env:ProgramData\obs-studio" ([IO.File]::ReadAllBytes("$payload\$dll")) ([IO.File]::ReadAllBytes("$payload\$json"))
    [IO.File]::Replace($transaction.NewDll,"$dst\$dll",[NullString]::Value)
    Run-Installer INSTALL.cmd $true
    if(Test-Path -LiteralPath $transaction.Journal){throw 'Installer left pending recovery'}
    foreach($file in $dll,$json){
        if((Get-FileHash -LiteralPath "$payload\$file").Hash -ne (Get-FileHash -LiteralPath "$dst\$file").Hash){
            throw "Wrong installed $file"
        }
    }
    $backups=Get-ChildItem -LiteralPath $backupRoot -Directory
    if(!($backups | Where-Object {
        (Test-Path -LiteralPath "$($_.FullName)\$json") -and
        [IO.File]::ReadAllText("$($_.FullName)\$dll") -eq 'old DLL' -and
        [IO.File]::ReadAllText("$($_.FullName)\$json") -eq 'old JSON'
    })){throw 'Backup missing'}
    Run-Installer UNINSTALL.cmd $true
    if((Test-Path "$dst\$dll") -or (Test-Path "$dst\$json") -or !(Test-Path "$dst\keep.txt")){
        throw 'Incorrect removal'
    }
    Run-Installer INSTALL.cmd $true
    if(!(Test-Path "$dst\$dll") -or !(Test-Path "$dst\$json")){throw 'Clean installation failed'}
    'PASS: incomplete package, bad manifest/DLL, locked manifest, rollback, interrupted install recovery, backup, uninstall, clean install'
} finally {
    $env:ProgramData=$oldData
    if(Test-Path -LiteralPath $root){Remove-Item -LiteralPath $root -Recurse -Force}
}
