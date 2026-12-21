# P3-6：AI 编译器中端优化闭环开发记录

> 对应项目：`05-mlir`
>
> 目标：在 P3-5 的 AI tensor / linalg / 量化基础上，建立“基线测试 → 融合优化 → 量化优化 → 内存验证 → 回归测试”的可验证中端优化闭环。

---

## 1. 需求与范围

### 1.1 背景

P3-5 已完成：

- `mini.matmul` / `mini.bias_add` / `mini.relu`
- `mini.quantize` / `mini.dequantize` / `mini.qmatmul`
- shape / dtype Verifier
- `mini-lower-tensor` 降到 `linalg` / `tensor`
- `--one-shot-bufferize` 降为 `memref`
- `--convert-linalg-to-loops` 降为 `scf.for`

但还没有：

- 真实数据数值基线
- 算子融合 Pass
- 量化链融合/传播
- 优化前后 IR、buffer 数量对比
- 自动化回归测试

### 1.2 P3-6 需求

1. **数值基线**
   - 使用真实矩阵数据计算 `matmul → bias_add → relu → quantize` 的参考结果
   - 后续优化必须保持语义一致
2. **高层算子融合**
   - 识别 `mini.matmul → mini.bias_add → mini.relu`
   - 识别独立的 `mini.bias_add → mini.relu`
   - 生成融合算子，减少中间节点
3. **Linalg 层融合**
   - 对 lowering 后的相邻 `linalg.generic` 做 elementwise fusion
   - 验证 `linalg.generic` 数量减少
4. **量化传播/融合**
   - 识别 `mini.quantize → mini.qmatmul → mini.dequantize`
   - 融合为 `mini.quantized_linear`，保留 scale / zero_point 属性
5. **融合算子 Lowering**
   - `mini.fused_bias_relu` → 单个 `linalg.generic`
   - `mini.fused_matmul_bias_relu` → `linalg.matmul` + 单个 bias/relu `linalg.generic`
   - `mini.quantized_linear` → 量化/反量化 linalg 序列
6. **内存收益验证**
   - 对比融合前后 bufferization 的 `memref.alloc()` 数量
   - 验证融合后仍可降为 `scf.for + memref.load/store`
7. **工程闭环**
   - 新增 Python 回归脚本
   - 验证新算子 verifier
   - 回归 P3-3 / P3-4 旧功能

### 1.3 非目标与边界

本轮已经扩展到以下能力（见第 8~11 步）：

- 单 `linalg.generic` 的 `matmul + bias + relu` reduction + epilogue 融合
- `mini.quantized_linear` 的专用融合 lowering
- 基于块内 liveness 的 `memref.alloc` 复用
- 基于 `linalg::tileLinalgOp` 的 Tiling 和基于 `linalg::vectorize` 的 Vectorization

仍然不包含：

- GPU / NPU 专用 kernel 与硬件指令映射
- 动态 shape、动态 tiling 参数调优
- 跨基本块 / 跨函数的全局 buffer 复用
- 真实运行时延迟 / 吞吐 / 峰值内存 benchmark
- 面向任意复杂 reduction body 的自动 vectorization（上游 vectorizer 的限制）

---

## 2. 总体设计

### 2.1 优化管线

```text
高层 mini IR
  │
  ├─ --mini-fuse
  │    ├─ matmul + bias_add + relu → mini.fused_matmul_bias_relu
  │    └─ bias_add + relu          → mini.fused_bias_relu
  │
  ├─ --mini-quant-propagate
  │    └─ quantize + qmatmul + dequantize → mini.quantized_linear
  │
  ├─ --mini-lower-tensor
  │    └─ mini ops → linalg / tensor
  │
  ├─ --mini-linalg-fuse
  │    └─ 相邻 elementwise linalg.generic 融合
  │
  ├─ --one-shot-bufferize=bufferize-function-boundaries=true
  │    └─ tensor → memref
  │
  └─ --convert-linalg-to-loops
       └─ linalg → scf.for + memref.load/store
```

### 2.2 新增算子

在 `include/mini/MiniOps.td` 中新增：

| Op | 语义 | 属性 |
|---|---|---|
| `mini.fused_bias_relu` | `max(input + bias, 0)` | 无 |
| `mini.fused_matmul_bias_relu` | `relu(lhs * rhs + bias)` | 无 |
| `mini.quantized_linear` | 量化线性层标记 | `input_scale`、`input_zero_point`、`weight_zero_point`、`output_scale`、`output_zero_point` |

### 2.3 新增 Pass

| Pass | 作用 |
|---|---|
| `mini-fuse` | 高层算子融合 |
| `mini-quant-propagate` | 量化链融合与属性传播 |
| `mini-linalg-fuse` | Linalg elementwise generic 融合 |

---

