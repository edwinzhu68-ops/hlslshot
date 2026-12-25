@echo off
rem Renders the three example scenes into the folder "out".
setlocal
cd /d "%~dp0"
if not exist build\hlslshot.exe call .\build.cmd || exit /b 1
.\build\hlslshot.exe examples\diorama\scene.txt -o out\diorama.png || exit /b 1
.\build\hlslshot.exe examples\balloon\scene.txt -o out\balloon\frame.png || exit /b 1
.\build\hlslshot.exe examples\explosion\scene.txt -o out\explosion\frame.png || exit /b 1
