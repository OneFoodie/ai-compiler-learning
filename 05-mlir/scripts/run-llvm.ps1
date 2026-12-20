param(
  [string]$Source = "examples\sum_loop.c",
  [string]$OutDir = "build\llvm-out"
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
$repoRoot = Split-Path $root -Parent
$sourcePath = if ([System.IO.Path]::IsPathRooted($Source)) { $Source } else { Join-Path $root $Source }
$outPath = if ([System.IO.Path]::IsPathRooted($OutDir)) { $OutDir } else { Join-Path $root $OutDir }
New-Item -ItemType Directory -Force -Path $outPath | Out-Null

$frontend = Join-Path $root "build\tools\Release\mini-frontend.exe"
$opt = Join-Path $root "build\tools\Release\mini-opt.exe"
$translate = Join-Path $repoRoot "llvm-build\Release\bin\mlir-translate.exe"
$clang = "C:\Program Files\LLVM\bin\clang.exe"
$runtime = Join-Path $root "runtime\mini_runtime.c"

function Invoke-Capture([string]$exe, [string]$argLine) {
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $exe
  $psi.Arguments = $argLine
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $proc = [System.Diagnostics.Process]::Start($psi)
  $stdout = $proc.StandardOutput.ReadToEnd()
  $stderr = $proc.StandardError.ReadToEnd()
  $proc.WaitForExit()
  if ($proc.ExitCode -ne 0) {
    throw "$exe failed (exit $($proc.ExitCode)): $stderr"
  }
  return $stdout
}

$frontendMlir = Join-Path $outPath "frontend.mlir"
$llvmDialect = Join-Path $outPath "llvm_dialect.mlir"
$llvmIR = Join-Path $outPath "program.ll"
$exe = Join-Path $outPath "mini_program.exe"

$mlirText = Invoke-Capture $frontend ('"' + $sourcePath + '"')
[System.IO.File]::WriteAllText($frontendMlir, $mlirText, (New-Object System.Text.UTF8Encoding($false)))

$pipelineArgs = '"' + $frontendMlir + '" --mini-const-prop --mini-cse --mini-dce ' +
  '--mini-lower-to-arith --mini-lower-print ' +
  '--convert-scf-to-cf --finalize-memref-to-llvm --convert-arith-to-llvm ' +
  '--convert-cf-to-llvm --convert-func-to-llvm --reconcile-unrealized-casts'
$llvmText = Invoke-Capture $opt $pipelineArgs
[System.IO.File]::WriteAllText($llvmDialect, $llvmText, (New-Object System.Text.UTF8Encoding($false)))

& $translate --mlir-to-llvmir $llvmDialect -o $llvmIR
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

& $clang --target=x86_64-pc-windows-msvc -O0 $llvmIR $runtime -o $exe
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "==> run $exe" -ForegroundColor Cyan
& $exe
$programExit = $LASTEXITCODE
Write-Host "==> program exit code: $programExit (examples/sum_loop.c 的 main 返回 15，因此预期为 15)" -ForegroundColor Green
exit 0
