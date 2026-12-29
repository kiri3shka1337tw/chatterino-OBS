@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "DOCK_SOURCE=%~dp0plugin\chatterino-plus-dock"
set "DOCK_BASE=%ProgramData%\obs-studio"
set "DOCK_UPDATER=%~dp0src\update.ps1"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop';" ^
  "$name='chatterino-plus-dock'; $src=$env:DOCK_SOURCE; $base=$env:DOCK_BASE;" ^
  "$dst=$base+'\plugins\'+$name; $backups=$base+'\'+$name+'-backups';" ^
  "$files=@(($name+'.dll'),'data\manifest.json');" ^
  "$guard=[Threading.Mutex]::new($false,'Global\ChatterinoPlusDockUpdate'); $locked=$false;" ^
  "try { try {$locked=$guard.WaitOne(0)} catch [Threading.AbandonedMutexException] {$locked=$true};" ^
  "if(!$locked){throw 'Another Dock installer or updater is running.'};" ^
  "if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){throw 'Close OBS completely before installation.'};" ^
  "foreach($p in @($base,($base+'\plugins'),$dst,($dst+'\data'),$backups,($dst+'\'+$files[0]),($dst+'\'+$files[1]))){" ^
  "  if((Test-Path -LiteralPath $p) -and ((Get-Item -Force -LiteralPath $p).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Unexpected link in installation path.'}" ^
  "};" ^
  ". ([scriptblock]::Create([IO.File]::ReadAllText($env:DOCK_UPDATER)));" ^
  "$recovered=Repair-DockTransaction $base; if($recovered){Write-Host $recovered};" ^
  "$id=(Get-Date -Format yyyyMMdd-HHmmss)+'-'+[guid]::NewGuid().ToString('N'); $backup=$backups+'\'+$id;" ^
  "$done=@(); $staged=@{};" ^
  "try {" ^
  "  foreach($file in $files){" ^
  "    $inputFile=$src+'\'+$file; $target=$dst+'\'+$file;" ^
  "    if(!(Test-Path -LiteralPath $inputFile -PathType Leaf)){throw 'Extract the entire ZIP archive first.'};" ^
  "    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target));" ^
  "    $tmp=$target+'.'+$id+'.tmp'; [IO.File]::Copy($inputFile,$tmp); $staged[$file]=$tmp;" ^
  "    if((Get-FileHash -LiteralPath $inputFile).Hash -ne (Get-FileHash -LiteralPath $tmp).Hash){throw 'Copy verification failed.'}" ^
  "  };" ^
  "  $m=[IO.File]::ReadAllText($staged[$files[1]]) | ConvertFrom-Json;" ^
  "  $dll=[IO.File]::ReadAllBytes($staged[$files[0]]);" ^
  "  if($m.id -ne 'local.chatterino-plus-dock' -or $m.os_arch -ne 'windows-x64' -or $m.version -notmatch '^\d+\.\d+\.\d+$' -or" ^
  "     $dll.Length -lt 1024 -or [BitConverter]::ToUInt16($dll,0) -ne 0x5a4d -or" ^
  "     ![Text.Encoding]::ASCII.GetString($dll).Contains($m.version+': native dock container registered.')){throw 'Wrong plugin or manifest version.'};" ^
  "  if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){throw 'Close OBS completely before installation.'};" ^
  "  if([IO.File]::Exists($dst+'\'+$files[0]) -and [IO.File]::Exists($dst+'\'+$files[1])){" ^
  "    $transaction=Start-DockTransaction $base $dll ([IO.File]::ReadAllBytes($staged[$files[1]]));" ^
  "    $backup=$transaction.Dir; Complete-DockTransaction $base $transaction" ^
  "  } else { foreach($file in $files){" ^
  "    $target=$dst+'\'+$file; $old=$backup+'\'+$file;" ^
  "    if([IO.File]::Exists($target)){" ^
  "      [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($old));" ^
  "      [IO.File]::Replace($staged[$file],$target,$old)" ^
  "    } else { [IO.File]::Move($staged[$file],$target) };" ^
  "    $done+=$file" ^
  "  } }" ^
  "} catch {" ^
  "  foreach($file in $done){" ^
  "    $target=$dst+'\'+$file; $old=$backup+'\'+$file;" ^
  "    if([IO.File]::Exists($old)){[IO.File]::Copy($old,$target,$true)} else {[IO.File]::Delete($target)}" ^
  "  }; throw" ^
  "} finally {" ^
  "  foreach($tmp in $staged.Values){[IO.File]::Delete($tmp)};" ^
  "  if([IO.Directory]::Exists($backup)){Write-Host 'Backup:' $backup}" ^
  "}; Write-Host 'Chatterino+ Dock' $m.version 'by kiri3shka1337 installed. Start OBS and enable Chatterino+ in Docks.'" ^
  "} finally {if($locked){$guard.ReleaseMutex()}; $guard.Dispose()}"
if errorlevel 1 (
  echo Installation failed. If access was denied, run as administrator.
  pause
  exit /b 1
)
pause
exit /b 0
