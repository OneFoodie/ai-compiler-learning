# P3：MLIR 学习工程

按学习路线进入 P3：MLIR Toy tutorial + 自定义 dialect + 渐进式 lowering + AI 编译器主线（tensor / linalg / memref 与量化）。

## 进度

- [x] P3-1：MLIR 环境与第一个自定义 dialect
  - 在本地 `../llvm-build` 中启用并构建 `mlir-opt` / `mlir-translate`
  - 自定义 `mini` dialect：`mini.constant / mini.add / mini.mul`
  - 支持自定义 parser/printer、Verifier、常量折叠（`hasFolder`）
  - `mini-opt` 解析/打印 `.mlir`，支持 `--canonicalize` 自动折叠常量
- [x] P3-2：Toy 风格完整前端：C 风格 mini 子集 AST → MLIR IR
  - 手写 Lexer + Recursive Descent Parser + AST
  - 支持：多个 `int` 函数与参数、局部变量、赋值、`while`、`if/else`、函数调用、`print(...)`、`return`、一元负号、四则运算与比较运算
  - MLIRGen 生成：
    - 函数：`func.func` / `func.call` / `func.return`
    - 变量：函数入口 `memref.alloca` + `memref.load` / `memref.store`
    - 控制流：`scf.if` / `scf.while` + `scf.condition` / `scf.yield`
    - 运算：`mini.constant / mini.add / mini.sub / mini.mul / mini.div`、`arith.cmpi`
    - 输出：`mini.print`
  - `mini-frontend` 输出可被 `mini-opt` 正常解析和验证
- [x] P3-3：Pass 与模式重写
  - `mini-const-prop`：常量折叠、常量传播与代数化简模式（`x+0`、`x-0`、`x-x`、`x*0`、`x*1`、`x/1`，以及 `mini.add/sub/mul/div` 常量折叠）
  - `mini-cse`：块内公共子表达式消除，支持 `mini.add` / `mini.mul` 交换律和 `mini.constant` 去重
  - `mini-dce`：基于 `isOpTriviallyDead` 迭代删除无副作用且结果未使用的指令（保留 `mini.print`）
  - `mini-lower-to-arith`：模式重写把 `mini.constant/add/sub/mul/div` 降为 `arith.constant/addi/subi/muli/divsi`，保留 `mini.print`
  - 组合管线：`--mini-const-prop --mini-cse --mini-dce --mini-lower-to-arith`
  - 踩坑：自定义 Pass 创建 `arith` op 时必须通过 `getDependentDialects` 加载 `arith::ArithDialect`，否则会访问未加载 dialect 导致崩溃
- [x] P3-4：渐进式 lowering：`mini` → `arith` / `scf` / `memref` / `func` → LLVM dialect → LLVM IR
  - `mini-lower-print`：把 `mini.print` 降为 `func.call @mini_print_i32(i32)`，并补充外部声明
  - 复用内置 conversion passes：`--convert-scf-to-cf`、`--finalize-memref-to-llvm`、`--convert-arith-to-llvm`、`--convert-cf-to-llvm`、`--convert-func-to-llvm`、`--reconcile-unrealized-casts`
  - 新增运行时 [runtime/mini_runtime.c](runtime/mini_runtime.c)：`mini_print_i32` 使用 `printf("%d\n", value)` 输出
  - 新增一键脚本 [scripts/run-llvm.ps1](scripts/run-llvm.ps1)：前端 → 优化 → lowering → `mlir-translate --mlir-to-llvmir` → clang 编译链接 → 运行
  - 验证：`examples/sum_loop.c` 成功编译为原生程序，输出两行 `15`，进程退出码 `15`（main 返回 15）