## 3. 分步开发记录

### 第 1 步：建立真实数据数值基线与回归脚本

#### 需求

先固定一组输入和期望输出，后续所有优化都以此作为语义验收标准。

#### 设计

使用一组简单矩阵：

```text
x = [[1, 2, 3],            w = [[1, 0, 1, 0],
     [4, 5, 6]]                 [0, 1, 0, 1],
                                [1, 1, 0, 1]]
b = [0, -8, 2, -12]
quantize scale = 0.5, zero_point = 0
```

期望结果：

```text
matmul:
  [[4, 5, 1, 5],
   [10, 11, 4, 11]]

bias_add:
  [[4, -3, 3, -7],
   [10, 3, 6, -1]]

relu:
  [[4, 0, 3, 0],
   [10, 3, 6, 0]]

quantize (i8):
  [[8, 0, 6, 0],
   [20, 6, 12, 0]]
```

#### 实现

新增 `tests/run_p3_6_checks.py`，实现：

- `numeric_baseline()`：用 Python 独立计算参考结果并断言
- `require_ok()`：封装 `mini-opt` 调用，失败时打印 stderr
- `op_count()`：统计 IR 中的算子数量
- `check()`：打印每条 PASS/FAIL

#### 验收结果

```text
PASS: 真实数据基线: matmul
PASS: 真实数据基线: bias_add
PASS: 真实数据基线: relu
PASS: 真实数据基线: quantize (scale=0.5, zp=0)
```

---

### 第 2 步：实现 `mini-fuse` 高层融合

#### 需求

1. 把 `mini.matmul → mini.bias_add → mini.relu` 融合为 `mini.fused_matmul_bias_relu`
2. 把独立的 `mini.bias_add → mini.relu` 融合为 `mini.fused_bias_relu`
3. 只在安全条件下融合，不破坏多使用者语义

#### 设计

**融合条件：**

- 对 `mini.matmul + bias_add + relu`：
  - `relu.input` 由 `bias_add` 产生
  - `bias_add.input` 由 `matmul` 产生
  - `bias_add` 的结果只有一个使用者（`relu`）
  - `matmul` 的结果只有一个使用者（`bias_add`）
- 对 `bias_add + relu`：
  - `relu.input` 由 `bias_add` 产生
  - `bias_add` 只有一个使用者

**Pattern 优先级：**

- `MatmulBiasReluFusionPattern` 使用 `PatternBenefit(2)`
- `BiasReluFusionPattern` 使用默认 benefit 1
- 保证 3-op 链优先于 2-op 融合，避免 `bias_add + relu` 先融合后破坏 matmul 链

**实现位置：**

- `include/mini/MiniOps.td`：新增三个融合 Op
- `lib/Dialect.cpp`：实现 `FusedBiasReluOp::verify`、`FusedMatmulBiasReluOp::verify`、`QuantizedLinearOp::verify`
- `lib/MiniPasses.cpp`：
  - `MatmulBiasReluFusionPattern`
  - `BiasReluFusionPattern`
  - `MiniFusePass`（`mini-fuse`）

#### 验签规则

- `mini.fused_bias_relu`：要求二维浮点 input、一维同 dtype bias、bias 长度等于 input 最后一维、result shape 与 input 相同
- `mini.fused_matmul_bias_relu`：要求二维浮点 lhs/rhs/result、一维 bias；`lhs[1] == rhs[0]`；result 为 `[M, N]`；bias 长度等于 `N`
- 校验失败时通过 `emitOpError()` 给出诊断

#### 实现结果

`examples/ai_mlp.mlir` 经过 `--mini-fuse`：

```mlir
func.func @mlp(%arg0: tensor<2x3xf32>, %arg1: tensor<3x4xf32>, %arg2: tensor<4xf32>)
    -> tensor<2x4xf32> {
  %0 = mini.fused_matmul_bias_relu %arg0, %arg1, %arg2
      : tensor<2x3xf32>, tensor<3x4xf32>, tensor<4xf32> -> tensor<2x4xf32>
  return %0 : tensor<2x4xf32>
}
```

#### 验收结果

```text
PASS: mini-fuse 生成 mini.fused_matmul_bias_relu
PASS: mini-fuse 移除原 matmul/bias_add/relu 链
PASS: mini-fuse 融合独立 bias_add + relu
```

---

### 第 3 步：扩展 `mini-lower-tensor` 支持融合算子

#### 需求

让融合后的高层算子继续走既有渐进式 lowering 管线，并能被 bufferize / 转成 scf 循环。

#### 设计

从原降级逻辑中抽取公共 helper：

