param(
  [ValidateSet("Debug", "Release")]
  [string]$Config = "Release",
  [string]$LLVMBuildDir = "",
  [switch]$Clean,
  [switch]$SkipTests
)

$ErrorActionPreference = "Stop"

function Find-CMake {
  $cmd = Get-Command cmake -ErrorAction SilentlyContinue
  if ($cmd) { return $cmd.Source }

  $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
  if (Test-Path $vswhere) {
    $installs = & $vswhere -all -products * -property installationPath
    foreach ($vs in $installs) {
      $candidate = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
      if (Test-Path $candidate) { return $candidate }
    }
  }
  throw "未找到 cmake：请安装 CMake，或安装带 C++ 工作负载的 Visual Studio"
}

$root = $PSScriptRoot
if ([string]::IsNullOrEmpty($LLVMBuildDir)) {
  $LLVMBuildDir = Join-Path (Split-Path $root -Parent) "llvm-build"
}
$buildDir = Join-Path $root "build"
$cmake = Find-CMake
$ctest = Join-Path (Split-Path $cmake -Parent) "ctest.exe"

if ($Clean -and (Test-Path $buildDir)) {
  Remove-Item -Recurse -Force $buildDir
}

Write-Host "==> configure (LLVM_BUILD_DIR=$LLVMBuildDir)" -ForegroundColor Cyan
& $cmake -S $root -B $buildDir "-DLLVM_BUILD_DIR=$LLVMBuildDir"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "==> build ($Config)" -ForegroundColor Cyan
& $cmake --build $buildDir --config $Config
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

if (-not $SkipTests) {
  Write-Host "==> test" -ForegroundColor Cyan
  & $ctest --test-dir $buildDir -C $Config --output-on-failure
  if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

Write-Host "==> done" -ForegroundColor Green