- [x] P3-5：AI 编译器主线扩展：`tensor` / `linalg` / `memref`、shape/dtype、量化思路
  - 在 `mini` dialect 新增 6 个 AI ops：
    - `mini.matmul`：二维浮点 tensor 矩阵乘，shape/dtype 校验 `[M,K] x [K,N] -> [M,N]`
    - `mini.bias_add`：`[M,N] + [N] -> [M,N]`，最后一维广播
    - `mini.relu`：逐元素 `max(x, 0)`，要求 result 与 input 类型完全一致
    - `mini.quantize`：`f32 -> i8` 仿射量化，属性 `scale`（>0）、`zero_point`
    - `mini.dequantize`：`i8/i32 -> f32` 反量化
    - `mini.qmatmul`：`i8 x i8 -> i32` 量化矩阵乘（带左右 zero_point 属性）
  - 所有 AI op 均带自定义 Verifier：校验 rank、静态 shape 兼容性、dtype（浮点/整数位宽）、scale 正值等，错误输入会在 `mini-opt` 阶段给出诊断
  - 新增 `mini-lower-tensor` Pass：把 AI ops 降到 `linalg` / `tensor`：
    - `mini.matmul` → `tensor.empty` + `linalg.fill(0)` + `linalg.matmul`
    - `mini.bias_add` → `linalg.generic`，indexing maps 实现 bias 广播 `(d0,d1)->(d1)`
    - `mini.relu` → `linalg.generic` + `arith.maxnumf`
    - `mini.quantize` → `linalg.generic`：`clamp(roundeven(x / scale) + zp, -128, 127)`，`math.roundeven` + `arith.fptosi/addi/minsi/maxsi/trunci`
    - `mini.dequantize` → `linalg.generic`：`(q - zp) * scale`，`arith.extsi/subi/sitofp/mulf`
    - `mini.qmatmul` → `tensor.empty` + `linalg.fill(0)` + `linalg.quantized_matmul`
  - tensor → memref 路径：`mini-opt` 显式注册 Tensor / Linalg / Bufferization / func 边界 bufferization 外部模型，支持内置 `--one-shot-bufferize=bufferize-function-boundaries=true` 将 tensor 程序 bufferize 为 memref，再配合 `--convert-linalg-to-loops` 降为 `scf.for + memref.load/store`
  - 示例：`examples/ai_mlp.mlir`（matmul → bias_add → relu）、`examples/ai_quant.mlir`（quantize → qmatmul → dequantize）
  - 踩坑：
    - MLIR 24 strict properties 下，带必填属性的 op 声明式格式必须同时包含 `prop-dict attr-dict`；`prop-dict` 的 key-value 语法为 `<scale = 5.000000e-02, zero_point = 0>`（类型由属性约束确定，不在语法里重复写 `: f32`）
    - `mini-lower-tensor` 创建 `linalg/tensor/math/arith` op，需在 `getDependentDialects` 注册对应 dialect
    - 仅链接相关 dialect 不够，`--one-shot-bufferize` 还需要调用 `tensor::registerBufferizableOpInterfaceExternalModels`、`linalg::registerBufferizableOpInterfaceExternalModels`、`bufferization::registerBufferizableOpInterfaceExternalModels`、`bufferization::func_ext::registerBufferizableOpInterfaceExternalModels`
