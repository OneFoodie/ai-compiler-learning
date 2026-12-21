# AI 编译器工程师：角色、工作内容与知识体系

> 本文说明 AI 编译器工程师在企业中主要做什么、修改编译器的哪些阶段、需要哪些知识，以及如何结合本仓库的学习路线进行训练。
>
> 对应路线：[AI编译器工程师学习路线.md](AI编译器工程师学习路线.md)

---

## 1. 一句话定位

**AI 编译器工程师负责连接“模型/框架”和“硬件”，把高层 AI 计算图自动、正确、高效地转换成 CPU / GPU / NPU 上的执行代码，并保证性能、精度和工程稳定性。**

可以理解为站在 AI 软件栈中间的编译层：

```text
模型 / 算法
   ↓
PyTorch / TensorFlow / ONNX / Python DSL
   ↓
【AI 编译器工程师主战场】
图捕获 → 高层 IR → 中端优化 → Lowering → 后端代码生成 → 运行时
   ↓
CPU / GPU / NPU / 专用加速器
```

---

## 2. 在 AI 软件栈中的位置

```text
┌──────────────────────────────┐
│ 模型 / 算法：网络结构、训练    │
├──────────────────────────────┤
│ 框架 / DSL：PyTorch / ONNX /  │
│ TensorFlow / JAX / Python DSL│
├──────────────────────────────┤
│ AI 编译器                     │
│  图捕获 → 高层 IR → 中端优化   │
│  → Lowering → 后端 → 运行时    │
├──────────────────────────────┤
│ 硬件：CPU / GPU / NPU / ASIC  │
└──────────────────────────────┘
```

AI 编译器工程师不等同于：

- **模型/算法工程师**：关注模型结构、训练效果、精度指标
- **框架工程师**：关注 PyTorch / ONNX Runtime 等框架 API、图执行、训练系统
- **算子/Kernel 工程师**：手写 CUDA / Triton / NPU kernel 做极致性能优化
- **硬件/体系结构工程师**：设计芯片 ISA、缓存、带宽、计算单元

AI 编译工程师会与这些角色深度协作，核心优势在于**编译链路、IR 变换、自动优化和多硬件适配**。

---

## 3. AI 编译器工程师主要做什么

### 3.1 模型接入与前端图转换

- 把 PyTorch / ONNX / TensorFlow 计算图接入编译器
- 支持 `torch.export` / TorchDynamo / FX 图捕获
- 处理算子分解、自定义算子、动态 shape
- 做 shape / dtype / layout / 量化参数推导和校验
- 解决 graph break、unsupported op、导出失败等问题

目标：让一个新模型能被正确表示为高层 IR，并进入后续编译流程。

### 3.2 IR 设计与中端优化

这是最核心的工作：

- 定义或扩展 IR dialect、Op、Type、Attribute、Verifier
- 编写 Canonicalize、Fold、CSE、DCE、常量传播
- 算子融合、布局变换、量化传播、混合精度
- 内存规划、buffer 复用、tensor → memref
- 循环 tiling、交换、展开、向量化、调度
- 渐进式 lowering：高层 IR → 中层结构化 IR → 低层循环/内存 IR

### 3.3 Lowering 与后端代码生成

- 将中低层 IR 映射到 CPU / GPU / NPU
- 指令选择、寄存器分配、指令调度
- 循环分块、向量化、访存合并、shared memory
- Tensor Core / MMA、NPU 片上 SRAM / DMA
- 生成 kernel，或调用 cuBLAS / cuDNN / oneDNN 等库
- 或复用 LLVM / PTX / Triton / MLIR GPU / 厂商后端

### 3.4 运行时与部署衔接

- 图执行器、kernel 调度
- 内存池 / 显存管理
- 动态 shape 分派、JIT / AOT 编译缓存
- 多设备并行、通信与计算重叠
- batching、KV Cache、推理服务延迟优化
- 编译产物与部署 runtime 的接口

### 3.5 性能、精度与工程化

交付不仅是“能编译”，还要：

