param(
  [string[]]$Examples = @("basic", "loop", "functions", "opt_demo", "nested", "gvn", "licm", "integrated"),
  [string]$Clang = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot -Parent
$workspace = Split-Path $root -Parent
$generator = Join-Path $workspace "02-llvm-pass\build\Debug\mini_llvm.exe"
$optimizer = Join-Path $root "build\Release\mini-newpm.exe"
if (-not (Test-Path $generator)) {
  throw "未找到 $generator，请先在 02-llvm-pass 下运行 .\build.cmd"
}
if (-not (Test-Path $optimizer)) {
  throw "未找到 $optimizer，请先在 03-llvm-newpm 下运行 .\build.cmd"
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
  throw "未找到 clang.exe，请安装 LLVM 或通过 -Clang 指定路径"
}

$examplesDir = Join-Path $workspace "02-llvm-pass\examples"
$outDir = Join-Path $root "build\val"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Count-Lines($path) { (Get-Content $path | Measure-Object -Line).Lines }

foreach ($name in $Examples) {
  $src = Join-Path $examplesDir "$name.mini"
  $beforeLl = Join-Path $outDir "$name.before.ll"
  $afterLl = Join-Path $outDir "$name.after.ll"
  $beforeExe = Join-Path $outDir "$name.before.exe"
  $afterExe = Join-Path $outDir "$name.after.exe"

  & $generator $src -o $beforeLl
  if ($LASTEXITCODE -ne 0) { throw "mini_llvm 生成 IR 失败: $name" }
  & $optimizer $beforeLl -o $afterLl --stats
  if ($LASTEXITCODE -ne 0) { throw "mini-newpm 优化 IR 失败: $name" }

  & $Clang -w -x ir $beforeLl -o $beforeExe
  if ($LASTEXITCODE -ne 0) { throw "编译优化前 IR 失败: $name" }
  & $Clang -w -x ir $afterLl -o $afterExe
  if ($LASTEXITCODE -ne 0) { throw "编译 mini-newpm 输出 IR 失败: $name" }

  $beforeOut = @(& $beforeExe)
  $afterOut = @(& $afterExe)
  $same = (($beforeOut -join "`n") -eq ($afterOut -join "`n"))

  Write-Host ("=== {0} ===" -f $name)
  Write-Host ("  lines : {0} -> {1} | output same: {2} | [{3}]" -f `
    (Count-Lines $beforeLl), (Count-Lines $afterLl), $same, ($beforeOut -join ", "))
}