- [x] P3-6：中端优化闭环（融合 / 量化传播 / 内存验证 / 回归测试）
  - 详细开发记录：[docs/p3-6-midend-optimization.md](docs/p3-6-midend-optimization.md)
  - 新增融合算子：
    - `mini.fused_bias_relu`：`max(input + bias, 0)`
    - `mini.fused_matmul_bias_relu`：`relu(lhs * rhs + bias)`
    - `mini.quantized_linear`：量化线性层融合标记，保留 input/weight/output 量化参数
  - 新增 Pass：
    - `mini-fuse`：识别并融合 `matmul → bias_add → relu` 或 `bias_add → relu`，带单使用者保护与 verifier
    - `mini-quant-propagate`：识别 `quantize → qmatmul → dequantize`，检查 `zero_point` 一致性后融合为 `mini.quantized_linear`
    - `mini-linalg-fuse`：复用上游 `linalg::populateElementwiseOpsFusionPatterns`，融合相邻 elementwise `linalg.generic`
    - `mini-buffer-reuse`：基于块内 liveness 分析复用已死亡的 `memref.alloc` buffer
    - `mini-tile`：复用 `linalg::tileLinalgOp` 对 `linalg.matmul` / `linalg.generic` 做固定 1x1x... Tiling，生成 `scf.for + tensor.extract_slice`
    - `mini-vectorize`：复用 `linalg::vectorize` 将 `linalg.matmul` 向量化为 `vector.transfer_read + vector.multi_reduction + vector.transfer_write`
  - `mini-lower-tensor` 支持新融合算子：
    - `mini.fused_bias_relu` → 单个 `linalg.generic`（`addf + maxnumf`）
    - `mini.fused_matmul_bias_relu` → 真正的单 kernel `linalg.generic`（3 维 reduction：m/n parallel + k reduction；通过 `linalg.index 2` 在首轮加 bias、末轮做 ReLU；不再产生中间 `linalg.matmul` 输出）
    - `mini.quantized_linear` → 专用 lowering：fused quantize+matmul generic（f32 input × i8 weight → i32 累加）+ dequantize generic，去掉 i8 中间输入 buffer
  - 优化效果（`examples/ai_mlp.mlir`）：
    - 高层 mini ops：3 → 1
    - `linalg.generic`：2 → 1（单 kernel 含 matmul+bias+relu）
    - bufferization 后 `memref.alloc()`：未融合 3 → 单 kernel 融合 1；`mini-linalg-fuse` 2；`mini-buffer-reuse` 3 → 2
  - 量化路径（`examples/ai_quant.mlir`）：
    - 高层节点 3 → 1（`mini.quantized_linear`）
    - linalg 从 3 个 generic + quantized_matmul 降为 2 个 generic，无 `linalg.quantized_matmul`
  - 新增回归脚本 `tests/run_p3_6_checks.py`：真实数据基线、融合、量化传播、bufferization 数量对比、buffer 复用、tiling、vectorization、verifier 诊断，全部 PASS
  - 回归：P3-3 `opt.mlir` 管线与 P3-4 `scripts/run-llvm.ps1` 均保持通过

## 构建

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -DLLVM_BUILD_DIR="d:/TraeCode/compile/llvm-build"
cmake --build build --config Release --target mini-opt mini-frontend --parallel 8
```

或直接运行 `.\build.cmd`。

## 验证

```powershell
# P3-1：mini dialect 常量折叠
.\build\tools\Release\mini-opt.exe examples\basic.mlir --canonicalize

# P3-2：前端解析 C 风格子集并生成 MLIR
.\build\tools\Release\mini-frontend.exe examples\sum_loop.c

# 把前端输出交给 mini-opt 验证 + canonicalize
.\build\tools\Release\mini-frontend.exe examples\sum_loop.c > build\frontend.mlir
.\build\tools\Release\mini-opt.exe build\frontend.mlir --canonicalize

# P3-3：常量折叠 / 代数化简 + CSE + DCE + lowering 到 arith
.\build\tools\Release\mini-opt.exe examples\opt.mlir `
  --mini-const-prop --mini-cse --mini-dce --mini-lower-to-arith

# P3-4：一键 lowering 到 LLVM IR 并编译运行
.\scripts\run-llvm.ps1

# P3-5：解析/验证 AI ops（shape/dtype verifier）
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir

# P3-5：AI ops lowering 到 linalg / tensor
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir --mini-lower-tensor
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir --mini-lower-tensor

# P3-5：继续 bufferize 到 memref，并降为 scf 循环
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir --mini-lower-tensor `
  --one-shot-bufferize="bufferize-function-boundaries=true" --convert-linalg-to-loops

# P3-6：高层融合
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir --mini-fuse

# P3-6：融合 + linalg lowering
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor

# P3-6：linalg 层 elementwise fusion
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-linalg-fuse

# P3-6：量化链融合
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir --mini-quant-propagate
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir `
  --mini-quant-propagate --mini-lower-tensor

# P3-6：融合后 bufferize + scf 循环
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor `
  --one-shot-bufferize="bufferize-function-boundaries=true" `
  --convert-linalg-to-loops

# P3-6：buffer 复用
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor `
  --one-shot-bufferize="bufferize-function-boundaries=true" `
  --mini-buffer-reuse

# P3-6：Tiling
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-tile
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor --mini-tile

# P3-6：Vectorization
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-vectorize

# P3-6：回归测试
D:\TraeCode\compile\tools\python312\python.exe tests\run_p3_6_checks.py
```

P3-4 分阶段 lowering 命令：

