# P2 New Pass Manager 实现说明

本文记录 `03-llvm-newpm` 已实现的优化器结构与关键实现细节：将 `02-llvm-pass` 中基于文本 IR 的自研优化器 `mini_opt` 迁移为真正的 LLVM 24 New Pass Manager Pass。

## 1. 目标与定位

`02-llvm-pass` 的 `mini_opt` 自己解析 LLVM IR 文本、维护 CFG / 支配树 / 别名判断，适合理解算法本身，但离真实 LLVM 工程开发还有距离。

`03-llvm-newpm` 直接链接本地 `../llvm-build` 中的 LLVM 24 静态库，做到：

- 直接操作 `llvm::Module` / `llvm::Function` / `llvm::BasicBlock` / `llvm::Instruction`
- 使用 LLVM 的分析结果：`DominatorTree`、`LoopInfo`、`AAResults`、`PostDominatorTree` 等
- 自定义 Pass 继承 `llvm::RequiredPassInfoMixin<...>`，实现 `run(...)` 并返回 `PreservedAnalyses`
- 通过 `PassBuilder::registerPipelineParsingCallback` 注册 Pass 名称
- 使用 `PassBuilder` 解析文本 pipeline，并与 LLVM 内置 Pass 混用
- 使用 `parseIRFile` / `verifyModule` / `Module::print` 完成 IR 读写与验证

## 2. 构建与依赖

`CMakeLists.txt` 默认查找 `../llvm-build/lib/cmake/llvm` 的 `LLVMConfig.cmake`，也可通过 `-DLLVM_BUILD_DIR=...` 指定其他本地 LLVM 构建目录。

链接的 LLVM 组件：

```text
core, support, irreader, asmparser, bitwriter,
analysis, transformutils, passes
```

项目 target：

| target | 类型 | 说明 |
|---|---|---|
| `mini_newpm_passes` | STATIC | 12 个自定义 Pass + `pipeline.cpp` |
| `mini-newpm` | EXECUTABLE | 独立 IR 优化驱动 `src/newpm_main.cpp` |
| `newpm_tests` | EXECUTABLE | 单元测试 `tests/newpm_test.cpp` |
| `mini_newpm_cli` | CTest | 用 `examples/demo.ll` 跑默认 pipeline |
| `mini_newpm_vectorize_cli` | CTest | 用 `examples/vectorize.ll` 跑 `mini-loop-vectorize` |

注意：项目链接 `../llvm-build` 的 Release 静态库，因此默认构建 `Release`；Debug 可能触发 MSVC 运行库不匹配。

## 3. 整体执行流程

```text
mini-newpm <input.ll> [-o out.ll] [--passes=<pipeline>] [--stats]
  │
  ├─ parseIRFile(input.ll) → llvm::Module
  ├─ mini::runMiniPipeline(M, Pipeline, &Stats)
  │    ├─ PassBuilder PB(M.getContext())
  │    ├─ registerPipelineParsingCallback(...)
  │    ├─ registerModuleAnalyses / CGSCC / Function / Loop
  │    ├─ crossRegisterProxies(...)
  │    ├─ PB.parsePassPipeline(MPM, Pipeline)
  │    └─ MPM.run(M, MAM)
  ├─ verifyModule(*M)
  └─ Module::print(stdout 或 out.ll)
```

驱动实现在 `src/newpm_main.cpp`。

### 3.1 CLI 参数

```text
<input.ll> [-o out.ll] [--passes=<pipeline>] [--stats]
```

- `-o <path>`：把优化后的 IR 输出到文件；省略时输出到 stdout。
- `--passes=<pipeline>` / `--passes <pipeline>`：自定义 pipeline。
- `--stats`：在 stderr 输出各 Pass 的优化统计。
- `-h` / `--help`：打印帮助。

默认 pipeline：

```text
mini-global-to-ssa,
function(mini-mem2reg),
mini-inline,
function(
  mini-sccp,
  mini-gvn,
  mini-licm,
  mini-lsr,
  mini-fold,
  mini-dce,
  mini-adce,
  mini-unroll,
  mini-loop-vectorize
)
```

### 3.2 优化统计

`PassStats` 定义在 `include/mini_passes.h`，`--stats` 输出：

