@echo off
setlocal
cd /d "%~dp0"
where zig >nul 2>nul || (echo Install Zig 0.15.2 and add it to PATH. & exit /b 1)
zig cc -std=c23 -target x86_64-windows-gnu -shared -O2 -Wall -Wextra -Werror -Wno-missing-field-initializers -Wl,--subsystem,windows -s -o plugin/chatterino-plus-dock/chatterino-plus-dock.dll src/chatterino-plus-dock.c -luser32 -lgdi32 -lcomdlg32 -lshell32 -lkernel32
exit /b %errorlevel%