- `lowerMatmulToLinalg(...)`：`tensor.empty + linalg.fill + linalg.matmul`
- `lowerBiasReluToLinalg(...)`：单个 `linalg.generic`，body 为 `addf + maxnumf`
- `lowerQuantizeToLinalg(...)`：量化 generic
- `lowerDequantizeToLinalg(...)`：反量化 generic
- `lowerQMatmulToLinalg(...)`：`quantized_matmul`

新增 lowering Pattern：

- `FusedBiasReluLowering`：`mini.fused_bias_relu` → `lowerBiasReluToLinalg`
- `FusedMatmulBiasReluLowering`：`mini.fused_matmul_bias_relu` → `lowerMatmulToLinalg` + `lowerBiasReluToLinalg`
- `QuantizedLinearLowering`：`mini.quantized_linear` → quantize generic + quantized_matmul + dequantize generic

#### 验收结果

```text
PASS: 融合算子 lowering 后无残留 mini op
PASS: 融合算子降为单个 reduction+epilogue linalg.generic
PASS: 单 generic 同时包含 matmul / bias / relu 逻辑
PASS: 未融合路径产生 2 个 linalg.generic
PASS: fused_bias_relu 降为单个 linalg.generic
```

对比：

| 路径 | `linalg.matmul` | `linalg.generic` | 说明 |
|---|---:|---:|---|
| `mini-lower-tensor`（未融合） | 1 | 2 | matmul + bias_add + relu |
| `mini-fuse --mini-lower-tensor` | 0 | 1 | matmul+bias+relu 合并进单个 reduction+epilogue generic |
| `fused_bias_relu` | 0 | 1 | bias+relu 合并 |

---

### 第 4 步：实现 `mini-linalg-fuse` Linalg 层融合

#### 需求

即使没有在高层做融合，也要能在 `linalg` 层把相邻的 `linalg.generic` 合并，验证中后端优化能力。

#### 设计

复用 MLIR 上游 Linalg 变换：

```cpp
linalg::populateElementwiseOpsFusionPatterns(
    patterns, [](OpOperand *) { return true; });
linalg::populateEraseUnusedOperandsAndResultsPatterns(patterns);
linalg::populateEraseUnnecessaryInputsPatterns(patterns);
```

新建 `MiniLinalgFusePass`：

- 参数名：`mini-linalg-fuse`
- 依赖方言：`arith` / `linalg` / `tensor`
- 在 `lib/CMakeLists.txt` 中为 `MLIRMini` 链接 `MLIRLinalgTransforms`

#### 验收结果

```text
PASS: mini-linalg-fuse 将 2 个 elementwise generic 合并为 1 个
PASS: 融合后的 generic 同时包含 addf 与 maxnumf
```

命令：

```powershell
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-linalg-fuse
```

---

### 第 5 步：实现 `mini-quant-propagate` 量化融合/传播

#### 需求

把：

```text
mini.quantize -> mini.qmatmul -> mini.dequantize
```

融合为高层 `mini.quantized_linear`，保留：

- `input_scale` / `input_zero_point`
- `weight_zero_point`
- `output_scale` / `output_zero_point`

#### 设计

**匹配条件：**

- 根 Op：`mini.dequantize`
- 其输入来自 `mini.qmatmul`
- `qmatmul` 只有一个使用者（`dequantize`）
- `qmatmul.lhs` 来自 `mini.quantize`
- `quantize` 只有一个使用者（`qmatmul`）
- `quantize.zero_point == qmatmul.lhs_zero_point`，否则不融合

**替换结果：**

```mlir
%0 = mini.quantized_linear %arg0, %arg1
    <input_scale = 5.000000e-02, input_zero_point = 0,
     weight_zero_point = 0,
     output_scale = 5.000000e-02, output_zero_point = 0>
    : tensor<2x3xf32>, tensor<3x4xi8> -> tensor<2x4xf32>
```

**实现位置：**

- `QuantizedLinearFusionPattern`
- `MiniQuantPropagatePass`（参数名 `mini-quant-propagate`）
- `lib/Dialect.cpp`：`QuantizedLinearOp::verify`
- `lib/MiniPasses.cpp`：`QuantizedLinearLowering`

#### 验签规则

- `input` 为二维 f32 tensor
- `weight` 为二维 i8 tensor
- `result` 为二维 f32 tensor
- `input` 与 `weight` 的 K 维度匹配
- result shape 为 `[M, N]`
- `input_scale > 0` 且 `output_scale > 0`

#### 验收结果

```text
PASS: mini-quant-propagate 生成 mini.quantized_linear
PASS: mini-quant-propagate 移除原 quantize/qmatmul/dequantize 链
PASS: mini.quantized_linear 保留量化 scale 属性
PASS: 量化融合算子 lowering 后无残留 mini op
PASS: 量化融合 lower 为 fused quantize+matmul generic 与 dequantize generic
PASS: 量化融合 generic 内含量化与整数乘法逻辑
```