```text
gvn, licm, folded, dce,
sccp, sccpBranches,
adce, adceBranches,
vecLoops, vecInsts,
mem2reg, mem2regPhis,
inlined, lsr, unrollLoops, unrollIters, globals
```

## 4. New Pass Manager 接入

核心在 `src/pipeline.cpp`。

### 4.1 注册 Pass 解析回调

FunctionPass 注册到 `FunctionPassManager` 回调：

```cpp
PB.registerPipelineParsingCallback(
    [Stats](StringRef Name, FunctionPassManager &FPM,
            ArrayRef<PassBuilder::PipelineElement>) {
      if (Name == "mini-gvn") {
        FPM.addPass(MiniGVNPass(Stats));
        return true;
      }
      ...
      return false;
    });
```

ModulePass（`mini-inline`、`mini-global-to-ssa`）注册到 `ModulePassManager` 回调：

```cpp
PB.registerPipelineParsingCallback(
    [Stats](StringRef Name, ModulePassManager &MPM,
            ArrayRef<PassBuilder::PipelineElement>) {
      if (Name == "mini-inline") {
        MPM.addPass(MiniInlinePass(Stats));
        return true;
      }
      if (Name == "mini-global-to-ssa") {
        MPM.addPass(MiniGlobalToSSAPass(Stats));
        return true;
      }
      return false;
    });
```

### 4.2 注册分析管理器

```cpp
LoopAnalysisManager LAM;
FunctionAnalysisManager FAM;
CGSCCAnalysisManager CGAM;
ModuleAnalysisManager MAM;

PB.registerModuleAnalyses(MAM);
PB.registerCGSCCAnalyses(CGAM);
PB.registerFunctionAnalyses(FAM);
PB.registerLoopAnalyses(LAM);
PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
```

Pass 的 `run()` 中才能正常通过 `AM.getResult<...>()` 获取 `DominatorTree`、`LoopInfo`、`AAResults` 等分析结果。

### 4.3 解析并运行 pipeline

```cpp
ModulePassManager MPM;
if (Error E = PB.parsePassPipeline(MPM, Pipeline)) return E;
MPM.run(M, MAM);
```

因为使用的是标准 `PassBuilder`，pipeline 中可以混用 LLVM 内置 Pass，例如：

```text
function(instcombine,mini-gvn,mini-dce)
function(loop-simplify,mini-gvn,mini-licm,mini-fold,mini-dce)
```

## 5. 十二个 Pass 的实现要点

### 5.1 `mini-global-to-ssa`（ModulePass）

文件：`src/mini_global_to_ssa.cpp`

- 识别“行为类似 `main` 局部变量”的全局变量：
  - 标量整数/浮点/指针
  - 有初始化器
  - 所有使用都在 `main`
  - 使用方式仅为直接简单的 `load/store`，未取地址、未跨函数共享
- 在 `main` 入口创建 `alloca` 并用全局初始值初始化，保证未显式 store 前的 load 语义
- 替换所有 `load/store` 指针后，复用 `promoteAllocasInFunction` 提升为 SSA
- 跨函数共享全局和外部全局声明保守跳过

### 5.2 `mini-mem2reg`（FunctionPass）

文件：`src/mini_mem2reg.cpp`（工具在 `src/mem2reg_utils.h`）

- 先做轻量 SROA：
  - 元素数 ≤16 的数组/结构体 `alloca`
  - 只通过常量下标 GEP 访问字段
  - 字段为标量/指针，且 GEP 只被简单 load/store 使用
  - 拆成按字段的标量 `alloca`
- 可提升条件：
  - entry 块中的静态标量/指针 `alloca`
  - 所有使用都是同块内直接 `load/store`
  - 简单、非 volatile/atomic、未取地址/未逃逸
  - 所有使用块可达
- 算法：
  - 计算支配边界 `DF(X)`
  - 按标准迭代工作集在 `DF` 处插入 `phi`
  - 沿支配树 DFS 维护值栈完成重命名：load 替换栈顶值，store 压栈，后继 phi 补入边，空栈用 undef
  - 删除原 load/store 与 `alloca`

### 5.3 `mini-inline`（ModulePass）

文件：`src/mini_inline.cpp`

- 内联非递归、非 varargs、直接 `CallInst`
- callee 允许：
  - 静态 `alloca`（克隆到调用者入口块）
  - `switch`
  - 直接非 varargs 的 `CallInst`
