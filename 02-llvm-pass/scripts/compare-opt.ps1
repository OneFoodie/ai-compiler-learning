param(
  [string[]]$Examples = @("basic", "loop", "functions", "opt_demo", "nested", "gvn", "licm", "integrated"),
  [string]$Clang = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path $PSScriptRoot -Parent
$generator = Join-Path $root "build\Debug\mini_llvm.exe"
$optimizer = Join-Path $root "build\Debug\mini_opt.exe"
if (-not (Test-Path $generator)) {
  throw "未找到 $generator，请先在 02-llvm-pass 下运行 .\build.cmd"
}
if (-not (Test-Path $optimizer)) {
  throw "未找到 $optimizer，请先在 02-llvm-pass 下运行 .\build.cmd"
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

$outDir = Join-Path $root "build\opt"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Count-Lines($path) { (Get-Content $path).Count }
function Count-Pattern($path, $pattern) {
  @(Get-Content $path | Select-String -Pattern $pattern).Count
}

foreach ($name in $Examples) {
  $src = Join-Path $root "examples\$name.mini"
  $beforeLl = Join-Path $outDir "$name.before.ll"
  $oursLl = Join-Path $outDir "$name.ours.ll"
  $afterLl = Join-Path $outDir "$name.after.ll"
  $beforeExe = Join-Path $outDir "$name.before.exe"
  $oursExe = Join-Path $outDir "$name.ours.exe"
  $afterExe = Join-Path $outDir "$name.after.exe"

  & $generator $src -o $beforeLl
  if ($LASTEXITCODE -ne 0) { throw "mini_llvm 生成 IR 失败: $name" }

  & $optimizer $beforeLl -o $oursLl
  if ($LASTEXITCODE -ne 0) { throw "mini_opt 优化 IR 失败: $name" }

  & $Clang -Wno-override-module -O2 -S -emit-llvm -x ir $beforeLl -o $afterLl
  if ($LASTEXITCODE -ne 0) { throw "clang -O2 优化 IR 失败: $name" }

  & $Clang -Wno-override-module -x ir $beforeLl -o $beforeExe
  if ($LASTEXITCODE -ne 0) { throw "编译优化前 IR 失败: $name" }
  & $Clang -Wno-override-module -x ir $oursLl -o $oursExe
  if ($LASTEXITCODE -ne 0) { throw "编译 mini_opt 输出 IR 失败: $name" }
  & $Clang -Wno-override-module -x ir $afterLl -o $afterExe
  if ($LASTEXITCODE -ne 0) { throw "编译优化后 IR 失败: $name" }

  $beforeOut = @(& $beforeExe)
  $oursOut = @(& $oursExe)
  $afterOut = @(& $afterExe)
  $oursSame = (($beforeOut -join "`n") -eq ($oursOut -join "`n"))
  $afterSame = (($beforeOut -join "`n") -eq ($afterOut -join "`n"))

  Write-Host "=== $name ==="
  Write-Host ("  tools : lines {0} -> {1} | alloca {2} -> {3} | br {4} -> {5} | @g. {6} -> {7} | same: {8}" -f `
    (Count-Lines $beforeLl), (Count-Lines $afterLl), `
    (Count-Pattern $beforeLl '\balloca\b'), (Count-Pattern $afterLl '\balloca\b'), `
    (Count-Pattern $beforeLl '^\s*br '), (Count-Pattern $afterLl '^\s*br '), `
    (Count-Pattern $beforeLl '@g\.'), (Count-Pattern $afterLl '@g\.'), $afterSame)
  Write-Host ("  ours  : lines {0} -> {1} | alloca {2} -> {3} | br {4} -> {5} | @g. {6} -> {7} | same: {8}" -f `
    (Count-Lines $beforeLl), (Count-Lines $oursLl), `
    (Count-Pattern $beforeLl '\balloca\b'), (Count-Pattern $oursLl '\balloca\b'), `
    (Count-Pattern $beforeLl '^\s*br '), (Count-Pattern $oursLl '^\s*br '), `
    (Count-Pattern $beforeLl '@g\.'), (Count-Pattern $oursLl '@g\.'), $oursSame)
  Write-Host ("  output: [{0}]" -f ($beforeOut -join ", "))
  $szRaw = (Get-Item $beforeExe).Length
  $szOurs = (Get-Item $oursExe).Length
  $szTools = (Get-Item $afterExe).Length
  Write-Host ("  exe   : raw={0} B ({1:N1} KB) | mini_opt={2} B ({3:N1} KB) | clang-O2={4} B ({5:N1} KB)" -f `
    $szRaw, ($szRaw / 1KB), $szOurs, ($szOurs / 1KB), $szTools, ($szTools / 1KB))

  $beforeObj = Join-Path $outDir "$name.before.obj"
  $oursObj = Join-Path $outDir "$name.ours.obj"
  $afterObj = Join-Path $outDir "$name.after.obj"
  & $Clang -Wno-override-module -c -x ir $beforeLl -o $beforeObj
  & $Clang -Wno-override-module -c -x ir $oursLl -o $oursObj
  & $Clang -Wno-override-module -c -x ir $afterLl -o $afterObj
  Write-Host ("  obj   : raw={0} B | mini_opt={1} B | clang-O2={2} B" -f `
    (Get-Item $beforeObj).Length, (Get-Item $oursObj).Length, (Get-Item $afterObj).Length)
}