注意：P3-6 的专用 lowering 见第 9 步：`mini.quantized_linear` 不再展开成 `quantize generic + linalg.quantized_matmul + dequantize generic` 三段，而是把 **input 量化直接融合进 matmul generic**（f32 input × i8 weight → i32 累加），再保留一个 dequantize generic，共 2 个 `linalg.generic`，同时保持 i32 整数累加语义。

---

### 第 6 步：Bufferization 与内存收益对比

#### 需求

验证融合优化是否能减少中间张量，从而减少 `memref` 分配。

#### 设计

对多种路径执行：

```powershell
--one-shot-bufferize=bufferize-function-boundaries=true
```

统计 `memref.alloc()` 数量：

- 未融合：`--mini-lower-tensor`
- 高层单 kernel 融合：`--mini-fuse --mini-lower-tensor`
- Linalg 融合：`--mini-lower-tensor --mini-linalg-fuse`
- 未融合 + buffer 复用：`--mini-lower-tensor ... --mini-buffer-reuse`

然后继续执行：

```powershell
--convert-linalg-to-loops
```

确认可以生成 `scf.for + memref.load/store`。

#### 实现结果

测试脚本输出：

```text
INFO: memref.alloc count: unfused=3, high-level-fused=1, linalg-fused=2, unfused-reused=2
```

结论：

- 未融合路径 3 个 `memref.alloc()`：matmul 输出、bias 输出、relu 输出
- 单 kernel 融合后减少为 1 个：matmul+bias+relu 全部在单个 `linalg.generic` 中完成，只保留最终输出 buffer
- `mini-linalg-fuse` 后减少为 2 个：matmul 输出 + 融合后的 bias/relu 输出
- 未融合路径经过 `mini-buffer-reuse` 从 3 个减少为 2 个：复用死亡 buffer

验收：

```text
PASS: 单 kernel 融合后 bufferization 的 memref.alloc 数量减少
PASS: linalg-fuse 后 bufferization 的 memref.alloc 数量减少
PASS: mini-buffer-reuse 复用死亡 buffer 后 memref.alloc 数量减少
PASS: 融合后可继续降为 scf 循环
```

---

### 第 7 步：测试与回归

#### 新增测试

`tests/run_p3_6_checks.py` 覆盖：

1. 真实数据数值基线
2. `mini-fuse` 生成融合算子
3. `mini.fused_matmul_bias_relu` lowering 数量
4. `mini.fused_bias_relu` 独立融合
5. `mini-linalg-fuse` 合并 generic
6. `mini-quant-propagate` 属性融合
7. 量化融合 lowering
8. bufferization `memref.alloc` 数量对比
9. 融合后继续降为 `scf.for`
10. 非法 bias shape 的 verifier 诊断

#### 运行命令

```powershell
cd D:\TraeCode\compile\05-mlir
D:\TraeCode\compile\tools\python312\python.exe tests\run_p3_6_checks.py
```

#### 实际输出摘要

```text
PASS: 真实数据基线: matmul
PASS: 真实数据基线: bias_add
PASS: 真实数据基线: relu
PASS: 真实数据基线: quantize (scale=0.5, zp=0)
PASS: mini-fuse 生成 mini.fused_matmul_bias_relu
PASS: mini-fuse 移除原 matmul/bias_add/relu 链
PASS: 融合算子 lowering 后无残留 mini op
PASS: 融合算子降为 1 个 linalg.matmul + 1 个 linalg.generic
PASS: mini-linalg-fuse 将 2 个 elementwise generic 合并为 1 个
PASS: mini-quant-propagate 生成 mini.quantized_linear
PASS: 量化融合算子 lowering 后无残留 mini op
INFO: memref.alloc count: unfused=3, high-level-fused=2, linalg-fused=2
PASS: 融合后 bufferization 的 memref.alloc 数量减少
PASS: 融合后可继续降为 scf 循环
PASS: mini.fused_matmul_bias_relu verifier 拒绝非法 bias shape
All P3-6 checks passed.
```

#### 旧功能回归

- P3-3 管线：

  ```powershell
  .\build\tools\Release\mini-opt.exe examples\opt.mlir `
    --mini-const-prop --mini-cse --mini-dce --mini-lower-to-arith
  ```

  输出仍包含：

  ```mlir
  %0 = arith.muli %arg0, %c9_i32 : i32
  %1 = arith.addi %0, %0 : i32
  ```

- P3-4 一键 LLVM 原生执行：

  ```powershell
  .\scripts\run-llvm.ps1
  ```

  仍输出两行 `15`，进程退出码 `15`，符合预期。

---

### 第 8 步：真正的单 kernel `matmul + bias + relu` 融合

#### 需求

此前 `mini.fused_matmul_bias_relu` 的 lowering 仍是：

```text
linalg.matmul
  + linalg.generic(bias_add + relu)