- 不处理动态 `alloca`、异常、间接调用、内建函数
- 函数指令数上限 64；多轮迭代展开调用链（上限 8 轮 / 128 次）
- 支持标量/指针参数与返回值、多基本块、多 `return`
- 按前序（支配者在先）克隆块与指令，`return` 改成跳到 continuation 块并用 `RetPhi` 合并返回值
- 拆分原调用块：call 之后的指令移入 `cont` 块，原块改为跳到克隆入口
- 跳过递归/互递归调用；内联后删除无使用者的 internal/private 函数

### 5.4 `mini-gvn`（FunctionPass）

文件：`src/mini_gvn.cpp`

- 表达式键：`opcode + 谓词 + 标志 + 结果类型 + 操作数`
- 交换律运算（`add/mul/fadd/fmul/and/or/xor`）对操作数排序
- `icmp/fcmp` 规范化：`x > y` 与 `y < x`、`x == y` 与 `y == x` 归为同一键
- 将 `FastMathFlags`、`exact`、GEP `inbounds` 纳入键，避免合并语义不同的指令
- 沿支配树 DFS 维护作用域哈希表，离开子树回滚，保证代表值支配使用点

### 5.5 `mini-licm`（FunctionPass）

文件：`src/mini_licm.cpp`

- 反序遍历循环嵌套：先内层再外层，支持嵌套不变量逐层外提
- header 没有合法 preheader 时用 `InsertPreheaderForLoop` 插入专用前导块
- 纯运算需通过 `isSafeToSpeculativelyExecute`（保守处理可能推测出 UB 的运算）
- load 外提：
  - 指针循环不变
  - `getUnderlyingObject` 追溯到 `alloca` / `global`（支持数组/结构体 GEP 到固定元素的 load）
  - `isSafeToSpeculativelyExecute` 证明可安全推测执行
  - 循环内所有可能写内存的指令用 `AAResults::getModRefInfo` 检查，无 Mod 才外提

### 5.6 `mini-lsr`（FunctionPass）

文件：`src/mini_lsr.cpp`

- 识别基本归纳变量 `phi`：preheader 入值 + latch 入值 `add/sub phi, const`
- 寻找 `mul phi, K` 或 `shl phi, C`（K = 1<<C）
- 在 preheader 计算 `init * K`
- 在 header 插入派生 `phi lsr.<iv>`
- 在 latch 插入增量 `add lsr, K*step`
- 替换原乘法/shift；要求候选使用者被 header 支配

### 5.7 `mini-unroll`（FunctionPass）

文件：`src/mini_unroll.cpp`

- 只接受单块计数循环：
  - 单个整数归纳变量
  - 步长 +1
  - 条件 `icmp slt/sle i.next, const`
  - init/bound 均为常量
  - trip count `T = max(1, limit-init) <= 16`
- 按迭代顺序克隆整个循环体 `T` 份到新块：
  - 归纳变量与 `i.next` 替换为每轮常量
  - 原指令按 SSA 映射
  - 原循环终结替换为跳到 exit
  - 重定向所有外部前驱
- 保留原 do-while“至少执行一次”语义；超过阈值或非常量边界保守跳过

### 5.8 `mini-fold`（FunctionPass）

文件：`src/mini_fold.cpp`

- 只处理白名单中的纯计算指令
- 调用 `ConstantFoldInstruction`
- 折叠结果类型一致且非 `undef/poison` 时替换并删除原指令
- 同一块内顺序扫描，可连续折叠依赖链

### 5.9 `mini-dce`（FunctionPass）

文件：`src/mini_dce.cpp`

- 初态把所有指令放入工作集
- 每次弹出检查 `isInstructionTriviallyDead`
- 删除后把其操作数定义指令重新入队，直到不动点
- `store`、有副作用 `call` 保留

### 5.10 `mini-sccp`（FunctionPass）

文件：`src/mini_sccp.cpp`