```powershell
.\build\tools\Release\mini-opt.exe build\frontend.mlir `
  --mini-const-prop --mini-cse --mini-dce `
  --mini-lower-to-arith --mini-lower-print `
  --convert-scf-to-cf --finalize-memref-to-llvm --convert-arith-to-llvm `
  --convert-cf-to-llvm --convert-func-to-llvm --reconcile-unrealized-casts

..\llvm-build\Release\bin\mlir-translate.exe --mlir-to-llvmir `
  build\llvm-out\llvm_dialect.mlir -o build\llvm-out\program.ll

& "C:\Program Files\LLVM\bin\clang.exe" --target=x86_64-pc-windows-msvc -O0 `
  build\llvm-out\program.ll runtime\mini_runtime.c -o build\llvm-out\mini_program.exe
```

> PowerShell 5 的 `>` 会写入 UTF-16/BOM；若 mini-opt 报 `unexpected character`，请用
> `[IO.File]::WriteAllText(path, output, UTF8Encoding($false))` 或直接把前端输出重定向为无 BOM 文件。

`examples/sum_loop.c` 覆盖：

```c
int sum_to(int n) {
  int s = 0;
  int i = 1;
  while (i <= n) {
    s = s + i;
    i = i + 1;
  }
  print(s);
  return s;
}

int max2(int a, int b) {
  int r = a;
  if (b > a) {
    r = b;
  } else {
    r = r + 0;
  }
  return r;
}
```

生成 IR 关键片段：

```mlir
scf.while : () -> () {
  %4 = memref.load %alloca[] : memref<i32>
  %5 = memref.load %alloca_1[] : memref<i32>
  %6 = arith.cmpi sle, %4, %5 : i32
  scf.condition(%6)
} do {
  %4 = memref.load %alloca_0[] : memref<i32>
  %5 = memref.load %alloca[] : memref<i32>
  %6 = mini.add %4, %5 : i32
  memref.store %6, %alloca_0[] : memref<i32>
  ...
  scf.yield
}

scf.if %4 {
  %6 = memref.load %alloca_1[] : memref<i32>
  memref.store %6, %alloca[] : memref<i32>
} else {
  %6 = memref.load %alloca[] : memref<i32>
  %7 = mini.add %6, %0 : i32
  memref.store %7, %alloca[] : memref<i32>
}
```

## 文件结构

```text
05-mlir/
├─ CMakeLists.txt
├─ include/mini/
│  ├─ MiniOps.td          # dialect 与 ops 的 ODS 定义
│  ├─ Dialect.h           # 生成头 + op 类
│  ├─ Frontend.h          # Token / AST / parseSource
│  └─ MLIRGen.h           # AST -> MLIR
├─ lib/
│  ├─ Dialect.cpp         # parser/printer/fold/materializeConstant
│  ├─ Frontend.cpp        # Lexer + Parser
│  ├─ MLIRGen.cpp         # MLIRGen 实现
│  └─ MiniPasses.cpp      # P3-3 自定义 Pass + P3-5 mini-lower-tensor
├─ tools/
│  ├─ mini-opt.cpp        # mini dialect IR 验证/优化工具
│  └─ mini-frontend.cpp   # C 风格子集 -> MLIR 工具
├─ runtime/
│  └─ mini_runtime.c      # LLVM lowering 后的运行时打印函数 mini_print_i32
├─ scripts/
│  └─ run-llvm.ps1        # 一键 lowering + mlir-translate + clang + 运行
└─ examples/
   ├─ basic.mlir          # P3-1 示例
   ├─ sum_loop.c          # P3-2 / P3-4 示例
   ├─ opt.mlir            # P3-3 优化管线示例
   ├─ ai_mlp.mlir         # P3-5 matmul + bias_add + relu
   └─ ai_quant.mlir       # P3-5 quantize + qmatmul + dequantize
```

## P3-4 结果示例

`examples/sum_loop.c` 经过完整 lowering 后生成 LLVM dialect，再由 `mlir-translate --mlir-to-llvmir` 输出 LLVM IR，最终经 clang 编译运行：

```text
==> run D:\TraeCode\compile\05-mlir\build\llvm-out\mini_program.exe
15
15
==> program exit code: 15
```

其中：

- 第一次 `15` 来自 `sum_to(5)` 的 `mini.print`
- 第二次 `15` 来自 `max2(total, 12)` 的 `mini.print`
- 退出码 `15` 来自 `main` 的 `return larger;`