```

产生 2 个计算 op 和 1 个中间 tensor。现在要求真正融合为**单个 `linalg.generic`**：

```text
linalg.generic(
  ins  = (lhs, rhs, bias),
  outs = (init_zero),
  iterators = [parallel, parallel, reduction]
)
```

在一个 generic 的 reduction body 中同时完成：

```text
acc = sum_k lhs[m,k] * rhs[k,n]
acc = acc + bias[n]       // 仅在 k == 0 时
y[m,n] = max(acc, 0)      // 仅在 k == K-1 时
```

#### 设计

- 迭代空间：`(m, n, k)`，前两个 parallel，最后一个 reduction
- Indexing maps：
  - `lhs`: `(d0,d1,d2) -> (d0,d2)`
  - `rhs`: `(d0,d1,d2) -> (d2,d1)`
  - `bias`: `(d0,d1,d2) -> (d1)`（广播）
  - `out`: `(d0,d1,d2) -> (d0,d1)`
- 输出初始化：`tensor.empty` + `linalg.fill(0)`
- Body 核心逻辑：
  1. `product = mulf(lhs, rhs)`
  2. `sum = addf(out, product)`
  3. `k = linalg.index 2`
  4. `isFirst = cmpi eq, k, 0`
  5. `withBias = select(isFirst, addf(sum, bias), sum)`
  6. `relu = maxnumf(withBias, 0.0)`
  7. `isLast = cmpi eq, k, K-1`
  8. `yield select(isLast, relu, withBias)`
- 语义依赖 reduction 维度顺序执行：
  - 第一轮 `k = 0` 加入 bias
  - 最后一轮 `k = K-1` 做 ReLU
  - 中间轮只做乘加累加
- 实现：`lowerFusedMatmulBiasReluToLinalg()`，被 `FusedMatmulBiasReluLowering` 调用

#### 验收结果

```text
PASS: 融合算子降为单个 reduction+epilogue linalg.generic
PASS: 单 generic 同时包含 matmul / bias / relu 逻辑
```

示例输出中：

```text
linalg.matmul 数量 = 0
linalg.generic 数量 = 1
包含 arith.mulf / arith.addf / arith.maxnumf / arith.select / linalg.index
bufferization 后 memref.alloc = 1
```

#### 边界

- 该单 generic 依赖 reduction 维度顺序执行与 `linalg.index` 条件控制，适合教学验证。
- 若后续要并行归约（GPU warp / block reduction），应改为专用 kernel 或两级 reduction + epilogue。
- 当前 `mini-vectorize` 遇到含 `linalg.index` 的融合 generic 会被上游 vectorizer 跳过，这是已知限制。

---

### 第 9 步：`mini.quantized_linear` 的专用 Lowering

#### 需求

此前 `mini.quantized_linear` 的 lowering 是：

```text
quantize input (i8)
  → linalg.quantized_matmul (i32)
  → dequantize (f32)
