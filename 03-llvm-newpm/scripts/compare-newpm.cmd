@echo off
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0compare-newpm.ps1" %*