- 格值：`Top`（未定，乐观初始值）、`Const`、`Bottom`（非常量）
- `meet(Top,x)=x`，`meet(Const a,Const b)=a==b?a:Bottom`，`Bottom` 吸收
- 简单 `load` 自 `constant` 全局变量时直接取初始值作为常量
- 维护可行边集合与两个工作集：SSA 指令值变化后把用户入队；块变为可行后把块内指令入队
- `phi` 只汇合当前可行前驱的入边
- `select` 条件为常量时取选中支；条件为 `Bottom` 时若两支相同仍可推出常量
- 终结指令：条件为常量时只扩散被选中的边；`Bottom` 时扩散两条边；`Top` 时等待条件确定
- 重写：
  - 常量值替换所有使用
  - `ConstantFoldTerminator` 折叠常量条件分支/switch
  - 删除死纯指令
  - `EliminateUnreachableBlocks` 清理不可达块

### 5.11 `mini-adce`（FunctionPass）

文件：`src/mini_adce.cpp`

- 根指令：
  - `mayHaveSideEffects`
  - `isEHPad`
  - 除 `br/switch` 外的终结指令（`ret/resume/unreachable` 等）
- 反向活跃传播：活跃指令的操作数标活；活跃 `phi` 的所有前驱块标记为 CF-Live
- 控制依赖：用 `PostDominatorTree` + `ReverseIDFCalculator` 求反向迭代支配边界，把控制活跃块的无用分支条件/终结指令标活
- 死分支改写：对未被标活的 `CondBrInst`/`SwitchInst`，选离退出最近的可行后继改写为无条件分支并修正后继 phi，然后 `EliminateUnreachableBlocks`
- 删除所有不活跃非终结指令时先统一 `dropAllReferences` 再统一删除，可整体清除互相引用的死 phi 环
- 默认保留循环回边（对齐 LLVM `adce-remove-loops=false`），并保留无法到达退出的无限循环终结指令

### 5.12 `mini-loop-vectorize`（FunctionPass）

文件：`src/mini_loop_vectorize.cpp`

- 循环形状：
  - 只接受单块自然循环（header == latch）
  - 单个归纳变量 `phi`：`[init, preheader], [i.next, header]`
  - `i.next = add i, 1`
  - 条件等价于 `icmp slt/sle i.next, bound`（支持取反/交换操作数）
  - 缺少合法 preheader 时用 `InsertPreheaderForLoop` 补
- 访存分析：
  - 指针来自 GEP，`base` 循环不变，下标仿射为 `i + offset`
  - 支持 `[N x T]` 数组首维常量 0 + 末维 `i + c`
  - 地址计算链只允许用于寻址
  - 只允许纯运算、`icmp/fcmp`、`select`、`cast`、简单 `load/store`
  - 拒绝 call/volatile/其他 phi
- 1 维依赖距离：
  - 同基址访存距离 `d = |offA - offB|`
  - `0 < d < W`：同一向量组内跨迭代依赖（RAW/WAR/WAW）→ 拒绝
  - `d == 0`：同迭代内依赖，按原指令顺序发射向量访存即安全
  - `d >= W`：冲突迭代落在不同向量组，按组顺序执行安全
  - 不同基址：用 `AAResults::alias` 检查，非 `NoAlias` 即拒绝
- 变换：
  - 在 `preheader` 后构造 `vec.pre`、`vec.loop`、`rem.loop`、`rem.body`
  - trip count `T = max(1, (bound [或 bound+1]) - init)`，精确保持原单块 do-while 循环“至少执行一次”的语义
  - `vec.loop`：`<4 x T>` 向量 load / 逐元素向量运算 / 向量 store，每次 `vec.i += 4`，用 `(vec.i - init) + 4 <= T` 判断继续
  - `rem.loop/rem.body`：标量余数循环，处理 `T % 4` 尾部以及 `T < 4` 的情况
  - 统计：`vecLoops`（向量化循环数）、`vecInsts`（被向量化的标量语句数）

## 6. 与 `02-llvm-pass` 的迁移对照

