# 03-llvm-newpm：把 mini\_opt 迁移到真正的 LLVM New Pass Manager

## 1. 目标

`02-llvm-pass` 的 `mini_opt` 是一个基于文本 IR 的自研优化器：自己解析 LLVM IR 文本、自己维护 CFG / 支配树 / 别名判断。

本项目用**本地 `llvm-project` 源码编译出的 LLVM 24 C++ 库**，把其中的核心 pass 迁移为真正的 LLVM New Pass Manager pass（global-to-ssa / mem2reg / inline / GVN / LICM / LSR / 常量折叠 / DCE、SCCP / ADCE、unroll 与跨迭代循环向量化）：

- 使用 `llvm::IR` / `llvm::Analysis` 的真实数据结构（`Function` / `BasicBlock` / `Instruction` / `DominatorTree` / `LoopInfo` / `AAResults`）
- 继承 `RequiredPassInfoMixin<...>`，实现 `run(Function&, FunctionAnalysisManager&)` 并返回 `PreservedAnalyses`
- 通过 `PassBuilder::registerPipelineParsingCallback` 注册 pass 名，用文本 pipeline（如 `function(mini-gvn,mini-licm)`）解析执行
- 可与 LLVM 内置 pass（如 `instcombine`、`loop-simplify`）混排在同一个 pipeline 中

同时用 `llvm-project` 源码构建了 `opt.exe`（以及 `llvm-as` / `llvm-dis`），用于对照与后续实验。

> 详细实现说明与各 Pass 设计见 [docs/p2-newpm-implementation.md](docs/p2-newpm-implementation.md)。

## 2. 环境与构建

### 2.1 本地 LLVM（已完成一次配置/构建）

- 源码：`../llvm-project`（LLVM 24.0.0git）
- 构建目录：`../llvm-build`（Release，X86，关闭 tests/examples/benchmarks/docs/assertions/zlib/zstd/libxml2）
- 已构建目标：`opt`、`llvm-as`、`llvm-dis`，产物在 `../llvm-build/Release/bin/`
- 配置时 LLVM 强制要求 Python3，本工作区使用嵌入式包 `../tools/python312/python.exe`（通过 `-DPython3_EXECUTABLE=...` 指定）

参考配置命令：

```powershell
cmake -S ..\llvm-project\llvm -B ..\llvm-build -G "Visual Studio 18 2026" `
  -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_PROJECTS= -DLLVM_TARGETS_TO_BUILD=X86 `
  -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF `
  -DLLVM_INCLUDE_DOCS=OFF -DLLVM_BUILD_UTILS=OFF -DLLVM_BUILD_TOOLS=ON `
  -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF `
  -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_OCAMLDOC=OFF `
  -DPython3_EXECUTABLE="d:\TraeCode\compile\tools\python312\python.exe"
cmake --build ..\llvm-build --config Release --target opt llvm-as llvm-dis --parallel 32
```

### 2.2 构建本项目

本项目链接 `../llvm-build` 中的 Release 静态库，因此默认构建 `Release`（Debug 会触发 MSVC 运行库不匹配）：

```powershell
cd d:\TraeCode\compile\03-llvm-newpm
.\build.cmd                 # configure + build + ctest（默认 Release）
```

自定义 LLVM 构建目录：`.\build.cmd -LLVMBuildDir D:\path\to\llvm-build`

## 3. 用法

