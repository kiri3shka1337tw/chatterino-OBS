@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "DOCK_DEST=%ProgramData%\obs-studio\plugins\chatterino-plus-dock"
set "DOCK_BASE=%ProgramData%\obs-studio"
set "DOCK_UPDATER=%~dp0src\update.ps1"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop'; $dst=$env:DOCK_DEST;" ^
  "$guard=[Threading.Mutex]::new($false,'Global\ChatterinoPlusDockUpdate'); $locked=$false;" ^
  "try { try {$locked=$guard.WaitOne(0)} catch [Threading.AbandonedMutexException] {$locked=$true};" ^
  "if(!$locked){throw 'Another Dock installer or updater is running.'};" ^
  "if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){throw 'Close OBS completely before uninstalling.'};" ^
  "foreach($p in @((Split-Path (Split-Path $dst)),(Split-Path $dst),$dst,($dst+'\data'))){" ^
  "  if((Test-Path -LiteralPath $p) -and ((Get-Item -Force -LiteralPath $p).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Unexpected link in installation path.'}" ^
  "};" ^
  ". ([scriptblock]::Create([IO.File]::ReadAllText($env:DOCK_UPDATER)));" ^
  "$recovered=Repair-DockTransaction $env:DOCK_BASE; if($recovered){Write-Host $recovered};" ^
  "foreach($file in 'chatterino-plus-dock.dll','data\manifest.json'){" ^
  "  $path=$dst+'\'+$file; if([IO.File]::Exists($path)){[IO.File]::Delete($path)}" ^
  "}" ^
  "} finally {if($locked){$guard.ReleaseMutex()}; $guard.Dispose()}"
if errorlevel 1 (
  echo Removal failed. If access was denied, run as administrator.
  pause
  exit /b 1
)
rd "%DOCK_DEST%\data" 2>nul
rd "%DOCK_DEST%" 2>nul
echo Chatterino+ Dock removed. Settings and backups have been kept.
pause
exit /b 0
