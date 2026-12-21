# AI 编译器工程师学习路线与能力要求

> 延伸阅读：[AI 编译器工程师角色与知识体系](AI编译器工程师角色与知识体系.md)，说明 AI 编译工程师在企业中主要做什么、修改编译器的哪些阶段，以及中端优化与知识体系。

> 适用范围：AI 编译器工程师入门、转岗与进阶培养。
>
> 首轮学习周期：24 周，每周约 10 小时（总计约 240 小时）。
>
> 精通阶段：不以固定周数限制，以“能够独立解决企业实际工程问题”为最终衡量标准。
>
> 说明：本路线强调“原理理解 + 动手实现 + 性能与精度验证 + 工程交付”，每个阶段都必须有可运行代码、测试或量化报告作为产出，避免只停留在阅读资料。

---

## 1. 培养目标

完成本路线后，应具备以下能力：

1. 理解 AI 编译器在“框架计算图 → 高层 IR → 中端优化 → 后端代码生成 → 推理运行时”中的位置和职责。
2. 能使用 C++、Python 进行编译器与算子相关开发，能读懂并修改 LLVM、MLIR、PyTorch、Triton 等项目的核心代码。
3. 能独立完成一个 AI 算子的端到端编译路径：图捕获/IR 表示/验证 → 优化/降级 → 目标代码生成或 kernel 实现 → 精度与性能验证。
4. 具备性能分析与调优能力，能够根据硬件指标定位访存瓶颈、并行瓶颈和计算瓶颈。
5. 能遵守工程规范：编写单元测试、回归测试、CI 检查、设计文档和性能报告。
6. 精通阶段能够作为技术骨干或架构师，独立承担跨层、跨团队的 AI 编译工程问题。

---

## 2. 阶段总览

| 阶段 | 学习内容 | 建议周期 | 阶段核心产出 |
|---|---|---|---|
| 入门 | C++、Python、计算机体系结构、张量计算 | 4 周 | C++ 张量小库 + 基准测试 |
| 基础 | 编译原理、IR、SSA、计算图、Pass | 4 周 | 小型前端/Pass 实现 + 测试 |
| 进阶 | PyTorch、TorchDynamo、TorchInductor | 4 周 | 图捕获、自定义算子与 Inductor 分析报告 |
| 高级 | LLVM、MLIR、编译优化、代码生成 | 4 周 | 自定义 MLIR dialect/Pass/Lowering 示例 |
| 专业 | Triton、GPU、NPU、硬件性能优化 | 4 周 | Triton/CUDA kernel + Roofline 性能报告 |
| 实战 | 企业级项目、性能分析、精度验证 | 4 周 | 端到端项目 + 精度/性能/回归测试 |
| 精通 | 编译器架构、深度优化、大模型编译 | 持续深入 | 独立解决企业实际工程问题的完整证据链 |

---

## 3. 详细学习要求

### 3.1 入门阶段（第 1–4 周）

#### 学什么、为什么学

- **C++（C++17/20）**：RAII、智能指针、拷贝/移动语义、模板、STL、异常、编译与链接、CMake、调试工具。LLVM、MLIR、TVM、TensorRT 等核心代码以 C++ 为主，必须能读写和调试。
- **Python 与 NumPy**：Python 基础、虚拟环境/包管理、NumPy 数组、广播、视图与拷贝。PyTorch、Triton、图捕获工具和测试脚本大量使用 Python。
- **计算机体系结构**：CPU 流水线、缓存层次（L1/L2/L3）、虚拟内存、ABI/调用约定、SIMD、分支预测。AI 编译器的很多优化本质上是围绕内存层次和并行展开的。
- **张量计算基础**：tensor 的 shape、stride、layout、dtype、广播、矩阵乘、卷积、逐元素运算、reduce、FLOPs、访存量、算术强度。必须理解 AI 编译器处理的“数据对象”是什么。

#### 怎么学习、按照什么顺序学习

1. 先复习 C++ 基础，掌握一个构建系统（CMake 或 Make），能独立编译多文件 C++ 工程。
2. 学习 Python 虚拟环境、NumPy 基本操作和数组布局。
3. 学习计算机体系结构中的缓存、内存层次、流水线和 ABI。
4. 学习张量基础与常见 AI 算子，理解 shape/stride 和访存。
5. 用 C++ 写一个小型张量库，并用 Python/NumPy 做结果对照。

#### 官方学习资料及教程链接