- **正确性**：与参考实现结果一致
- **精度**：fp32 / fp16 / bf16 / int8 / fp8 误差可控
- **性能**：延迟、吞吐、内存/显存占用、硬件利用率
- **稳定性**：不误编译、不崩溃、不出现性能回退
- **工程化**：单元测试、IR 测试、回归测试、CI、文档

日常工作包括：

- 用 profiler / Nsight / perf 找瓶颈
- 用 Roofline 判断计算受限还是访存受限
- 定位数值漂移、精度下降
- 调试 legalization 失败、pattern 未生效、crash、hang
- 为每个优化写测试和基准

---

## 4. 修改编译器的哪一步

AI 编译器不是只改某一个阶段，通常涉及：

```text
输入语言/图             IR 表示与优化              IR → 可执行
   │                         │                         │
C / Python / 计算图   →   分析、变换、Lowering   →   后端、kernel、运行时
```

| 阶段 | 是否重点 | 说明 |
|---|---|---|
| C → IR（传统语言前端解析） | 一般不是 | AI 编译器主要是接管计算图，不修改 C parser；C/C++ 自定义算子通常交给 Clang |
| IR 表示、解析、验证、分析、优化 | **核心** | 新增 tensor/量化 dialect、shape/dtype 校验、融合、布局、量化、内存规划、lowering |
| IR → 可执行文件/目标代码 | **重点** | tile/向量化、GPU/NPU 映射、kernel 生成、复用 LLVM/PTX/后端、运行时调度 |

准确说：

- **C 语言解析**由 Clang 负责，AI 编译器通常复用 Clang / LLVM，而不是修改 C→IR 的解析器
- **AI 前端**通常是新建“计算图捕获 + 算子接入”层，例如 TorchDynamo / torch.export / ONNX / TOSA / StableHLO
- **AI 中端**是最大工作量和价值所在
- **后端与运行时**也深度参与，特别是 GPU / NPU 时代

---

## 5. 高层 IR、中层 IR、低层 IR

### 5.1 高层 IR

高层 IR 保留计算图和张量语义，算子粒度粗、目标无关，适合图级优化。

例子：

```mlir
%mm = mini.matmul %x, %w : tensor<2x3xf32>, tensor<3x4xf32> -> tensor<2x4xf32>
%h  = mini.bias_add %mm, %b : tensor<2x4xf32>, tensor<4xf32> -> tensor<2x4xf32>
%y  = mini.relu %h : tensor<2x4xf32> -> tensor<2x4xf32>
```

特点：

- 一个 Op 代表一个完整算子
- 保留 shape / dtype / layout / 量化参数
- 通常值语义，不直接暴露指针/内存
- 与 CPU/GPU/NPU 解耦，便于多后端复用
- 适合：融合、常量折叠、布局传播、量化传播、内存规划

代表：PyTorch FX/Export、ONNX、StableHLO、TOSA、TVM Relay/Relax、XLA HLO、Torch-MLIR。

### 5.2 中层结构化 IR

例如 `linalg`、`tensor`、TVM TIR：

```mlir
%0 = tensor.empty() : tensor<2x4xf32>
%1 = linalg.fill ins(%cst : f32) outs(%0 : tensor<2x4xf32>) -> tensor<2x4xf32>
%2 = linalg.matmul ins(%x, %w : tensor<2x3xf32>, tensor<3x4xf32>)
                    outs(%1 : tensor<2x4xf32>) -> tensor<2x4xf32>
```

它仍然保留张量/结构化算子语义，但已经接近线性代数运算和索引映射，可做 tiling、融合、向量化、bufferization。

### 5.3 低层 IR

例如 `memref`、`scf`、`affine`、`llvm` dialect：

```mlir
scf.for %i = 0 to 2 step 1 {
  scf.for %j = 0 to 4 step 1 {
    %v = memref.load %x[%i, %j] : memref<2x4xf32>
    memref.store %v, %y[%i, %j] : memref<2x4xf32>
  }
}
```

特点：

- 显式内存分配与访存
- 显式循环和控制流
- 接近目标机器、便于最终 codegen