```

会产生一个 i8 中间 tensor，共 3 段计算。现在要求专用 lowering：

- 把 input 的 `quantize` 直接融进 matmul generic
- 保持 i32 整数累加语义
- 只保留一个 dequantize generic

#### 设计

**第一段：fused quantize + quantized matmul generic**

- 迭代空间 `(m, n, k)`：`parallel, parallel, reduction`
- Inputs：`input: tensor<MxKxf32>`、`weight: tensor<KxNxi8>`
- Output：`acc: tensor<MxNxi32>`，初始化 `tensor.empty + linalg.fill(0)`
- Indexing maps：
  - input: `(d0,d1,d2) -> (d0,d2)`
  - weight: `(d0,d1,d2) -> (d2,d1)`
  - out: `(d0,d1,d2) -> (d0,d1)`
- Body 内对每个 input 元素实时计算：

```text
q = clamp(roundeven(x / input_scale) + input_zp, -128, 127)
qw = sext(weight_i8) - weight_zp
qx = q - input_zp
acc = acc + qx * qw      // i32 累加
```

它等价于 `mini.quantize → mini.qmatmul`，但去掉了 i8 中间 tensor 和独立 quantized_matmul 节点。

**第二段：dequantize generic**

复用 `lowerDequantizeToLinalg()`：

```text
y = (acc - output_zp) * output_scale
```

实现：`lowerQuantizedMatmulFusedToLinalg()` + 更新后的 `QuantizedLinearLowering`。

#### 验收结果

```text
PASS: 量化融合算子 lowering 后无残留 mini op
PASS: 量化融合 lower 为 fused quantize+matmul generic 与 dequantize generic
PASS: 量化融合 generic 内含量化与整数乘法逻辑
```

输出特征：

```text
linalg.quantized_matmul 数量 = 0
linalg.generic 数量 = 2（fused quantize+matmul、dequantize）
包含 math.roundeven / arith.extsi / arith.muli / arith.sitofp
```

#### 说明

- 为了保持精确 i32 累加，没有把 dequantize 强塞进同一个 generic（否则需要用 f32 做累加，可能损失大 K 时的整数精度）。
- 这是一个专用两段融合 lowering：消除了 i8 输入中间缓冲，并减少了 1 个 generic 和 1 个独立 quantized_matmul。
- 进一步可把两段合成一个 GPU/NPU 量化 matmul kernel。

---

### 第 10 步：`mini-buffer-reuse` 通用 Buffer 复用 / Liveness Pass

#### 需求

Bufferization 之后，函数里会出现多个 `memref.alloc`，其中很多缓冲区在最后一次使用后就不再需要。要求基于 liveness 分析复用死亡 buffer，减少 `memref.alloc()` 数量。

#### 设计

Pass 参数：`mini-buffer-reuse`，作用于 `ModuleOp` 内的 `func.func`。

**分析步骤（同基本块内）：**

1. 按块内顺序收集所有 `memref.alloc` 及其 op index
2. 收集所有 alloc 结果值
3. 遍历块内所有 op（包括嵌套 region），记录：
   - 每个 alloc 值的最后一次使用位置 `lastUse[value]`
   - 所有 `memref.dealloc` 的 memref（有 dealloc 的 alloc 不参与复用，避免释放后复用）
4. 维护候选池 `pool`（前面的 alloc）
5. 按顺序处理当前 `memref.alloc`：
   - 跳过已被 dealloc 或已擦除的 alloc
   - 在 pool 中寻找：
     - 类型完全相同
     - `alignment` 属性一致
     - `lastUse[A] < currentIndex`（A 已死亡，生命周期不重叠）
   - 找到则：
     - 计算 current 的 lastUse，更新 A 的 lastUse
     - `current.getResult().replaceAllUsesWith(A.getResult())`
     - 擦除 current
   - 否则将 current 加入 pool

**安全性约束：**

- 只在同一个基本块内复用，保证定义支配使用
- 要求类型和 alignment 一致
- 要求前一个 buffer 的最后使用严格早于后一个 alloc 的定义
- 有 `memref.dealloc` 的 buffer 不复用

#### 实现结果

对 `ai_mlp` 未融合路径：

```powershell
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor `
  --one-shot-bufferize=bufferize-function-boundaries=true `
  --mini-buffer-reuse
```

结果：

```text
memref.alloc: 3 → 2
```

测试输出：

```text
INFO: memref.alloc count: unfused=3, high-level-fused=1, linalg-fused=2, unfused-reused=2
PASS: mini-buffer-reuse 复用死亡 buffer 后 memref.alloc 数量减少
```

#### 局限

- 目前只在单个 Block 内做复用，不支持跨 Block / 跨函数
- 遇到 `memref.dealloc` 直接跳过复用
- 对齐不同但可安全合并的情况未处理
- 没有复用 `memref.alloca` 或更复杂的 alloc/subview 场景
- 没有改变分配位置或做静态内存规划

---

### 第 11 步：`mini-tile` Tiling 与 `mini-vectorize` Vectorization

#### 需求

- 增加 Tiling Pass：对 `linalg.matmul` / `linalg.generic` 生成分块循环
- 增加 Vectorization Pass：对可向量化的 linalg 操作生成 `vector` dialect 操作

#### 设计：`mini-tile`

复用 MLIR 上游 Linalg tiling transform：

```cpp
linalg::LinalgTilingOptions options;
SmallVector<int64_t> tileSizes(linalgOp.getNumLoops(), 1);
options.setTileSizes(tileSizes);
FailureOr<linalg::TiledLinalgOp> tiled =
    linalg::tileLinalgOp(rewriter, linalgOp, options);
```

- 参数：`mini-tile`
- 收集候选 `linalg.matmul` / `linalg.generic`
- 统一使用固定 `1x1x...` tile size 做演示
- 对 tensor 语义 op：用 `tiled->tensorResults` 替换原 op
- 对无结果 op（buffer 语义）：直接擦除原 op
- 依赖方言：`arith`、`scf`、`linalg`、`tensor`

输出特征：

```text
scf.for 嵌套循环
tensor.extract_slice
tiled linalg.matmul / linalg.generic
```

对融合后的单 generic 也可以 tiling，并且 `linalg.index 2` 会被上游 tiling 正确转换为全局 k 索引：

```mlir
%8 = linalg.index 2 : index
%9 = affine.apply #map4(%arg7)[%8]
%10 = arith.cmpi eq, %9, %c0 : index
```

保证分块后 bias 只在全局 `k == 0` 加，ReLU 只在全局 `k == K-1` 做。

#### 设计：`mini-vectorize`

复用 MLIR 上游 Linalg vectorizer：

```cpp
FailureOr<linalg::VectorizationResult> result =
    linalg::vectorize(rewriter, op, /*inputVectorSizes=*/{});
