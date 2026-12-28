@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "DOCK_DEST=%ProgramData%\obs-studio\plugins\chatterino-plus-dock"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop'; $dst=$env:DOCK_DEST;" ^
  "if(Get-Process obs64,obs32 -ErrorAction SilentlyContinue){throw 'Close OBS completely before uninstalling.'};" ^
  "foreach($p in @((Split-Path (Split-Path $dst)),(Split-Path $dst),$dst,($dst+'\data'))){" ^
  "  if((Test-Path -LiteralPath $p) -and ((Get-Item -Force -LiteralPath $p).Attributes -band [IO.FileAttributes]::ReparsePoint)){throw 'Unexpected link in installation path.'}" ^
  "};" ^
  "foreach($file in 'chatterino-plus-dock.dll','data\manifest.json'){" ^
  "  $path=$dst+'\'+$file; if([IO.File]::Exists($path)){[IO.File]::Delete($path)}" ^
  "}"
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