`examples/opt.mlir` 经完整管线后：

```mlir
func.func @fold_cse_dce(%arg0: i32) -> i32 {
  %c9_i32 = arith.constant 9 : i32
  %0 = arith.muli %arg0, %c9_i32 : i32
  %1 = arith.addi %0, %0 : i32
  mini.print %1 : i32
  return %1 : i32
}
```

## P3-5 结果示例

`examples/ai_mlp.mlir` 经 `--mini-lower-tensor` 后得到：

```mlir
%cst = arith.constant 0.000000e+00 : f32
%0 = tensor.empty() : tensor<2x4xf32>
%1 = linalg.fill ins(%cst : f32) outs(%0 : tensor<2x4xf32>) -> tensor<2x4xf32>
%2 = linalg.matmul ins(%arg0, %arg1 : tensor<2x3xf32>, tensor<3x4xf32>) outs(%1 : tensor<2x4xf32>) -> tensor<2x4xf32>
%4 = linalg.generic {indexing_maps = [#map, #map1, #map], iterator_types = ["parallel", "parallel"]}
       ins(%2, %arg2 : tensor<2x4xf32>, tensor<4xf32>) outs(%3 : tensor<2x4xf32>) {
^bb0(%in: f32, %in_0: f32, %out: f32):
  %7 = arith.addf %in, %in_0 : f32
  linalg.yield %7 : f32
} -> tensor<2x4xf32>
%6 = linalg.generic {indexing_maps = [#map, #map], iterator_types = ["parallel", "parallel"]}
       ins(%4 : tensor<2x4xf32>) outs(%5 : tensor<2x4xf32>) {
^bb0(%in: f32, %out: f32):
  %7 = arith.maxnumf %in, %cst : f32
  linalg.yield %7 : f32
} -> tensor<2x4xf32>
```

再经 `--one-shot-bufferize="bufferize-function-boundaries=true"` 后，函数签名和值语义变为 `memref`，例如：

```mlir
func.func @mlp(%arg0: memref<2x3xf32, strided<[?, ?], offset: ?>>, ...) -> memref<2x4xf32> {
  %alloc = memref.alloc() alignment = 64 : memref<2x4xf32>
  linalg.fill ins(%cst : f32) outs(%alloc : memref<2x4xf32>)
  linalg.matmul ins(%arg0, %arg1 : ...) outs(%alloc : memref<2x4xf32>)
  ...
}
```

`examples/ai_quant.mlir` 经 `--mini-lower-tensor` 后，量化链路对应关系：

```mlir
%1 = linalg.generic ... ins(%arg0 : tensor<2x3xf32>) outs(%0 : tensor<2x3xi8>) {
^bb0(%in: f32, %out: i8):
  %7 = arith.divf %in, %cst : f32
  %8 = math.roundeven %7 : f32
  %9 = arith.fptosi %8 : f32 to i32
  %10 = arith.minsi %9, %c127_i32 : i32
  %11 = arith.maxsi %10, %c-128_i32 : i32
  %12 = arith.trunci %11 : i32 to i8
  linalg.yield %12 : i8
} -> tensor<2x3xi8>
%4 = linalg.quantized_matmul ins(%1, %arg1, %c0_i32, %c0_i32 : tensor<2x3xi8>, tensor<3x4xi8>, i32, i32)
       outs(%3 : tensor<2x4xi32>) -> tensor<2x4xi32>
%6 = linalg.generic ... ins(%4 : tensor<2x4xi32>) outs(%5 : tensor<2x4xf32>) {
^bb0(%in: i32, %out: f32):
  %7 = arith.sitofp %in : i32 to f32
  %8 = arith.mulf %7, %cst : f32
  linalg.yield %8 : f32
} -> tensor<2x4xf32>
```

## 当前前端限制（后续 P3-3/P3-4 继续完善）

- 只支持 `int`（i32）类型；暂不支持 `double` / `bool` / 数组 / 指针 / 结构体
- 变量统一分配在函数入口的栈槽，暂未做块级作用域和内存复用
- `return` 暂时只能出现在函数顶层，不支持在 `if/while` 内部提前返回
- `if/else` 主体必须是 `{ ... }` 块
