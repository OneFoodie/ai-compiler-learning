@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0compare-opt.ps1" %*
