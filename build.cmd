@echo off
rem Needs gcc + windres on PATH (portable: https://github.com/skeeto/w64devkit). Exit RamMeter first.
cd /d "%~dp0"
windres rammeter.rc -O coff -o rammeter.res || exit /b 1
gcc -Os -Wall -fno-tree-loop-distribute-patterns -s -nostdlib -mwindows -Wl,-e,entry -o RamMeter.exe rammeter.c rammeter.res -lkernel32 -luser32 -lgdi32 -ladvapi32 -lshell32 || exit /b 1
del rammeter.res