---

## 6. 中端优化具体做什么

中端优化是 AI 编译器收益最集中的地方，目标是：

```text
减少计算量 + 减少访存 + 提高并行度/硬件利用率 + 保持正确性
```

### 6.1 常量折叠、CSE、DCE、代数化简

- 常量折叠与常量传播：权重、shape、stride 相关计算提前算掉
- 公共子表达式消除 CSE：重复子图只算一次
- 死代码消除 DCE：删除无用的节点、输出、不可达分支
- 代数化简：`x + 0 → x`、`x * 1 → x`、`x - x → 0`
- 合并连续 `reshape`、`transpose`、`cast`、`slice`
- 简化 broadcast / padding / concat 的常量参数

### 6.2 算子融合

最有代表性的优化。例如把：

```text
matmul → bias_add → relu
```

融合成一个计算，避免中间张量写回全局内存再读回来：

```text
对每个输出 (i, j):
  acc = sum_k x[i,k] * w[k,j]
  acc = acc + bias[j]
  y[i,j] = max(acc, 0)
```

常见融合：

- 逐元素链：`add + mul + relu`
- `conv + batchnorm + relu`
- `matmul + bias_add + relu`
- `softmax`、`layernorm` 内部融合
- `QK^T + softmax + V` fused attention

需要考虑：shape/dtype/layout 兼容、依赖与别名、寄存器压力、shared memory 容量、重复计算和并行度。

### 6.3 布局与格式优化

- `NCHW ↔ NHWC` 等布局传播
- 消除/折叠连续 transpose、reshape
- 把布局变化吸收进矩阵乘/卷积参数或索引映射
- 减少真实的数据搬运
- 适配硬件偏好的内存格式

### 6.4 量化与混合精度

- 将 `quantize` 尽量前推，`dequantize` 尽量后移
- 识别并使用 `quantized_matmul`（`i8 × i8 → i32`）
- 传播 `scale` / `zero_point`
- 合并 requantize / clamp
- 常量权重提前量化
- `f32 → f16 / bf16 / fp8`
- 对精度敏感部分保留高精度累加
- 严格验证精度误差

### 6.5 内存规划与 Bufferization

- 张量生命周期分析，复用不再使用的 buffer
- 减少峰值显存/内存
- 安全的原地更新
- 消除不必要的中间 buffer
- tensor 值语义 → memref 显式内存
- buffer 对齐、内存池、静态/动态分配

### 6.6 Shape、dtype 与动态 shape 优化

- 静态 shape 特化
- 动态 shape 分桶/特化
- 删除冗余 shape 计算、broadcast、cast、slice
- 校验 shape/dtype 合法性，提前报错

### 6.7 循环与结构化算子优化

- **Tiling / Blocking**：小块放入 cache / shared memory / 寄存器
- **Loop Interchange**：调整循环顺序改善局部性
- **Loop Fusion / Fission**：合并或拆分循环
- **Unroll**：减少循环控制开销，增加指令级并行
- **Vectorization**：SIMD 向量化
- **LICM**：循环不变量外提
- **LSR**：强度削减
- **软件流水线 / 预取**：隐藏访存延迟
- **并行化**：多线程 / GPU block-thread / NPU 计算单元

### 6.8 并行切分与调度

- batch 切分
- 张量并行、流水线并行
- 按设备切分计算图
- 通信与计算重叠
- 多流 / 多队列调度
- 大模型推理的 batching、KV Cache、Prefill/Decode 优化

### 6.9 分析与代价模型

中端优化依赖：

- Shape/Dtype 分析
- 别名与内存依赖分析
- 生命周期/活跃变量分析
- 支配树与循环信息
- 访存与计算代价估算
- 硬件 Roofline / cache / shared memory / 寄存器限制

优化决策可以有手写启发式、代价模型或自动调优。

---

## 7. 用真实数据理解流程

取简单 MLP 示例：

```text
x = [[1, 2, 3],            w = [[1, 0, 1, 0],
     [4, 5, 6]]                 [0, 1, 0, 1],
                                [1, 1, 0, 1]]
b = [0, -8, 2, -12]
```