| `mini_opt`（文本 IR） | `03-llvm-newpm`（LLVM New PM） | 关键 LLVM API |
|---|---|---|
| 自建 `Func/Block/Inst` 解析与打印 | 直接操作 `llvm::Module/Function/BasicBlock/Instruction` | `parseIRFile`、`Module::print`、`verifyModule` |
| `computeDom` 迭代数据流求支配集 | 直接请求缓存的分析结果 | `DominatorTreeAnalysis` |
| `analyzeLoop` 回边 + 支配判断收集自然循环 | 使用标准循环信息与外提前导块 | `LoopAnalysis`、`InsertPreheaderForLoop` |
| `mayAliasPointers` 手工别名规则 | 复用 LLVM 别名分析管线 | `AAManager`、`AAResults::getModRefInfo` |
| 支配树作用域哈希 GVN | 在键中加入 `FastMathFlags` / `exact` / `inbounds` | `FPMathOperator::getFastMathFlags`、`PossiblyExactOperator` |
| 手写常量求值 | 调用 LLVM 常量折叠工具 | `ConstantFoldInstruction` |
| 手写使用计数 + 副作用白名单 | 调用 LLVM 平凡死指令判定 + 工作集传播 | `isInstructionTriviallyDead`、`WeakTrackingVH` |
| 纯运算 / load 外提 | 相同策略，分析更完整 | `isSafeToSpeculativelyExecute` |
| 条件常量传播 / 死分支剪枝 | SCCP 格 + 可行边 + 死分支清理 | `ConstantFoldInstOperands`、`ConstantFoldTerminator`、`EliminateUnreachableBlocks` |
| 能删死循环 / phi 环的 DCE | ADCE 反向活跃 + 后支配树控制依赖 | `PostDominatorTreeAnalysis`、`ReverseIDFCalculator` |
| 跨迭代循环向量化 | 仿射下标访存分析 + 1 维依赖距离向量 | `LoopInfo`、`AAResults`、`IRBuilder`、`VectorType` |
| alloca → SSA / 内联 / LSR / 完全展开 | 支配边界 + 支配树重命名；叶子函数多返回 phi；派生归纳变量；常数小循环直线化 | `DominatorTree`、`PHINode`、`IRBuilder`、`LoopInfo` |
| 自定义 `optimizeLlvmIr` 管线 | `PassBuilder` 文本 pipeline 解析与 `ModulePassManager::run` | `llvm/Passes/PassBuilder.h` |

## 7. 测试与验证

- 单测：`newpm_tests` 48 组全部通过
- CTest：`newpm_tests`、`mini_newpm_cli`、`mini_newpm_vectorize_cli` 3/3 通过
- `examples/vectorize.ll`：
  - `c[i] = a[i] + b[i]` 被向量化（`vecLoops=1, vecInsts=4`，IR 出现 `<4 x double>` 向量 load/fadd/store 与标量余数循环）
  - n=10（向量 + 余数）与 n=3（纯余数）两条路径优化前后输出均为 `110.0, 33.0`
- `scripts/compare-newpm.cmd`：
  - 用 `02-llvm-pass` 的 `mini_llvm` 生成 8 个未优化 IR
  - 经过 `mini-newpm` 默认 pipeline 优化
  - 用 `clang` 编译运行
  - 8 个示例输出全部与原始一致

真实示例结果摘要：

| 示例 | IR 行数 | 输出一致 | 统计（节选） |
|---|---|---|---|
| `basic` | 24 → 16 | 是 `7, true` | `globals=2, mem2reg=2, sccp=4` |
| `loop` | 63 → 52 | 是 `30, true, 1` | `globals=3, mem2reg=3, mem2regPhis=3` |
| `functions` | 72 → 70 | 是 `5.5, 55, 720` | `mem2reg=5, mem2regPhis=2, inlined=2, sccp=1` |
| `opt_demo` | 75 → 55 | 是 `77, 5050, 33` | `globals=4, mem2reg=6, inlined=3, sccp=9, sccpBranches=1` |
| `nested` | 47 → 37 | 是 `20400` | `globals=2, mem2reg=3, mem2regPhis=5, dce=1` |
| `gvn` | 50 → 37 | 是 `9900` | `globals=2, mem2reg=3, mem2regPhis=4, gvn=1, dce=1` |
| `licm` | 60 → 40 | 是 `111100` | `mem2reg=5, mem2regPhis=3, licm=2, dce=1` |
| `integrated` | 91 → 65 | 是 `114014` | `mem2reg=7, mem2regPhis=4, inlined=1, gvn=2, licm=3, sccp=1, dce=2` |

## 8. LLVM 24 API 踩坑记录

