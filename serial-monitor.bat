@echo off
set "MAP_PORT=%~1"
if not defined MAP_PORT set "MAP_PORT=COM4"
title MAP serial monitor (%MAP_PORT%) - close before flashing
"%USERPROFILE%\.platformio\penv\Scripts\pio.exe" device monitor -p %MAP_PORT% -b 115200 --filter direct
pause