数据流：

```mermaid
flowchart TD
    X(["x[2x3] f32<br/>[1, 2, 3]<br/>[4, 5, 6]"])
    W(["w[3x4] f32<br/>[1, 0, 1, 0]<br/>[0, 1, 0, 1]<br/>[1, 1, 0, 1]"])
    MM["mini.matmul<br/>[4, 5, 1, 5]<br/>[10, 11, 4, 11]"]
    BIAS["mini.bias_add<br/>b = [0, -8, 2, -12]<br/>[4, -3, 3, -7]<br/>[10, 3, 6, -1]"]
    RELU["mini.relu<br/>[4, 0, 3, 0]<br/>[10, 3, 6, 0]"]
    QUANT["mini.quantize<br/>scale=0.5, zp=0 → i8<br/>[8, 0, 6, 0]<br/>[20, 6, 12, 0]"]
    X --> MM
    W --> MM
    MM --> BIAS
    BIAS --> RELU
    RELU --> QUANT
```

单元素追踪：

```text
y[1][3] = 4*0 + 5*1 + 6*1 = 11
bias_add: 11 + (-12) = -1
relu: max(-1, 0) = 0
quantize: clamp(roundeven(0 / 0.5) + 0, -128, 127) = 0
```

对应的 IR 降级：

```text
高层 IR:
  mini.matmul / mini.bias_add / mini.relu / mini.quantize

中层 IR:
  linalg.matmul / linalg.generic / tensor.empty / tensor

低层 IR:
  memref.alloc / memref.load / memref.store / scf.for

最终:
  LLVM IR / GPU PTX / NPU 指令 / 机器码
```

这说明：**中端优化改变的是 IR 的表达和计算/访存组织方式，而不是改变数据的数学语义。**

---

## 8. 知识体系与技能树

| 层次 | 需要掌握的内容 |
|---|---|
| 编程基础 | C++17/20、Python、CMake、调试与测试 |
| 编译器基础 | 编译原理、AST、IR、SSA、CFG、支配树、Pass、模式重写 |
| LLVM | LLVM IR、New Pass Manager、常见优化 Pass、代码生成流程 |
| MLIR | Dialect、ODS/TableGen、Verifier、Pattern、Conversion、Bufferization、Linalg/Tensor/MemRef |
| 模型框架 | PyTorch、Autograd、TorchDynamo、torch.export、TorchInductor、ONNX |
| AI 编译器 | 图优化、算子融合、布局、量化、内存规划、渐进式 lowering |
| 性能优化 | GPU/NPU 架构、CUDA/Triton、Tiling、Roofline、Profiling |
| 工程能力 | 自动化测试、IR 测试、性能回归、CI、文档、代码评审 |

### 8.1 AI 编译器常见工具与项目

- **LLVM**：底层 IR、优化器、代码生成、MC 层
- **MLIR**：多级 IR、Dialect、渐进式 lowering
- **TVM**：Relay/Relax、TIR、AutoTVM/Ansor
- **Triton**：Python 风格 GPU kernel DSL
- **TensorRT / TensorRT-LLM**：NVIDIA 推理优化引擎
- **XLA / OpenXLA / StableHLO**：TensorFlow/JAX 编译栈
- **IREE**：基于 MLIR 的端到端编译和运行时
- **ONNX Runtime**：模型推理运行时
- **vLLM / SGLang**：大模型推理与调度

### 8.2 对应本仓库项目

| 项目 | 训练目标 |
|---|---|
| `01-mini-compiler` | C++ 工程、词法/语法/语义、AST、VM、x64 基础 |
| `02-llvm-pass` | LLVM IR、Pass、mem2reg、内联、GVN、SCCP、LICM、LSR、循环优化 |
| `03-llvm-newpm` | 真正的 LLVM 24 New Pass Manager、分析管理器、可混用内置 Pass 的 pipeline |
| `04-asm-insight` | 汇编、ABI、反汇编、指令语义理解 |
| `05-mlir` | MLIR dialect、ODS、Verifier、Pattern、Lowering、tensor/linalg/memref、量化 |