- `PassInfoMixin` 在 LLVM 24 已移入 `llvm::detail`；自定义 Pass 应继承 `llvm::RequiredPassInfoMixin<T>` 或 `llvm::OptionalPassInfoMixin<T>`
- `PassBuilder` 没有默认构造函数，需要传入 `LLVMContext&`：`PassBuilder PB(M.getContext());`
- `FastMathFlags` 不公开位值 getter，需要按 `allowReassoc()/noNaNs()/...` 还原成表达式键的一部分
- `LoopInfo::getLoopsInPreorder()` 返回 `SmallVector<Loop*, 4>`
- LLVM 24 把 `BranchInst` 拆成 `UncondBrInst` 与 `CondBrInst`，分支相关代码需要按这两个类处理
- SCCP 分析阶段尚未改写 IR，不能直接使用 `ConstantFoldInstruction`（要求操作数本身就是 `Constant`）；应使用 `ConstantFoldInstOperands(I, ConstOps, DL)` 传入格中的常量操作数
- Windows 静态构建下（`LLVM_ENABLE_PLUGINS` 默认关闭）`opt.exe -load-pass-plugin` 不可用，因此采用链接 LLVM 静态库的独立驱动 `mini-newpm`；它同样通过 `PassBuilder` / New Pass Manager 的管线机制运行 Pass

## 9. 目录与文件说明

```text
03-llvm-newpm/
├─ CMakeLists.txt
├─ build.ps1 / build.cmd
├─ include/mini_passes.h        # 12 个 Pass 与 runMiniPipeline 声明、PassStats
├─ src/
│  ├─ pass_utils.h              # 纯计算 opcode 白名单、交换律判断
│  ├─ mem2reg_utils.h           # 可复用的 alloca → SSA 提升实现
│  ├─ mini_global_to_ssa.cpp
│  ├─ mini_mem2reg.cpp
│  ├─ mini_inline.cpp
│  ├─ mini_gvn.cpp
│  ├─ mini_licm.cpp
│  ├─ mini_lsr.cpp
│  ├─ mini_fold.cpp
│  ├─ mini_dce.cpp
│  ├─ mini_sccp.cpp
│  ├─ mini_adce.cpp
│  ├─ mini_unroll.cpp
│  ├─ mini_loop_vectorize.cpp
│  ├─ pipeline.cpp              # PassBuilder 注册 + 分析管理器 + pipeline 解析
│  └─ newpm_main.cpp            # CLI 驱动：读 IR、跑 pipeline、verify、打印
├─ tests/
│  ├─ test_main.cpp
│  └─ newpm_test.cpp            # 48 组测试
├─ examples/
│  ├─ demo.ll
│  └─ vectorize.ll
├─ scripts/
│  ├─ compare-newpm.ps1 / .cmd
│  └─ verify-vectorize.ps1 / .cmd
└─ docs/
   └─ p2-newpm-implementation.md
```

## 10. 当前局限与后续方向

- `mini-global-to-ssa` 只提升 `main` 内独占使用、直接标量/指针 load/store 的全局；跨函数共享全局、取地址/数组全局不提升
- `mini-mem2reg` 只提升 entry 块中的静态标量/指针 `alloca`；数组/结构体 alloca 仅支持元素数 ≤16、常量下标 GEP、标量字段的轻量标量化
- `mini-inline` 支持静态 `alloca`、`switch` 与直接调用，但不内联含动态 `alloca`/异常/varargs/间接调用/内建函数的 callee；仅用指令数 ≤64 的简单体积上限
- `mini-lsr` 只处理常数步长归纳变量 × 常量（`mul`/`shl`）且要求唯一 latch 与 header 支配使用者
- `mini-unroll` 只完全展开单块、单归纳变量、常数 trip count ≤16 的计数循环
- `mini-licm` 不做循环变量下标的仿射依赖距离分析，也不对可能别名 store 做运行时检查
- `mini-sccp` 只做函数内分析，不对可变全局做 store-to-load 传播
- `mini-adce` 默认保留循环回边与无限循环终结指令
- `mini-loop-vectorize` 只支持单块元素级计数循环、单位步长归纳变量、仿射下标 `i + const`、宽度固定 4，不支持归约向量化、gather/scatter、运行时别名检查与运行时 trip count 检查
- 未打包为 DLL 插件供 `opt -load-pass-plugin` 使用（Windows 静态 LLVM 构建限制）