```powershell
# 默认 pipeline:
# mini-global-to-ssa,function(mini-mem2reg),mini-inline,function(mini-sccp,mini-gvn,mini-licm,mini-lsr,mini-fold,mini-dce,mini-adce,mini-unroll,mini-loop-vectorize)
.\build\Release\mini-newpm.exe examples\demo.ll --stats

# 指定输出与自定义 pipeline
.\build\Release\mini-newpm.exe input.ll -o out.ll --passes="function(loop-simplify,mini-gvn,mini-licm,mini-fold,mini-dce)"

# 单独运行 SCCP / ADCE
.\build\Release\mini-newpm.exe input.ll --passes="function(mini-sccp,mini-adce)" --stats

# 单独运行 global-to-ssa / mem2reg / inline / LSR / unroll / 向量化
.\build\Release\mini-newpm.exe input.ll --passes="mini-global-to-ssa" --stats
.\build\Release\mini-newpm.exe input.ll --passes="function(mini-mem2reg)" --stats
.\build\Release\mini-newpm.exe input.ll --passes="mini-inline,function(mini-fold,mini-dce)" --stats
.\build\Release\mini-newpm.exe input.ll --passes="function(mini-lsr)" --stats
.\build\Release\mini-newpm.exe input.ll --passes="function(mini-unroll)" --stats
.\build\Release\mini-newpm.exe examples\vectorize.ll --passes="function(mini-loop-vectorize)" --stats

# 与 LLVM 内置 pass 混用
.\build\Release\mini-newpm.exe input.ll --passes="function(instcombine,mini-gvn,mini-dce)"

# 在 02 的 8 个 mini 语言示例上跑完整链路（mini_llvm -> mini-newpm -> clang 编译运行比对输出）
.\scripts\compare-newpm.cmd

# 向量化示例前后编译运行对比（clang 编译 + 运行比对输出）
.\scripts\verify-vectorize.cmd
```

CLI 参数：`<input.ll> [-o out.ll] [--passes=<pipeline>] [--stats]`。`--stats` 在 stderr 输出 `gvn/licm/folded/dce/sccp/sccpBranches/adce/adceBranches/vecLoops/vecInsts/mem2reg/mem2regPhis/inlined/lsr/unrollLoops/unrollIters/globals` 计数。

## 4. 代码结构

```text
03-llvm-newpm/
├─ CMakeLists.txt
├─ build.ps1 / build.cmd
├─ include/mini_passes.h        # 12 个 pass 与 runMiniPipeline 声明
├─ src/
│  ├─ pass_utils.h              # 纯计算 opcode 白名单、交换律判断
│  ├─ mem2reg_utils.h           # 可复用的 alloca → SSA 提升实现
│  ├─ mini_global_to_ssa.cpp    # MiniGlobalToSSAPass（main 内标量全局 → SSA）
│  ├─ mini_mem2reg.cpp          # MiniMem2RegPass（alloca → SSA）
│  ├─ mini_inline.cpp           # MiniInlinePass（ModulePass，叶子函数内联）
│  ├─ mini_gvn.cpp              # MiniGVNPass
│  ├─ mini_licm.cpp             # MiniLICMPass
│  ├─ mini_lsr.cpp              # MiniLSRPass
│  ├─ mini_fold.cpp             # MiniConstFoldPass
│  ├─ mini_dce.cpp              # MiniDCEPass
│  ├─ mini_sccp.cpp             # MiniSCCPPass
│  ├─ mini_adce.cpp             # MiniADCEPass
│  ├─ mini_unroll.cpp           # MiniUnrollPass（常数小循环完全展开）
│  ├─ mini_loop_vectorize.cpp   # MiniLoopVectorizePass
│  ├─ pipeline.cpp              # PassBuilder 注册 + 分析管理器 + 解析 pipeline
│  └─ newpm_main.cpp            # 独立驱动（读 IR、跑 pipeline、verify、打印）
├─ tests/
│  ├─ test_main.cpp
│  └─ newpm_test.cpp            # 42 组测试（直接构造 Module + 验证 pass 行为）
├─ examples/demo.ll / vectorize.ll
├─ scripts/compare-newpm.ps1 / .cmd、verify-vectorize.ps1 / .cmd
└─ docs/p2-newpm-implementation.md   # 实现说明与各 Pass 设计
```

### 4.1 与 `mini_opt` 的迁移对照