- [cppreference C++ 参考](https://en.cppreference.com/w/cpp)
- [C++ Core Guidelines](https://isocpp.github.io/CppCoreGuidelines/CppCoreGuidelines)
- [Compiler Explorer](https://godbolt.org/)：查看 C++ 到汇编的对应关系
- [Python 官方教程](https://docs.python.org/3/tutorial/)
- [NumPy 官方文档](https://numpy.org/doc/stable/)
- [CSAPP: Computer Systems: A Programmer's Perspective](https://csapp.cs.cmu.edu/)
- [MIT OCW 18.06 Linear Algebra](https://ocw.mit.edu/courses/18-06-linear-algebra-spring-2010/)
- [PyTorch Tutorials](https://pytorch.org/tutorials/)

本仓库配套笔记：

- [C++ 基础与现代特性（C++11 → C++20）](C++基础与现代特性.md)
- [CMake 知识库](CMake知识库.md)

#### 动手实践任务

1. 使用 C++ 实现一个最小 `Tensor` 类：支持 `shape`、`stride`、`dtype`、数据分配和创建。
2. 实现 naive `matmul`、`conv2d`、`relu`、`bias_add`，并编写 C++ 单元测试。
3. 使用 Python/NumPy 实现相同运算，对比 C++ 输出与误差。
4. 使用 `perf`、任务管理器或简单计时器，对比不同矩阵规模下的运行时间。
5. 编写一份分析笔记：为什么大矩阵乘法通常受内存带宽限制？FLOPs 和字节数如何估算？

#### 掌握程度及验收标准

- [ ] 能在不依赖 IDE 自动生成的情况下配置并构建一个 CMake C++ 项目。
- [ ] 能解释 tensor 的 shape、stride、广播规则，以及 contiguous 与非 contiguous 的区别。
- [ ] 能独立实现 naive matmul、relu、bias_add，并通过与 NumPy 的对照测试。
- [ ] 能说清缓存层次、访存带宽、算术强度和 Roofline 的基本概念。
- [ ] 能使用调试器或 Profiler 找到简单的越界、性能热点问题。

#### 企业实际工作中的应用

- 阅读和修改编译器、算子库中的 C++ 源码。
- 为 IR 类型系统、Tensor 抽象、shape/stride 推导补充工具与测试。
- 编写性能基准和数据布局验证工具。
- 分析新增算子或布局变换带来的内存与性能影响。

---

### 3.2 基础阶段（第 5–8 周）

#### 学什么、为什么学

- **编译原理**：词法分析、语法分析、AST、语义分析、IR 生成、优化、代码生成的基本流程。
- **IR 基础**：LLVM IR 的 module/function/basic block/instruction 结构，三地址码思想，类型系统，SSA 形式。
- **SSA 与支配关系**：φ 节点、支配树、支配边界、SSA 构造与销毁、值编号。
- **计算图**：计算图的节点、边、shape/dtype 推导、动态 shape、图与 CFG 的区别与联系。
- **Pass 与模式重写**：分析 Pass 与变换 Pass、PassManager、常量折叠、代数化简、CSE、DCE、内联、循环优化。

这一阶段是后续所有编译优化工作的基础。看不懂 IR、不理解 SSA，就无法正确编写或调试 Pass。

#### 怎么学习、按照什么顺序学习

1. 学习编译器的整体流水线，手写一个简单 lexer + recursive descent parser + AST。
2. 阅读 LLVM IR 语言参考，理解基础指令、类型、基本块和 `verify` 的意义。
3. 学习 SSA、φ 节点、支配树和支配边界，尝试手动画出示例函数的 CFG 与支配树。
4. 学习 Pass 分类、PassManager 和常见优化原理。
5. 实现或扩展一个小型 Pass，并编写 IR 级测试。

#### 官方学习资料及教程链接

- [Crafting Interpreters](https://craftinginterpreters.com/)
- [Stanford CS143: Compilers](https://web.stanford.edu/class/cs143/)
- [LLVM Language Reference Manual](https://llvm.org/docs/LangRef.html)
- [LLVM Programmer's Manual](https://llvm.org/docs/ProgrammersManual.html)
- [LLVM Passes](https://llvm.org/docs/Passes.html)
- [Writing an LLVM Pass](https://llvm.org/docs/WritingAnLLVMPass.html)
- [The New Pass Manager](https://llvm.org/docs/NewPassManager.html)
- [SSA-Based Compiler Design](https://link.springer.com/book/10.1007/978-1-0716-1720-5)
- [LLVM Command Guide: opt](https://llvm.org/docs/CommandGuide/opt.html)
- [LLVM Command Guide: FileCheck](https://llvm.org/docs/CommandGuide/FileCheck.html)

#### 动手实践任务

1. 实现一个简单语言前端：支持变量、算术、if/else、while、函数，输出三地址 IR。
2. 使用 LLVM IR 手写一个带循环和分支的函数，运行 `llvm-as`、`opt -verify` 验证。
3. 实现至少 3 个 Pass：
   - 常量折叠与代数化简
   - 公共子表达式消除（CSE）
   - 死代码消除（DCE）
4. 选做：实现简化版 `mem2reg` 或 GVN，并说明支配树/支配边界的用途。
5. 用 FileCheck 或自定义脚本为每个 Pass 编写回归测试。

#### 掌握程度及验收标准

- [ ] 能解释编译器的前端、IR、优化器、后端各自职责。
- [ ] 能写出合法的 SSA 形式 IR，并解释 φ 节点出现的原因。
- [ ] 能画出简单函数的 CFG、支配树，并判断某个定义是否支配某使用。
- [ ] 能独立实现并测试常量折叠、CSE、DCE 等基础 Pass。
- [ ] 能使用 `opt`、`verify`、`FileCheck` 等工具验证 IR 与 Pass 输出。

#### 企业实际工作中的应用

- 编写和维护 IR 的 canonicalization、常量折叠、死代码消除等基础 Pass。
- 定位优化 Pass 导致的误优化、崩溃、验证失败问题。
- 将框架图或前端 AST 转换为内部 IR。
- 为 IR 变换编写 IR 级测试与回归用例。

---

### 3.3 进阶阶段（第 9–12 周）

#### 学什么、为什么学

- **PyTorch 基础**：Tensor、Autograd、`nn.Module`、`torch.compile`、设备与 dtype。
- **图捕获与图导出**：TorchDynamo、FX Graph、`torch.export`、动态 shape、graph break。
- **TorchInductor**：高层图如何降级为循环/内核、调度与代码生成、动态 shape 处理。
- **自定义算子与后端接入**：`torch.library`/custom op、算子分解（decomposition）、fallback、注册后端。
- **量化与模型压缩基础**：PTQ/QAT、`quantize/dequantize`、常见的精度与性能权衡。

现代 AI 编译器的入口通常不再只是“源码文件”，而是 PyTorch/ONNX 计算图。理解 PyTorch 2.x 的编译链路，是进入 AI 编译器工程的关键。

#### 怎么学习、按照什么顺序学习

1. 掌握 PyTorch 基础张量操作、自动求导和 `nn.Module`。
2. 学习 `torch.compile` 与 TorchDynamo 的图捕获机制，观察 FX Graph。
3. 学习 `torch.export` 的导出流程、动态 shape 和约束。
4. 学习 TorchInductor 的职责：图降级、调度、生成 Triton/C++ 代码。
5. 实践自定义算子、算子分解和图捕获问题定位。
6. 选做一个量化模型并检查量化/反量化节点与精度变化。

#### 官方学习资料及教程链接

- [PyTorch 官方文档](https://pytorch.org/docs/stable/index.html)
- [PyTorch Tutorials](https://pytorch.org/tutorials/)
- [PyTorch Compiler 文档](https://pytorch.org/docs/stable/torch.compiler.html)
- [torch.export 文档](https://pytorch.org/docs/stable/export.html)
- [TorchDynamo Deep Dive](https://pytorch.org/docs/stable/torch.compiler_dynamo_deepdive.html)
- [TorchInductor 文档入口](https://pytorch.org/docs/stable/torch.compiler.html)
- [TorchScript / FX 文档](https://pytorch.org/docs/stable/fx.html)
- [TorchDynamo GitHub](https://github.com/pytorch/pytorch/tree/main/torch/_dynamo)
- [ONNX 官网](https://onnx.ai/)

#### 动手实践任务

1. 使用 `torch.export` 导出一个简单 MLP，打印其图、输入输出 shape、dtype 和算子列表。
2. 使用 `torch.compile` 编译一个模型，结合 `TORCH_COMPILE_DEBUG=1` 查看图捕获与 Inductor 输出。
3. 构造一个会产生 graph break 的 Python 代码片段，定位原因并改写代码消除 graph break。
4. 使用 `torch.library` 注册一个自定义算子，并让模型在导出或编译流程中正确调用它。
5. 选做一个模型的动态量化或静态量化，比较原始模型与量化模型的精度和延迟。
6. 写一份报告，比较 eager、Dynamo 图捕获、Inductor 生成代码三者的关系。

#### 掌握程度及验收标准

- [ ] 能说清 TorchDynamo、AOTAutograd、TorchInductor 各自的职责。
- [ ] 能导出模型并阅读 FX/export 图，识别算子、shape、dtype 和布局信息。
- [ ] 能定位并解决至少一个 graph break 或 unsupported operator 问题。
- [ ] 能注册自定义算子并保证导出/编译流程正确执行。
- [ ] 能量化一个简单模型，记录精度变化并解释原因。

#### 企业实际工作中的应用

- 模型接入与图捕获适配：解决 graph break、算子不支持、动态 shape 等问题。
- 将新算子接入 PyTorch 编译栈，编写 decomposition 或 custom op。
- 分析 Inductor 生成的代码与调度结果，定位性能或精度问题。
- 在模型压缩、量化、混合精度方案中评估编译器支持与性能收益。

---

### 3.4 高级阶段（第 13–16 周）

#### 学什么、为什么学

- **LLVM**：
  - LLVM IR、PassManager、分析/变换 Pass、New PM
  - 指令选择、寄存器分配、调度、MC 层与目标代码生成的整体流程
  - LLVM 与 Clang、TableGen、后端目标的基本关系
- **MLIR**：
  - 多级 IR、Dialect、Operation、Type、Attribute
  - ODS（Operation Definition Specification）、TableGen、Verifier、Fold、Canonicalizer
  - Pattern Rewrite、Conversion/DialectConversion、TypeConverter
  - 常见 dialect：`tensor`、`linalg`、`memref`、`scf`、`arith`、`func`、`vector`、`affine`、`gpu`
  - 渐进式 Lowering（Progressive Lowering）与 Bufferization
  - shape/dtype 验证、动态 shape、tensor 值语义到 memref 内存语义的转换
- **编译优化**：
  - 常量折叠、CSE、DCE、内联、循环优化
  - 布局、分块、向量化、算子融合、量化
  - 代价模型与 profile 驱动优化的基本概念

这一阶段是 AI 编译器工程师的核心技术区。现代 AI 编译器通常以 MLIR/LLVM 为基础构建多层 IR，并最终降到 LLVM IR、GPU/NPU 方言或专用运行时。

#### 怎么学习、按照什么顺序学习

1. 复习 LLVM IR 与 New Pass Manager，理解一个 LLVM Pass 的完整生命周期。
2. 学习 MLIR 基础：为什么需要多级 IR、Dialect 如何组织、ODS 如何定义 Op。
3. 跟着 MLIR Toy Tutorial 走通：词法/语法 → 自定义 dialect → Pass → Lowering。
4. 学习 Pattern Rewrite、ConversionTarget、DialectConversion 和 TypeConverter。
5. 学习 `tensor`/`linalg`/`memref`/`scf` 相关 lowering 与 bufferization。
6. 在本地项目中新增一个自定义 Op，实现 Verifier、Fold、Pattern 与 Lowering，并编写测试。

#### 官方学习资料及教程链接

- [LLVM 官方文档](https://llvm.org/docs/)
- [LLVM Code Generator](https://llvm.org/docs/CodeGenerator.html)
- [LLVM GlobalISel](https://llvm.org/docs/GlobalISel/)
- [LLVM TableGen](https://llvm.org/docs/TableGen/)
- [The New Pass Manager](https://llvm.org/docs/NewPassManager.html)
- [MLIR 官方文档](https://mlir.llvm.org/docs/)
- [MLIR Toy Tutorial](https://mlir.llvm.org/docs/Tutorials/Toy/)
- [MLIR Dialects](https://mlir.llvm.org/docs/Dialects/)
- [MLIR Linalg Dialect](https://mlir.llvm.org/docs/Dialects/Linalg/)
- [MLIR Testing Guide](https://mlir.llvm.org/docs/TestingGuide/)
- [LLVM/MLIR GitHub](https://github.com/llvm/llvm-project)
- [TVM 官方文档](https://tvm.apache.org/docs/)
- [OpenXLA 官方文档](https://openxla.org/xla)
- [IREE 官方文档](https://iree.dev/)

#### 动手实践任务

1. 在自定义 dialect 中新增 2–3 个算子（如 `matmul`、`relu`、`quantize`），实现 ODS 定义与 Verifier。
2. 为自定义算子实现 Fold/Canonicalize 或 Pattern 重写。
3. 实现一个 Lowering Pass：把高层 tensor 算子降到 `linalg`/`tensor`，再 bufferize 到 `memref`，最后降到 `scf` 或 LLVM dialect。
4. 使用 `--mlir-print-ir-after-all`、`--mlir-print-ir-before-all` 等调试输出定位转换失败问题。
5. 使用 FileCheck 或 `mlir-opt` 编写回归测试，覆盖合法与非法的 shape/dtype。
6. 选做：实现一个简单算子融合 Pass 或布局变换 Pass，并用 IR 对比验证结果。

#### 掌握程度及验收标准

- [ ] 能解释 LLVM IR、MLIR 多级 IR 与渐进式 Lowering 的差异和联系。
- [ ] 能独立使用 ODS 定义 Op、Type、Verifier，并生成可用的 C++ 类。
- [ ] 能编写 Pattern 与 Lowering Pass，把高层算子降到更低层 dialect。
- [ ] 能处理常见问题：未加载 dependent dialect、未清理的非法 op、类型转换失败、builder 插入点错误。
- [ ] 能为自定义 dialect/Pass 编写可重复运行的测试。

#### 企业实际工作中的应用

- 设计和维护 AI 编译器的高层/中层 dialect、算子定义与类型系统。
- 新增算子或模型的 lowering 链路，解决 legalization、canonicalization 和 bufferization 问题。
- 编写图级/张量级优化 Pass，如算子融合、布局变换、量化传播、死代码消除。
- 将 MLIR 降到 LLVM dialect 或目标方言，并与后端和运行时对接。

---

### 3.5 专业阶段（第 17–20 周）

#### 学什么、为什么学

- **Triton**：
  - Triton kernel 编程模型、block/tile 抽象、线程块映射
  - 常见算子：vector add、matmul、softmax、layernorm、fused attention
  - autotune、mask、边界处理、shared memory/寄存器使用
- **GPU 体系结构与性能优化**：
  - SIMT、warp、线程层次、occupancy
  - 全局内存、共享内存、寄存器、L1/L2 缓存、访存合并
  - Tensor Core/MMA 指令、异步拷贝、双缓冲
  - Roofline 模型、算术强度、计算受限与访存受限
- **NPU/专用加速器**：
  - 片上 SRAM/scratchpad、DMA、专用矩阵单元
  - 算子映射、数据流调度、tiling、内存复用
  - 与 GPU 架构的差异和编译流程差异
- **性能分析工具**：
  - PyTorch Profiler、Nsight Systems、Nsight Compute、`ncu`、`nsys`
  - 带宽、延迟、吞吐、occupancy、stall 指标

AI 编译器的最终价值体现在生成代码的性能上。必须能把 IR 优化与真实硬件指标对应起来。

#### 怎么学习、按照什么顺序学习

1. 学习 GPU 架构与 CUDA 基础，理解 thread/block/warp 和内存层次。
2. 学习 Triton 官方教程，从简单向量运算到 matmul、softmax、layernorm。
3. 使用 Profiler 采集 kernel 执行时间和硬件指标，计算带宽与算术强度。
4. 学习 Roofline 模型，判断瓶颈在计算还是访存。
5. 学习 NPU/加速器的基本架构和编译器映射方式，理解 DMA/SRAM/tiling。
6. 完成一个 kernel 优化项目并输出性能分析报告。

#### 官方学习资料及教程链接

- [Triton 官方文档](https://triton-lang.org/main/index.html)
- [Triton Tutorials](https://triton-lang.org/main/getting-started/tutorials/index.html)
- [Triton GitHub](https://github.com/triton-lang/triton)
- [CUDA C++ Programming Guide](https://docs.nvidia.com/cuda/cuda-c-programming-guide/)
- [CUDA C++ Best Practices Guide](https://docs.nvidia.com/cuda/cuda-c-best-practices-guide/)
- [Nsight Compute 文档](https://docs.nvidia.com/nsight-compute/)
- [Nsight Systems 文档](https://docs.nvidia.com/nsight-systems/)
- [PyTorch Profiler 文档](https://pytorch.org/docs/stable/profiler.html)
- [MLIR GPU Dialect](https://mlir.llvm.org/docs/Dialects/GPU/)
- [TVM 文档](https://tvm.apache.org/docs/)
- [OpenXLA 文档](https://openxla.org/xla)
- [Roofline 模型论文（ACM）](https://dl.acm.org/doi/10.1145/1498765.1498785)

#### 动手实践任务

1. 用 Triton 实现 vector add、matmul、softmax、layernorm，并与 PyTorch 结果对比。
2. 实现 fused `matmul + bias + relu` 或 fused softmax kernel，验证精度并测延迟。
3. 使用 `ncu` / `nsys` / PyTorch Profiler 采集至少一个 kernel 的带宽、compute throughput、occupancy、stall 原因。
4. 调整 BLOCK size、num_warps、tile 大小，比较性能变化，并用 Roofline 解释原因。
5. 选做：用 CUDA 手写一个 shared memory tiled matmul，对比 Triton 与 PyTorch 性能。
6. 选做：查阅一种 NPU 或 MLIR GPU lowering 方案，写一份映射流程说明。

#### 掌握程度及验收标准

- [ ] 能解释 SIMT、warp、occupancy、访存合并、shared memory、Tensor Core 的作用。
- [ ] 能独立写出正确的 Triton kernel，并处理边界、mask 和数值稳定性。
- [ ] 能使用 Profiler 采集性能指标，判断计算受限还是访存受限。
- [ ] 能根据 profiling 结果完成至少一次有效优化，并量化提升幅度。
- [ ] 能解释 GPU 与 NPU 在存储层次、并行模型和编译流程上的差异。

#### 企业实际工作中的应用

- 编写和优化 AI 算子 kernel，定位访存瓶颈、bank conflict、occupancy 不足等问题。
- 为模型中的热点算子（matmul、attention、softmax、norm）实现融合 kernel。
- 将算子映射到 GPU/NPU 后端，配合硬件团队完成性能验证。
- 输出性能分析报告，指导模型侧、框架侧和编译器侧的协同优化。

---

### 3.6 实战阶段（第 21–24 周）

#### 学什么、为什么学

- **企业级项目流程**：需求分析、模型接入、基线建立、实现、测试、性能验证、发布/回滚。
- **性能分析**：
  - 基准方法：warm-up、重复次数、冷启动与稳态、吞吐与延迟、P50/P99
  - 指标：端到端延迟、算子延迟、带宽、缓存命中、占用率、CPU/GPU 利用
  - 回归测试：性能基线、CI 自动对比、阈值告警
- **精度验证**：
  - fp32/fp16/bf16/int8/int4 的数值差异
  - 指标：最大绝对误差、最大相对误差、余弦相似度、SNR、`allclose`
  - 随机种子、边界值、NaN/Inf、动态 shape、量化误差
- **工程化能力**：
  - 单元测试、IR 测试（lit/FileCheck）、端到端测试
  - CI 集成、日志与诊断信息、可复现脚本、设计文档、代码评审

这一阶段将前面学到的知识整合为可交付的工程成果。

#### 怎么学习、按照什么顺序学习

1. 选定一个端到端实战项目（建议结合自己的仓库项目或真实模型）。
2. 建立可复现的基线：模型、输入、精度、性能指标和运行环境。
3. 实现编译链路或优化改动，每完成一步都补充测试。
4. 做正确性/精度验证，再系统做性能分析与回归。
5. 整理优化报告、缺陷复盘和设计文档，按企业代码评审标准重构代码。

#### 官方学习资料及教程链接

- [PyTorch Testing 文档](https://pytorch.org/docs/stable/testing.html)
- [torch.testing.assert_close](https://pytorch.org/docs/stable/generated/torch.testing.assert_close.html)
- [PyTorch Profiler](https://pytorch.org/docs/stable/profiler.html)
- [LLVM lit 工具](https://llvm.org/docs/CommandGuide/lit.html)
- [LLVM FileCheck](https://llvm.org/docs/CommandGuide/FileCheck.html)
- [MLIR Testing Guide](https://mlir.llvm.org/docs/TestingGuide/)
- [Google Benchmark](https://github.com/google/benchmark)
- [Nsight Systems](https://docs.nvidia.com/nsight-systems/)
- [Nsight Compute](https://docs.nvidia.com/nsight-compute/)
- [ONNX Runtime 文档](https://onnxruntime.ai/docs/)
- [TensorRT 文档](https://docs.nvidia.com/deeplearning/tensorrt/)

#### 动手实践任务

1. 完成一个端到端项目，例如：
   - PyTorch 模型导出 → 自定义 IR/Pass 优化 → Triton/CUDA kernel 或 MLIR lowering → 输出结果
   - 或者为一个小型 Transformer block 建立图优化 + 算子融合 + 性能验证
2. 建立精度测试：与 PyTorch 参考实现对比，设置合理的 `atol/rtol` 或余弦相似度阈值。
3. 建立性能基准：记录 baseline 与优化后的端到端延迟、kernel 延迟、吞吐、显存/内存占用。
4. 编写 CI 脚本：自动运行单元测试、IR 测试、精度测试和性能回归阈值检查。
5. 提交一份完整报告：问题定义、方案、实现、正确性数据、性能数据、风险与后续计划。

#### 掌握程度及验收标准

- [ ] 能独立搭建可复现的基准测试和精度验证流程。
- [ ] 端到端项目能够稳定运行，核心路径有自动化测试。
- [ ] 能给出优化前后的性能对比，并解释主要收益来源。
- [ ] 能定位至少一个精度回归或性能回归问题，并给出根因与修复。
- [ ] 代码、脚本、文档齐全，能让其他工程师按文档复现结果。

#### 企业实际工作中的应用

- 将新模型、新算子或新后端从原型推进到可上线状态。
- 负责性能与精度回归，定位线上性能回退、数值漂移和显存/内存问题。
- 编写技术方案与评审文档，推动跨团队合作。
- 建立 CI、监控和回滚机制，保证编译器改动可控。

---

### 3.7 精通阶段（持续深入）

#### 学什么、为什么学

- **编译器架构设计**：
  - 多层 IR/Dialect 分层、Pass 管线、扩展机制、版本兼容与演进
  - 多后端/异构编译、运行时与编译器的边界
  - 代价模型、自动调优、Profile 驱动优化
  - 编译器质量体系：验证、回归、正确性、安全与可维护性
- **深度优化**：
  - 算子融合、布局变换、tiling、内存规划、buffer 复用
  - 动态 shape、稀疏化、混合精度、低比特量化
  - 多设备并行、通信与计算重叠、流水线优化
- **大模型编译**：
  - Transformer/Attention 结构、MHA/GQA/MLA、KV Cache
  - Prefill/Decode 分离、Continuous Batching、Paged Attention
  - Tensor Parallel、Pipeline Parallel、Expert Parallel、序列并行
  - FP8/INT4/INT8 量化、FlashAttention、Megakernel、通信隐藏
  - 推理引擎/编译器协作：vLLM、TensorRT-LLM、SGLang、Triton、FlashAttention

精通不是“多学几个名词”，而是能够在复杂、模糊、跨层的真实工程问题中定位根因并交付可上线方案。

#### 怎么学习、按照什么顺序学习

1. 在高级/专业方向中选择一个主攻方向（前端、中端、后端、运行时、大模型编译）。
2. 深入阅读一个主流项目源码，跟踪一条完整链路：入口 → IR/图 → Pass → kernel/代码 → 运行时。
3. 主导一个跨层优化项目：从问题定义、基线、方案、实现到上线验证完整负责。
4. 研究大模型推理与训练的编译/运行问题，阅读代表性论文和开源实现。
5. 总结方法论，形成内部文档、规范或分享，指导其他工程师。

#### 官方学习资料及教程链接

- [LLVM 官方文档](https://llvm.org/docs/)
- [MLIR 官方文档](https://mlir.llvm.org/docs/)
- [Triton 官方文档](https://triton-lang.org/main/index.html)
- [Triton Tutorials](https://triton-lang.org/main/getting-started/tutorials/index.html)
- [CUDA C++ Programming Guide](https://docs.nvidia.com/cuda/cuda-c-programming-guide/)
- [vLLM 文档](https://docs.vllm.ai/)
- [TensorRT-LLM 文档](https://nvidia.github.io/TensorRT-LLM/)
- [SGLang 文档](https://docs.sglang.ai/)
- [FlashAttention GitHub](https://github.com/Dao-AILab/flash-attention)
- [Megatron-LM GitHub](https://github.com/NVIDIA/Megatron-LM)
- [TVM 文档](https://tvm.apache.org/docs/)
- [IREE 文档](https://iree.dev/)
- [OpenXLA 文档](https://openxla.org/xla)
- [StableHLO 文档](https://openxla.org/stablehlo)
- [MLIR Testing Guide](https://mlir.llvm.org/docs/TestingGuide/)

#### 动手实践任务

1. 主导一个端到端大模型推理/编译优化项目，例如：
   - 优化一个 Transformer block 的图编译与 kernel 执行
   - 实现或接入一种注意力 kernel/量化/融合策略
   - 优化 KV Cache、batching 或并行切分策略
2. 设计一个可扩展的 dialect/Pass/后端扩展方案，包含接口设计、测试方案和演进计划。
3. 复现一个论文或开源项目中的关键优化，并对比原实现分析差异。
4. 主导一次复杂问题排查：误编译、数值漂移、性能回退、OOM、卡死或分布式通信瓶颈。
5. 输出设计文档/RFC/技术分享，完成代码评审和知识传递。

#### 掌握程度及验收标准

**精通阶段以独立解决企业实际工程问题为最终衡量标准。** 建议以下列证据验收：

- [ ] 能独立负责一个跨层项目（模型/图 → IR/Pass → kernel/后端 → 运行时/部署）并交付可上线结果。
- [ ] 能针对真实问题给出可复现的性能/精度数据、根因分析和权衡方案，并推动方案落地。
- [ ] 能在未知问题中定位根因：误编译、优化失效、数值漂移、内存溢出、性能回退、并发/通信瓶颈。
- [ ] 能设计并评审编译器架构、dialect/Pass 体系或后端扩展方案，考虑扩展性、兼容性和维护成本。
- [ ] 能指导初级/中级工程师，输出规范、文档、评审意见和技术分享。
- [ ] 在真实模型或真实硬件上取得可量化收益，并建立回归验证与长期监控。

#### 企业实际工作中的应用

- 担任编译器/推理引擎方向的技术负责人或架构师。
- 主导新一代 AI 编译器、图优化系统或硬件后端的设计与落地。
- 负责大模型训练/推理性能优化、量化和分布式编译。
- 主导跨团队技术攻关，例如模型团队、框架团队、硬件团队和运行时团队的协同。
- 制定技术路线、工程规范、人才培养和代码质量标准。

---

## 4. 首轮 24 周执行计划（每周约 10 小时）

| 周次 | 阶段 | 学习主题 | 本周实践与交付（约 10 小时） |
|---|---|---|---|
| 第 1 周 | 入门 | C++ 基础与现代特性、CMake | 搭建 CMake 项目，写 RAII/智能指针/模板小练习 |
| 第 2 周 | 入门 | Python、NumPy、编译链接与 ABI | 用 NumPy 实现常见张量算子，写对照脚本 |
| 第 3 周 | 入门 | 体系结构：缓存、流水线、内存层次 | 分析不同矩阵规模的缓存/带宽影响，写笔记 |
| 第 4 周 | 入门 | 张量计算、layout、Roofline 基础 | C++ 实现 Tensor + matmul/relu，完成入门验收 |
| 第 5 周 | 基础 | 编译原理与手写前端 | 实现 lexer/parser/AST，输出三地址 IR |
| 第 6 周 | 基础 | LLVM IR、CFG、verify 工具 | 手写并验证 LLVM IR，绘制 CFG |
| 第 7 周 | 基础 | SSA、φ 节点、支配树 | 构造 SSA 示例，实现常量折叠/CSE/DCE |
| 第 8 周 | 基础 | PassManager 与经典优化 | 完成简化 mem2reg/GVN 或分析已有 Pass，写测试 |
| 第 9 周 | 进阶 | PyTorch 基础、自动求导、nn.Module | 编写小型模型并建立 eager 基线 |
| 第 10 周 | 进阶 | TorchDynamo 与 torch.export | 导出 FX/export 图，检查 shape/dtype/算子 |
| 第 11 周 | 进阶 | TorchInductor 与自定义算子 | 定位 graph break，注册 custom op，查看生成代码 |
| 第 12 周 | 进阶 | 量化/分解与阶段复盘 | 量化一个小模型，输出精度/延迟对比报告 |
| 第 13 周 | 高级 | LLVM 后端流程与 New PM 复习 | 梳理 IR→ISel→RA→MC 流程，写代码生成笔记 |
| 第 14 周 | 高级 | MLIR 基础、ODS 与 Toy Tutorial | 定义自定义 Op + Verifier，跑通 mlir-opt 测试 |
| 第 15 周 | 高级 | MLIR Pattern、Lowering、tensor/linalg/memref | 实现高层 Op → linalg/tensor → memref 的 lowering |
| 第 16 周 | 高级 | Bufferization、优化 Pass 与 IR 调试 | 完成 AI 算子 lowering/优化项目，补 FileCheck 测试 |
| 第 17 周 | 专业 | GPU 体系结构与 CUDA 基础 | 编写并运行简单 CUDA kernel，理解线程映射 |
| 第 18 周 | 专业 | Triton 编程模型与常见算子 | 实现 matmul/softmax/layernorm，验证正确性 |
| 第 19 周 | 专业 | Profiling、Roofline、Tensor Core | 用 Nsight/PyTorch Profiler 分析并调优 kernel |
| 第 20 周 | 专业 | NPU 架构与编译映射 | 输出 GPU/NPU 映射与性能分析报告 |
| 第 21 周 | 实战 | 项目选型、基线、指标与精度阈值 | 写项目计划：目标、基线、验收指标、风险 |
| 第 22 周 | 实战 | 端到端实现与自动化测试 | 实现编译/优化链路，补充单元与 IR 测试 |
| 第 23 周 | 实战 | 性能/精度回归与问题定位 | 跑基准、定位回归、修复并记录数据 |
| 第 24 周 | 实战 | 代码评审、文档、CI 与总结 | 输出最终报告、复现脚本、复盘与后续计划 |

> 时间安排可按实际情况微调，但建议保持“每 4 周一个阶段、每阶段都有可验收产出”的节奏。精通阶段在完成 24 周后持续进行。

---

## 5. 五个专业发展方向

完成基础、进阶和高级阶段后，可根据兴趣和岗位选择主攻方向。五个方向不是割裂的，实际工作中经常需要跨方向协作。

| 方向 | 核心问题 | 关键能力 | 主要工作内容 | 重点衔接阶段 |
|---|---|---|---|---|
| 编译器前端 | 如何把模型/语言准确变成 IR | Python/PyTorch、AST/图捕获、shape/dtype 推导、算子语义、动态 shape | 图导出、算子规范化、custom op、前端 IR 生成、图合法化 | 进阶、高级 |
| 中端优化 | 如何让 IR 更少计算、更少访存、更适合硬件 | SSA、Pass、Pattern Rewrite、tensor/linalg、融合、布局、量化、内存规划 | 图优化、常量折叠、CSE/DCE、融合、布局变换、量化传播、bufferization | 基础、高级、精通 |
| 硬件后端 | 如何把 IR 高效映射到 CPU/GPU/NPU | LLVM/MLIR 后端、指令选择、寄存器分配、调度、GPU/NPU 架构、tiling | 代码生成、指令选择、kernel 调度、Tensor Core/SRAM/DMA 映射、后端调优 | 高级、专业 |
| 推理运行时 | 如何高效执行编译产物并服务业务 | 图执行器、内存池、调度、KV Cache、批处理、JIT/AOT、部署 | 执行引擎、算子分发、内存管理、动态 shape、多设备/分布式执行、服务化 | 进阶、专业、精通 |
| 大模型编译 | 如何针对 Transformer/LLM 做端到端编译优化 | Attention、KV Cache、并行策略、低比特量化、通信计算重叠、推理引擎 | 大模型图优化、FlashAttention、Prefill/Decode 优化、量化、并行切分、推理加速 | 专业、实战、精通 |

### 5.1 编译器前端方向

- **核心职责**：把 PyTorch/ONNX/语言前端转换成规范、可验证、可优化的 IR。
- **关键能力**：AST、IR 生成、shape/dtype 推导、动态 shape、算子分解、图捕获、错误诊断。
- **推荐路径**：先完成基础与进阶阶段，再深入学习 MLIR 前端方言、TorchDynamo/torch.export、StableHLO/TOSA/ONNX。
- **验收示例**：能独立接入一个新模型或新算子，解决 graph break、导出失败、shape 推导错误和算子语义不一致问题。

### 5.2 中端优化方向

- **核心职责**：在高层/中层 IR 上做图优化和循环优化，减少计算量与访存量。
- **关键能力**：SSA、数据流分析、Pattern Rewrite、常量折叠、CSE/DCE、内联、算子融合、布局、量化、内存规划。
- **推荐路径**：基础阶段打牢 IR/Pass，高级阶段深入 MLIR `tensor`/`linalg`/`memref` 与优化 Pass，实战阶段做端到端性能验证。
- **验收示例**：能设计并实现一个可复用的优化 Pass，给出正确性测试和真实模型上的性能提升。

### 5.3 硬件后端方向

- **核心职责**：把 IR 映射到 CPU/GPU/NPU 的指令和存储层次，生成高效代码。
- **关键能力**：LLVM/MLIR 后端、指令选择、寄存器分配、指令调度、Triton/CUDA、GPU 线程映射、Tensor Core、NPU SRAM/DMA。
- **推荐路径**：高级阶段学习 LLVM/MLIR codegen，专业阶段做 Triton/GPU/NPU 实践，精通阶段研究异构编译和代码生成架构。
- **验收示例**：能针对一个计算密集型算子分析瓶颈，完成 tiling/向量化/访存优化，并用硬件指标证明收益。

### 5.4 推理运行时方向

- **核心职责**：把编译产物稳定、高效地运行在目标设备上，并提供调度、内存和服务能力。
- **关键能力**：图执行器、算子分发、内存池、动态 shape、KV Cache、batching、JIT/AOT、多设备通信、性能监控。
- **推荐路径**：进阶阶段理解 PyTorch 导出与编译链路，专业阶段学习 GPU/NPU 与性能分析，实战阶段做端到端部署与回归。
- **验收示例**：能独立完成一个模型从编译产物到线上服务的部署链路，解决内存、调度、并发和延迟问题。

### 5.5 大模型编译方向

- **核心职责**：面向 Transformer/LLM 做图优化、算子融合、注意力优化、量化和分布式并行编译。
- **关键能力**：Transformer/Attention 结构、KV Cache、FlashAttention、Triton、FP8/INT4/INT8 量化、张量/流水线/专家并行、通信重叠、vLLM/TensorRT-LLM/SGLang 等推理系统。
- **推荐路径**：先具备高级与专业阶段能力，再深入大模型推理引擎源码和论文，实战阶段完成 LLM 推理性能优化项目。
- **验收示例**：能在真实 LLM 场景中定位 TTFT/TPOT/吞吐瓶颈，独立完成优化并给出精度、性能和资源占用数据。

---

## 6. 考核与验收总原则

每个阶段的学习成果必须同时满足以下四类证据：

1. **知识理解**：能用清晰的语言解释核心原理、设计取舍和典型问题。
2. **代码实现**：有可运行的代码、单元测试/IR 测试，能够复现实验结果。
3. **数据验证**：有精度对比、性能数据或 profiling 证据，而不是只凭感觉判断。
4. **工程交付**：有设计说明、复现脚本、测试回归、代码评审和复盘记录。

阶段通过标准：

- 入门到实战阶段：完成该阶段全部必做实践任务，通过验收清单，并提交阶段总结。
- 精通阶段：**以独立解决企业实际工程问题为最终衡量标准**，需要能提供真实项目中的问题定义、根因分析、方案设计、实现代码、性能/精度数据、评审记录和落地效果。

---

## 7. 附：与当前学习仓库的对应关系

| 本仓库项目 | 对应阶段 | 能力衔接 |
|---|---|---|
| `01-mini-compiler` | 入门、基础 | C++ 工程、词法/语法/AST、字节码/VM/x64、类型系统与测试 |
| `02-llvm-pass` | 基础、高级 | LLVM IR、Pass 设计、mem2reg、内联、GVN、SCCP、循环优化 |
| `03-llvm-newpm` | 基础、高级 | LLVM New Pass Manager、分析/变换 Pass、优化流水线 |
| `04-asm-insight` | 基础、专业辅助 | 汇编、ABI、反汇编与指令语义理解 |
| `05-mlir` | 高级 | MLIR dialect/ODS、Verifier、Pass、渐进式 Lowering、tensor/linalg/memref、量化 |
| `notes/ai-roadmap` | 全阶段 | 38 个主题练习卡片，可作为各阶段动手任务的补充 |

建议将本文件作为长期路线基线：每完成一个阶段，就在对应验收项后补充日期、产出链接和复盘结论；学习过程中遇到的新主题，优先归入对应阶段或专业方向，而不是无限扩张路线。