---

## 9. 学习时主要做什么

建议按“先能看懂 → 能改 → 能设计 → 能优化真实性能”的路径：

### 阶段 1：搭建基础

- 学 C++ / CMake / Python
- 能编译调试 LLVM、MLIR 等大型 C++ 项目
- 理解编译流水线、IR、SSA、CFG

### 阶段 2：写小 Pass

- 写常量折叠、CSE、DCE、mem2reg、GVN、LICM、SCCP、ADCE
- 用 lit / FileCheck / 单元测试验证
- 在 `02-llvm-pass`、`03-llvm-newpm` 中实现这些优化

### 阶段 3：学 MLIR

- 学 ODS / TableGen 定义 Op 和 Verifier
- 写 Pattern Rewrite、Conversion、Lowering
- 学 `tensor` / `linalg` / `memref` / `scf` / `arith`
- 在 `05-mlir` 中新增 AI ops、lowering、bufferize

### 阶段 4：做 AI 编译优化

- 算子融合：`matmul + bias + relu`
- 量化传播：`quantize / qmatmul / dequantize`
- 布局传播与 transpose 消除
- 内存复用与 bufferization
- tiling / vectorization

### 阶段 5：性能与精度验证

- 用 PyTorch Profiler / Nsight / perf 分析瓶颈
- 用 Roofline 判断瓶颈类型
- 对比数值误差，建立回归测试
- 写性能报告和优化复盘

### 阶段 6：接近企业级能力

- 独立完成端到端编译链路
- 在真实模型或真实硬件上取得可量化收益
- 输出设计文档、RFC、测试和复盘

---

## 10. 能力验收标准

可以用以下问题检验自己：

- [ ] 能解释 AI 编译器在“模型→框架→IR→后端→硬件”中的位置吗？
- [ ] 能说清高层 IR、中层 IR、低层 IR 的区别吗？
- [ ] 能独立定义一个 Op，并实现 Verifier、Fold 和 Pattern 吗？
- [ ] 能实现一个 Lowering Pass，把高层 Op 降为 `linalg` / `memref` / `scf` 吗？
- [ ] 能解释常量折叠、CSE、DCE、GVN、LICM、SCCP、ADCE 的作用吗？
- [ ] 能设计一个算子融合或量化传播方案吗？
- [ ] 能用 Profiler 找到性能瓶颈并给出优化依据吗？
- [ ] 能写单元测试、IR 测试和数值精度验证吗？
- [ ] 能读懂 LLVM / MLIR / PyTorch / Triton 中一条完整的编译链路吗？

---

## 11. 常见误区

- **只学写 Pass，不关心硬件和性能**：Pass 不是目的，性能、精度和可部署性才是。
- **把 AI 编译器等同于手写 kernel**：手写 kernel 很重要，但编译器负责的是自动化转换、优化与多硬件复用。
- **只追求融合，不考虑寄存器压力和访存**：融合过度可能降低 occupancy 或增加复杂度。
- **忽略正确性和数值精度**：优化不能破坏语义，浮点重排、量化溢出、NaN/Inf 都需要验证。
- **只改 IR 不做验证**：必须有 IR 测试、单元测试、端到端回归和性能基准。
- **只看框架上层，不看底层代码生成**：真正的性能收益常发生在 lowering、tiling、内存规划和后端调度。

---

## 12. 总结

AI 编译器工程师的主要工作是：

```text
把模型接进来
  → 表示成可分析、可验证、可优化的多层 IR
  → 做图优化、算子融合、布局、量化、内存规划
  → 渐进式 Lowering 到循环 / 内存 / 目标方言
  → 生成 CPU / GPU / NPU 代码
  → 接入运行时
  → 用精度和性能数据证明改动可靠
```

对应到学习上就是：**先能读懂并修改编译器源码，再能写 Pass 和 Lowering，最后能结合硬件和性能数据做端到端优化。**