| `mini_opt`（文本 IR）             | 本项目（LLVM New PM）                                                 | 关键 LLVM API                                                                                                  |
| ----------------------------- | ---------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------ |
| 自建 `Func/Block/Inst` 解析与打印    | 直接操作 `llvm::Module/Function/BasicBlock/Instruction`，IR 读写交给 LLVM | `parseIRFile`、`Module::print`、`verifyModule`                                                                 |
| `computeDom` 迭代数据流求支配集        | 直接请求缓存的分析结果                                                      | `DominatorTreeAnalysis`（`llvm/IR/Dominators.h`）                                                              |
| `analyzeLoop` 回边 + 支配判断收集自然循环 | 使用标准循环信息与外提前导块                                                   | `LoopAnalysis`（`LoopInfo::getLoopsInPreorder`）、`InsertPreheaderForLoop`（`llvm/Transforms/Utils/LoopUtils.h`） |
| `mayAliasPointers` 手工别名规则     | 复用 LLVM 别名分析管线                                                   | `AAManager`（`AAResults::getModRefInfo`）                                                                      |
| `gvnFunction` 支配树作用域哈希 GVN    | 相同算法，键里额外纳入 `FastMathFlags` / `exact` / `inbounds` 等语义标志         | `FPMathOperator::getFastMathFlags`、`PossiblyExactOperator`                                                   |
| `foldFunction` 手写常量求值         | 调用 LLVM 常量折叠工具                                                   | `ConstantFoldInstruction`（`llvm/Analysis/ConstantFolding.h`）                                                 |
| `dceFunction` 手写使用计数 + 副作用白名单 | 调用 LLVM 的“平凡死指令”判定 + 工作集传播                                       | `isInstructionTriviallyDead`（`llvm/Transforms/Utils/Local.h`）、`WeakTrackingVH`                               |
| `licmFunction` 纯运算 / load 外提  | 相同策略，但安全判定与分析更完整                                                 | `isSafeToSpeculativelyExecute`（`llvm/Analysis/ValueTracking.h`）                                              |
| 进阶：条件常量传播 / 死分支剪枝           | SCCP 格（Top/Const/Bottom）+ 可行边；`phi` 只汇合可行前驱                      | `ConstantFoldInstOperands`、`ConstantFoldTerminator`、`EliminateUnreachableBlocks`                              |
| 进阶：能删死循环 / phi 环的 DCE        | ADCE 反向活跃 + 后支配树控制依赖分析 + 死条件分支改写                                       | `PostDominatorTreeAnalysis`、`ReverseIDFCalculator`、`EliminateUnreachableBlocks`                               |
| 进阶：跨迭代循环向量化 + 依赖距离        | 仿射下标访存分析 + 1 维依赖距离向量 + 向量主循环/标量余数循环                                | `LoopInfo`、`AAResults`、`IRBuilder`、`VectorType`、`CreateVectorSplat`                                         |
| 进阶：alloca → SSA / 内联 / LSR / 完全展开 | 支配边界 + 支配树重命名；叶子函数多返回 phi；派生归纳变量；常数小循环直线化                       | `DominatorTree`、`PHINode`、`IRBuilder`、`LoopInfo`、`InsertPreheaderForLoop`                                  |
| 自定义 `optimizeLlvmIr` 管线       | `PassBuilder` 文本 pipeline 解析与 `ModulePassManager::run`           | `llvm/Passes/PassBuilder.h`                                                                                  |

### 4.2 十二个 pass 的实现要点

- **`mini-global-to-ssa`（ModulePass：main 内局部行为全局 → SSA）**
  - 仅提升“行为像 main 局部变量”的全局：标量整数/浮点/指针、有初始化器、所有使用都在 `main` 且都是直接简单 `load/store`（未取地址、未跨函数共享）
  - 在 `main` 入口创建 `alloca` 并用全局初始值初始化（保证未显式 store 前的 load 语义），替换所有 load/store 指针，再复用 `promoteAllocasInFunction` 提升为 SSA
  - 共享全局（如 `integrated` 中 `@g/@h` 同时被 `work` 读取）和外部非 main 全局保守跳过；外部全局声明保留（不删除可见符号）
- **`mini-mem2reg`（alloca → SSA，含常量下标聚合 alloca 的 SROA-lite）**
  - 先做轻量 SROA：元素数 ≤16 的数组/结构体 alloca，若只通过常量下标 GEP 访问字段（字段为标量/指针且 GEP 只被简单 load/store 使用），拆成按字段的标量 `alloca`，再走下述提升
  - 可提升条件：entry 块中的静态标量/指针 `alloca`，所有使用都是同块内直接 `load/store`（简单、非 volatile/atomic、未取地址/未逃逸），且所有使用块可达
  - 计算支配边界 `DF(X)`，按标准迭代工作集在 `DF` 处插入 phi；沿支配树 DFS 维护每个变量的值栈完成重命名（load 替换为栈顶值、store 压栈、后继 phi 补入边，空栈用 undef）
  - 删除原 load/store 与 `alloca`；不可达前驱入边补 undef