if (succeeded(result)) {
  if (!result->replacements.empty())
    rewriter.replaceOp(op, result->replacements);
  else
    rewriter.eraseOp(op);
}
```

- 参数：`mini-vectorize`
- 收集拥有 vectorization 实现的 `linalg.matmul` / `linalg.generic`
- 注册 `vector::VectorDialect` 到依赖方言
- 链接 `MLIRVectorDialect`，并在 `mini-opt.cpp` 注册 `VectorDialect`

对 `linalg.matmul` 生成：

```text
vector.transfer_read
vector.multi_reduction <add>
vector.transfer_write
```

并替换原 `linalg.matmul`。

#### 验收结果

```text
PASS: mini-tile 对 linalg.matmul 生成分块 scf.for 循环
PASS: mini-tile 也能对融合后的单 generic 分块
PASS: mini-vectorize 将 linalg.matmul 向量化
PASS: 向量化后原 linalg.matmul 被替换
```

#### 局限

- `mini-tile` 固定 tile size 为 1，尚未根据 cache / shared memory / 寄存器预算自动选择
- `linalg.generic` 含 `linalg.index` 条件 epilogue 时，上游 vectorizer 可能跳过，当前 `mini-vectorize` 会优雅跳过该 op
- `mini-vectorize` 只演示 Linalg 向量化，没有继续 lowering 到 `llvm` / `x86` SIMD
- 没有对 tile + vectorize 组合做性能搜索

---

## 4. 指标汇总

| 指标 | 未融合 | `mini-fuse`（单 kernel） | `mini-linalg-fuse` | `mini-buffer-reuse` |
|---|---:|---:|---:|---:|
| 高层 mini ops（MLP 主干） | 3 | 1 | 3 | 3 |
| `linalg.matmul` 数量 | 1 | 0 | 1 | 1 |
| `linalg.generic` 数量 | 2 | 1 | 1 | 2 |
| bufferization 后 `memref.alloc()` | 3 | 1 | 2 | 2 |
| 中间 tensor 写回/读取层数 | 3 | 0（单 kernel 内完成） | 2 | 2 |

量化路径：

| 指标 | 未融合 | `mini-quant-propagate` + 专用 lowering |
|---|---:|---:|
| 高层量化节点 | 3（quantize/qmatmul/dequantize） | 1（quantized_linear） |
| `linalg.generic` 数量 | 3 | 2 |
| `linalg.quantized_matmul` 数量 | 1 | 0 |
| i8 中间输入 buffer | 1 | 0（量化直接融进 matmul generic） |

Tiling / Vectorization：

| 能力 | 输入 | 结果 |
|---|---|---|
| `mini-tile` | `linalg.matmul` / `linalg.generic` | 生成嵌套 `scf.for` + `tensor.extract_slice` + tiled op |
| `mini-vectorize` | `linalg.matmul` | 生成 `vector.transfer_read` + `vector.multi_reduction` + `vector.transfer_write` |

---

## 5. 踩坑与设计取舍

1. **Pattern 优先级**
   - `bias_add + relu` 融合和 `matmul + bias_add + relu` 融合都以 `mini.relu` 为根节点
   - 如果不给 matmul 链更高 benefit，可能先执行 2-op 融合，导致 matmul 链无法识别
   - 解决：`MatmulBiasReluFusionPattern` 使用 `PatternBenefit(2)`

2. **单使用者检查**
   - 只有中间结果只有一个使用者时才删除原节点，避免破坏其他分支
   - 用 `getResult(0).hasOneUse()` 做保护

3. **新增算子需要手写 Verifier**
   - 融合算子不能让非法 shape 进入 lowering
   - `FusedMatmulBiasReluOp` 额外检查 `K` 维匹配、result `[M, N]`、bias 长度 `N`

4. **Linalg 融合 Pass 依赖**
   - 使用 `linalg::populateElementwiseOpsFusionPatterns` 需要在 CMake 中链接 `MLIRLinalgTransforms`
   - 还需要在 `getDependentDialects` 中注册 `arith` / `linalg` / `tensor`

5. **量化融合的属性一致性**
   - `mini.quantize` 的 `zero_point` 必须等于 `mini.qmatmul` 的 `lhs_zero_point` 才能安全合并
   - 若不相等，pattern 直接失败，不做有风险的改写

6. **量化融合专用 Lowering**
   - 为了保持精确 i32 累加语义，没有把 dequantize 硬塞进同一个 generic
   - 改为 fused quantize+matmul generic（f32 × i8 → i32） + dequantize generic
   - 去掉了 i8 中间输入 tensor 和独立 `linalg.quantized_matmul`，但仍保留两段 generic

7. **单 kernel Matmul Epilogue 的表达**
   - 用 `linalg.generic` 的 reduction 迭代 + `linalg.index 2` + `arith.select`
   - 在 k==0 加 bias，在 k==K-1 做 ReLU
   - 语义依赖 reduction 维度顺序执行；GPU 并行归约时应改用专用 kernel 或两阶段归约

8. **Tiling 后 `linalg.index` 的全局化**
   - `mini-tile` 使用上游 `linalg::tileLinalgOp`，其 `transformIndexOps` 会把 `linalg.index 2` 转换为
     `affine.apply(%arg7)[%8]`，即全局 k 索引
   - 因此分块后 bias/relu 条件仍然正确

9. **Buffer 复用的安全条件**
   - 只在同一 Block 内复用
   - 要求类型和 alignment 一致
   - 要求前一个 buffer 的最后使用严格早于后一个 alloc 定义
   - 有 `memref.dealloc` 的 buffer 直接跳过，避免释放后复用

10. **Vectorization 的边界**
    - `mini-vectorize` 复用上游 `linalg::vectorize`
    - 对 `linalg.matmul` 可以正常生成 `vector` 操作
    - 含 `linalg.index` + `select` 的融合 generic 会被上游 vectorizer 跳过，Pass 优雅跳过不报错
    - 需要注册 `VectorDialect` 并链接 `MLIRVectorDialect`

---

## 6. 当前局限与后续计划

### 已知局限

- 单 kernel `matmul + bias + relu` 目前用 `linalg.index` 条件实现 epilogue，依赖 reduction 顺序语义，不适合直接并行归约
- `mini.quantized_linear` 专用 lowering 仍保留两段 generic（fused quantize+matmul、dequantize），尚未变成单个量化 kernel
- `mini-tile` 使用固定 1x1x... tile size，尚未根据硬件 cache / 寄存器 / shared memory 自动选择 tile
- `mini-vectorize` 只向量化上游支持的 `linalg` 操作，含 `linalg.index` 的融合 generic 会被跳过
- `mini-buffer-reuse` 只在同一 Block 内、同类型同 alignment、无 dealloc 的简单场景复用 buffer
- 还没有真实运行时 benchmark，不能给出端到端加速百分比

### 后续建议

1. **真实性能验证**
   - 将 `ai_mlp.mlir` / `ai_quant.mlir` 生成的可执行代码接 `mlir-cpu-runner` 或自写 runtime
   - 统计运行时间、吞吐、峰值内存，计算相对未融合路径的加速比
2. **Matmul Epilogue 的并行版本**
   - 研究 GPU/block reduction + epilogue 融合 kernel
   - 或拆成 partial reduction + epilogue，避免依赖顺序执行的 `linalg.index`
3. **自动 Tiling 与调优**
   - 根据 shape、cache、寄存器预算选择 tile size
   - 对分块后的循环做循环交换、预取、软件流水
   - 对融合 generic 增加专用向量化/生成策略
4. **更强的 Buffer 复用**
   - 跨 Block liveness 分析
   - 更细粒度的 subview / 对齐合并
   - 静态内存规划与 buffer pool
5. **前端接入**
   - 从 PyTorch `torch.export` / ONNX 导出真实子图到 `mini` IR
   - 跑真实模型的 shape、dtype、量化参数和回归测试

---

## 7. 命令速查

```powershell
cd D:\TraeCode\compile\05-mlir

# 构建
.\build.ps1 -Config Release -Parallel 8

# 高层融合
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir --mini-fuse

# 融合 + lowering
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor

# Linalg 层融合
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-linalg-fuse

# 量化链融合
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir `
  --mini-quant-propagate

# 量化融合 + lowering
.\build\tools\Release\mini-opt.exe examples\ai_quant.mlir `
  --mini-quant-propagate --mini-lower-tensor

# bufferization + scf 循环
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor `
  --one-shot-bufferize=bufferize-function-boundaries=true `
  --convert-linalg-to-loops

# P3-6：buffer 复用
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor `
  --one-shot-bufferize=bufferize-function-boundaries=true `
  --mini-buffer-reuse

# P3-6：Tiling
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-tile

# P3-6：融合后 Tiling
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-fuse --mini-lower-tensor --mini-tile

# P3-6：Vectorization
.\build\tools\Release\mini-opt.exe examples\ai_mlp.mlir `
  --mini-lower-tensor --mini-vectorize

# 回归测试
D:\TraeCode\compile\tools\python312\python.exe tests\run_p3_6_checks.py
```
