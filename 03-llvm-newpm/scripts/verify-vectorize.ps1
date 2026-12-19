param(
  [string]$Clang = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot -Parent
$optimizer = Join-Path $root "build\Release\mini-newpm.exe"
$source = Join-Path $root "examples\vectorize.ll"
if (-not (Test-Path $optimizer)) {
  throw "mini-newpm.exe not found; run build.cmd first"
}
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

$outDir = Join-Path $root "build\vec"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$afterLl = Join-Path $outDir "vectorize.after.ll"
$beforeExe = Join-Path $outDir "vectorize.before.exe"
$afterExe = Join-Path $outDir "vectorize.after.exe"

& $Clang -w -x ir $source -o $beforeExe
if ($LASTEXITCODE -ne 0) { throw "failed to compile original IR" }

& $optimizer $source -o $afterLl --passes="function(mini-loop-vectorize)" --stats
if ($LASTEXITCODE -ne 0) { throw "mini-newpm vectorization failed" }

& $Clang -w -x ir $afterLl -o $afterExe
if ($LASTEXITCODE -ne 0) { throw "failed to compile vectorized IR" }

$beforeOut = @(& $beforeExe)
$afterOut = @(& $afterExe)
$same = (($beforeOut -join "`n") -eq ($afterOut -join "`n"))
$hasVec = ((Select-String -Path $afterLl -Pattern "<4 x double>" -Quiet) -eq $true)

Write-Host ("output before : [{0}]" -f ($beforeOut -join ", "))
Write-Host ("output after  : [{0}]" -f ($afterOut -join ", "))
Write-Host ("same output   : {0} | has vector IR: {1}" -f $same, $hasVec)
if (-not $same -or -not $hasVec) { exit 1 }