- **`mini-inline`（ModulePass：非递归函数内联）**
  - 内联非递归、非 varargs、直接 `CallInst`；callee 允许静态 `alloca`（克隆到调用者入口块）、`switch`、直接非 varargs 的 `CallInst`（不处理动态 alloca/异常/间接调用/内建函数），函数指令数上限 64；通过多轮迭代把调用链逐层展开（上限 8 轮 / 128 次）；标量/指针参数与返回值，支持多基本块与多 `return`；内联后删除无使用者的 internal/private 函数
  - 按前序（支配者在先）克隆块与指令：先建 phi，再克隆普通指令/分支/GEP/load/store，最后填充 phi 入边；`return` 改成跳转到 continuation 块并用 `RetPhi` 合并返回值
  - 拆分原调用块：call 之后的指令移入 `cont` 块，原块改为跳转到克隆入口；修正 `cont` 旧终结指令在后继 phi 中的前驱块名；递归 / 互递归调用跳过
- **`mini-lsr`（循环强度削减）**
  - 在循环中识别基本归纳变量 `phi`（preheader 入值 + latch 入值 `add/sub phi, const`），寻找 `mul phi, K` 或 `shl phi, C`（K = 1<<C）
  - 在 preheader 计算 `init * K`，在 header 插入派生 `phi lsr.<iv>`，在 latch 插入增量 `add lsr, K*step`，替换原乘法/shift；要求候选使用者被 header 支配
- **`mini-unroll`（常数小循环完全展开）**
  - 只接受单块计数循环（单个整数归纳变量、步长 +1、条件 `icmp slt/sle i.next, const`、init/bound 均为常量、trip count 计算 `T = max(1, limit-init) <= 16`）
  - 按迭代顺序克隆整个循环体 `T` 份到新块（归纳变量与 `i.next` 替换为每轮常量、原指令按 SSA 映射），原循环终结替换为跳转到 exit，并重定向所有外部前驱
  - 保留原 do-while“至少执行一次”语义；超过阈值或非常量边界的循环保守跳过
- **`mini-gvn`（GVN / CSE）**
  - 表达式键：`opcode + 谓词 + 标志 + 结果类型 + 操作数`；交换律运算（`add/mul/fadd/fmul/and/or/xor`）对操作数排序
  - `icmp/fcmp` 规范化：`x > y` 与 `y < x`、`x == y` 与 `y == x` 归为同一键
  - 语义保守：`FastMathFlags`、`exact`、GEP `inbounds` 纳入键，避免合并语义不同的指令
  - 沿支配树 DFS 维护作用域哈希表，离开子树回滚，保证复用的代表值支配使用点
- **`mini-licm`（循环不变量外提）**
  - 反序遍历循环嵌套：先内层再外层，嵌套不变量逐层外提
  - header 没有合法 preheader（多外前驱 / 条件入口）时用 `InsertPreheaderForLoop` 插入专用前导块，对应 `mini_opt` 的自动 preheader 与条件边切分
  - 纯运算需通过 `isSafeToSpeculativelyExecute`（保守处理 `sdiv` 等可能推测出 UB 的运算）
  - `load` 外提：指针循环不变，`getUnderlyingObject` 追溯到 `alloca` / `global`（支持数组/结构体 GEP 到固定元素的 load），并要求 `isSafeToSpeculativelyExecute` 证明可安全推测执行；循环内所有可能写内存的指令用 `AAResults::getModRefInfo` 检查，无 Mod 才外提
- **`mini-fold`（常量折叠）**
  - 只处理白名单中的纯计算指令；折叠结果类型一致且非 `undef/poison` 时替换并删除原指令；同一块内顺序扫描可连续折叠依赖链
- **`mini-dce`（死代码消除）**
  - 初态把所有指令放入工作集；每次弹出检查 `isInstructionTriviallyDead`，删除后把其操作数定义指令重新入队，直到不动点；`store`、有副作用 `call` 保留
