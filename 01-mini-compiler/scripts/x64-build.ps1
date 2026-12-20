param(
  [Parameter(Mandatory = $true)]
  [string]$Source,
  [string]$OutDir = "",
  [string]$Clang = "",
  [switch]$Run
)

$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot -Parent
$mini = Join-Path $root "build\Debug\mini.exe"
if (-not (Test-Path $mini)) {
  throw "mini.exe not found; run build.cmd first"
}
if (-not (Test-Path $Source)) {
  throw "source file not found: $Source"
}
if (-not $OutDir) {
  $OutDir = Join-Path $root "build\x64"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (-not $Clang) {
  $candidates = @("C:\Program Files\LLVM\bin\clang.exe")
  $cmd = Get-Command clang -ErrorAction SilentlyContinue
  if ($cmd) { $candidates = @($cmd.Source) + $candidates }
  foreach ($c in $candidates) {
    if (Test-Path $c) { $Clang = $c; break }
  }
}
if (-not $Clang -or -not (Test-Path $Clang)) {
  throw "clang.exe not found; install LLVM or pass -Clang"
}

$name = [System.IO.Path]::GetFileNameWithoutExtension($Source)
$asm = Join-Path $OutDir "$name.s"
$obj = Join-Path $OutDir "$name.obj"
$runtimeObj = Join-Path $OutDir "runtime.obj"
$exe = Join-Path $OutDir "$name.exe"

& $mini --x64 $Source -o $asm
if ($LASTEXITCODE -ne 0) { throw "mini --x64 failed" }

# runtime 随源码更新，始终重新编译
& $Clang -target x86_64-pc-windows-msvc -c (Join-Path $root "src\x64_runtime.c") -o $runtimeObj
if ($LASTEXITCODE -ne 0) { throw "runtime compile failed" }

& $Clang -target x86_64-pc-windows-msvc -c $asm -o $obj
if ($LASTEXITCODE -ne 0) { throw "assembly compile failed" }

& $Clang -target x86_64-pc-windows-msvc $obj $runtimeObj -o $exe
if ($LASTEXITCODE -ne 0) { throw "link failed" }

Write-Host "asm: $asm"
Write-Host "exe: $exe"
if ($Run) { & $exe }