- **`mini-sccp`（稀疏条件常量传播，Wegman-Zadeck）**
  - 格值：`Top`（未定，乐观初始值）、`Const`、`Bottom`（非常量）；`meet(Top,x)=x`，`meet(Const a,Const b)=a==b?a:Bottom`，`Bottom` 吸收
  - 简单 `load` 自 `constant` 全局变量时直接取初始值作为常量（只读全局 load 折叠）
  - 维护“可行边”集合与两个工作集：SSA 指令值变化后把用户入队；块变为可行后把块内指令入队
  - `phi` 只汇合当前可行前驱的入边；`select` 条件为常量取选中支，条件为 `Bottom` 时若两支相同仍可推出常量
  - 终结指令：条件为常量时只扩散被选中的边；`Bottom` 时扩散两条边；`Top` 时等待条件确定
  - 重写：常量值替换所有使用；`ConstantFoldTerminator` 折叠常量条件分支/switch；删除死纯指令；`EliminateUnreachableBlocks` 清理不可达块
- **`mini-adce`（激进死代码消除）**
  - 根指令：`mayHaveSideEffects`、`isEHPad`、除 `br/switch` 外的终结指令（`ret/resume/unreachable` 等）
  - 反向活跃传播：活跃指令的操作数标活；活跃 `phi` 的所有前驱块标记为 CF-Live
  - 控制依赖：用 `PostDominatorTree` + `ReverseIDFCalculator` 求反向迭代支配边界，把控制活跃块的无用分支条件/终结指令标活
  - 死分支改写：对未被标活的 `CondBrInst`/`SwitchInst`，选离退出最近的可行后继改写为无条件分支并修正后继 phi，然后 `EliminateUnreachableBlocks`
  - 删除所有不活跃非终结指令时先统一 `dropAllReferences` 再统一删除，可整体清除互相引用的死 phi 环（普通 DCE 会因“互相使用”保留它们）
  - 默认保留循环回边（对齐 LLVM `adce-remove-loops=false`），并保留无法到达退出的无限循环终结指令
- **`mini-loop-vectorize`（P2-11 跨迭代循环向量化，向量宽度 W = 4）**
  - **循环形状**：只接受单块自然循环（header == latch），单个归纳变量 `phi`：`[init, preheader], [i.next, header]`，`i.next = add i, 1`，条件等价于 `icmp slt/sle i.next, bound`（支持取反/交换操作数）；缺少合法 preheader 时用 `InsertPreheaderForLoop` 补
  - **访存分析**：指针来自 GEP，`base` 循环不变，下标仿射为 `i + offset`（支持 `[N x T]` 数组首维常量 0 + 末维 `i + c`）；地址计算链只允许用于寻址；只允许纯运算、`icmp/fcmp`、`select`、`cast`、简单 `load/store`，拒绝 call/volatile/其他 phi
  - **依赖距离向量（1 维）**：对同基址访存计算迭代距离 `d = |offA - offB|`
    - `0 < d < W`：存在同一向量组内的跨迭代依赖（RAW/WAR/WAW）→ 拒绝
    - `d == 0`：同迭代内依赖，按原指令顺序发射向量访存即安全
    - `d >= W`：冲突迭代落在不同向量组，按组顺序执行安全
    - 不同基址：用 `AAResults::alias` 检查，非 `NoAlias` 即拒绝（不做运行时别名检查）
  - **变换**：在 `preheader` 后构造 `vec.pre`、`vec.loop`、`rem.loop`、`rem.body`
    - 计算 `T = max(1, (bound [或 bound+1]) - init)`，精确保持原单块 do-while 循环“至少执行一次”的语义（含 `init >= bound` 的情况）
    - `vec.loop`：`<4 x T>` 向量 load / 逐元素向量运算 / 向量 store，每次 `vec.i += 4`，用 `(vec.i - init) + 4 <= T` 判断继续
    - `rem.loop/rem.body`：标量余数循环，处理 `T % 4` 尾部以及 `T < 4` 的情况
  - **统计**：`vecLoops`（向量化循环数）、`vecInsts`（被向量化的标量语句数）
  - 拒绝情况无法静态证明合法时一律保守不向量化（例如双指针参数未标 `noalias`、归约 phi、非仿射下标、依赖距离 1~3）

### 4.3 New Pass Manager 接入与踩坑记录

```cpp
// pipeline.cpp：把自定义 pass 注册进 PassBuilder 的文本解析回调
PB.registerPipelineParsingCallback(
    [Stats](StringRef Name, FunctionPassManager &FPM,
            ArrayRef<PassBuilder::PipelineElement>) {
      if (Name == "mini-gvn") { FPM.addPass(MiniGVNPass(Stats)); return true; }
      ...
      return false;
    });
// 必须注册全套分析管理器并交叉注册代理，run() 里才能 getResult<...>
PB.registerModuleAnalyses(MAM);
PB.registerCGSCCAnalyses(CGAM);
PB.registerFunctionAnalyses(FAM);
PB.registerLoopAnalyses(LAM);
PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);
```

在 LLVM 24 源码上实际遇到的 API 差异：

- `PassInfoMixin` 在 LLVM 24 已移入 `llvm::detail`；自定义 pass 应继承 `llvm::RequiredPassInfoMixin<T>` 或 `llvm::OptionalPassInfoMixin<T>`
- `PassBuilder` 没有默认构造函数，需要传 `LLVMContext&`：`PassBuilder PB(M.getContext());`
- `FastMathFlags` 不公开位值 getter，需要按 `allowReassoc()/noNaNs()/...` 还原成键的一部分
- `LoopInfo::getLoopsInPreorder()` 返回 `SmallVector<Loop*, 4>`
- LLVM 24 把 `BranchInst` 拆成 `UncondBrInst` 与 `CondBrInst`，分支相关代码需要按这两个类处理
- SCCP 分析阶段尚未改写 IR，不能直接用 `ConstantFoldInstruction`（要求 IR 操作数本身就是 `Constant`）；应使用 `ConstantFoldInstOperands(I, ConstOps, DL)` 传入格中的常量操作数
- Windows 静态构建下（`LLVM_ENABLE_PLUGINS` 默认关闭）`opt.exe -load-pass-plugin` 不可用，因此采用链接 LLVM 静态库的独立驱动 `mini-newpm`；它同样通过 `PassBuilder` / `New PM` 的管线机制运行 pass

## 5. 验证结果

- 单测：`newpm_tests` **48 组全部通过**（新增 4 组覆盖指针全局提升、只读全局 load 的 SCCP 折叠、含静态 alloca + switch 的 callee 内联、未使用 internal 函数清理）
- CTest：`newpm_tests`、`mini_newpm_cli`、`mini_newpm_vectorize_cli` 3/3 通过
- 向量化示例（`.\scripts\verify-vectorize.cmd`）：`examples/vectorize.ll` 的 `c[i] = a[i] + b[i]` 被向量化（`vecLoops=1, vecInsts=4`，IR 出现 `<4 x double>` 向量 load/fadd/store 与标量余数循环）；clang 编译运行 n=10（向量 + 余数）与 n=3（纯余数）两条路径，优化前后输出均为 `110.0, 33.0`
- 真实示例（`.\scripts\compare-newpm.cmd`，mini\_llvm 生成的未优化 IR → mini-newpm 默认管线 → clang 编译运行，8 个示例输出全部与原始一致；这些标量归约循环被向量化器保守拒绝，`vecLoops=0`）：

| 示例           | IR 行数   | 输出一致             | mini-newpm 统计（节选） |
| ------------ | ------- | ---------------- | ------------- |
| `basic`      | 24 → 16 | 是 `7, true`      | `globals=2, mem2reg=2, sccp=4` |
| `loop`       | 63 → 52 | 是 `30, true, 1`  | `globals=3, mem2reg=3, mem2regPhis=3` |
| `functions`  | 72 → 70 | 是 `5.5, 55, 720` | `mem2reg=5, mem2regPhis=2, inlined=2, sccp=1` |
| `opt_demo`   | 75 → 55 | 是 `77, 5050, 33` | `globals=4, mem2reg=6, inlined=3, sccp=9, sccpBranches=1` |
| `nested`     | 47 → 37 | 是 `20400`        | `globals=2, mem2reg=3, mem2regPhis=5, dce=1` |
| `gvn`        | 50 → 37 | 是 `9900`         | `globals=2, mem2reg=3, mem2regPhis=4, gvn=1, dce=1` |
| `licm`       | 60 → 40 | 是 `111100`       | `mem2reg=5, mem2regPhis=3, licm=2, dce=1` |
| `integrated` | 91 → 65 | 是 `114014`       | `mem2reg=7, mem2regPhis=4, inlined=1, gvn=2, licm=3, sccp=1, dce=2` |

说明：LLVM IR 打印器会多输出一行模块头注释（`; ModuleID = ...` 等），所以行数出现 `+1` 并不代表指令变多。

## 6. 为什么真实示例上 GVN/折叠收益有限

`mini_llvm` 部分示例（如 `loop` / `basic`）把局部变量放在模块级全局变量 `@g.*` 上，另一些（如 `functions` / `opt_demo` / `integrated`）则为每个局部变量生成 `alloca`。默认管线现在先运行 `mini-global-to-ssa`、`mini-mem2reg`，再 `mini-inline`：

- `mini-global-to-ssa` 把只在 `main` 中使用、仅作标量 load/store 的全局变量转换为入口 `alloca` 并复用 mem2reg 提升为 SSA（`basic`、`loop`、`opt_demo`、`nested`、`gvn` 分别提升 2~4 个全局，行数显著下降，如 `loop` 63 → 52、`opt_demo` 75 → 55）
- `mini-mem2reg` 把 `alloca` 提升为 SSA + `phi`，使 GVN/LICM/SCCP/inline 在纯 SSA 上生效（`integrated` 的 GVN 从 0 变为 2，行数 91 → 65）
- 跨函数共享的全局（如 `integrated` 中 `main` 与 `work` 共用的 `@g/@h`）与外部非 main 全局保守跳过，仍需过程间全局分析才能进一步提升
- 在测试用的 SSA IR 上（由 clang/LLVM 风格代码产生的 `phi` + 纯运算）所有 pass 均按预期工作

后续如要进一步提升共享 `@g.*` 示例效果，可扩展 `mini-global-to-ssa` 做跨函数（单线程/无递归调用链）全局提升或接入 LLVM 内置 `globalopt`。

## 7. 局限与后续

- `mini-global-to-ssa` 只提升 `main` 内独占使用、直接标量/指针 load/store 的全局；跨函数共享全局、取地址/数组全局不提升，外部全局声明保留
- `mini-mem2reg` 只提升 entry 块中的静态标量/指针 `alloca`；数组/结构体 alloca 仅支持元素数 ≤16、常量下标 GEP、标量字段的轻量标量化，不支持循环变量下标、嵌套聚合、动态 alloca
- `mini-inline` 支持静态 alloca、switch 与直接调用，但不内联含动态 alloca/异常/varargs/间接调用/内建函数的 callee；仅用指令数 ≤64 的简单体积上限代替循环内联代价模型
- `mini-lsr` 只处理常数步长归纳变量 × 常量（`mul`/`shl`）且要求唯一 latch 与 header 支配使用者；不做复杂仿射表达式与寄存器压力权衡
- `mini-unroll` 只完全展开单块、单归纳变量、常数 trip count ≤ 16 的计数循环；不支持部分展开、嵌套循环与多出口
- `mini-licm` 支持 alloca/global 及常量元素 GEP 的循环不变 load 外提（配合安全推测执行与 `AAResults` ModRef），但不做循环变量下标的仿射依赖距离分析，也不对可能别名 store 做运行时检查
- `mini-sccp` 只做函数内分析：只折叠纯运算 / `select` / `phi` / 常量条件分支与只读 `constant` 全局 load，不对可变全局做 store-to-load 传播，也不做跨函数过程间常量传播
- `mini-adce` 默认保留循环回边与无限循环终结指令（与 LLVM ADCE 默认选项一致），暂未提供“连死循环一起删”的开关
- `mini-loop-vectorize` 范围保守：只支持单块元素级计数循环、单位步长归纳变量、仿射下标 `i + const`、宽度固定 4；不支持归约向量化、外循环向量化、嵌套循环、gather/scatter、运行时别名检查与运行时 trip count 检查；依赖距离只做 1 维标量；`sle` 的上界与 `max(1, diff)` 计算未做整数溢出保护
- 未打包为 DLL 插件供 `opt -load-pass-plugin` 使用（Windows 静态 LLVM 构建限制）
- 下一步方向见 `../notes/P1-迷你编译器-知识图谱与学习指南.md` 第 7 节“后续”：语言扩展、进入 P3 MLIR
