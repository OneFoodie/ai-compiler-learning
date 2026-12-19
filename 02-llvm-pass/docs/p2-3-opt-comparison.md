# P2-3：clang -O2 优化前后 IR 对比

## 目标与方法

把 `02-llvm-pass` 生成的未优化 LLVM IR（`mini_llvm` 输出）交给 `clang -O2 -S -emit-llvm` 跑官方优化管线，对比优化前后 IR 的规模与结构，并运行优化前后的可执行文件验证语义一致。

```powershell
cd d:\TraeCode\compile\02-llvm-pass
.\scripts\compare-opt.cmd                 # 默认跑 basic / loop / functions / opt_demo
.\scripts\compare-opt.cmd opt_demo        # 只跑指定示例
```

脚本流程（`scripts/compare-opt.ps1`）：

1. `mini_llvm examples/<name>.mini -o build/opt/<name>.before.ll`
2. `clang -O2 -S -emit-llvm -x ir before.ll -o after.ll`
3. 分别用 `clang -x ir` 编译 before / after 为 exe 并运行，比较 stdout 是否一致
4. 统计行数、`alloca`、`br`、全局 `@g.` 出现次数

环境：LLVM 23.1.7（`C:\Program Files\LLVM\bin\clang.exe`）；MSI 未附带 `opt.exe`，所以用 `clang -O2 -S -emit-llvm` 驱动优化管线。

## 对比结果

| 示例 | IR 行数 前→后 | `alloca` 前→后 | `br` 前→后 | `@g.` 出现次数 前→后 | 运行输出（前后一致） |
|---|---|---|---|---|---|
| `basic` | 26 → 23 | 0 → 0 | 0 → 0 | 7 → 0 | `7, true` |
| `loop` | 65 → 24 | 0 → 0 | 10 → 0 | 18 → 0 | `30, true, 1` |
| `functions` | 76 → 69 | 5 → 0 | 4 → 4 | 0 → 0 | `5.5, 55, 720` |
| `opt_demo` | 79 → 65 | 2 → 0 | 5 → 2 | 18 → 0 | `77, 5050, 33` |

四个示例优化前后 stdout 全部一致，说明优化没有改变语义。

## 观察到的优化（对应 LLVM pass 概念）

### 1. `loop`：全局内存消除 + 循环消除 + 常量折叠 + libc 调用简化

`loop.mini` 是 `while (i < 10)` 累加偶数并打印 `sum / sum>20&&sum<40 / sum==30?1:0`。优化前有 3 个全局 `@g.*`、循环条件与分支；优化后的 `main`（24 行 `loop.after.ll`）只剩：

```llvm
define noundef i32 @main() local_unnamed_addr #0 {
if.end.4.9:
  %0 = tail call i32 (ptr, ...) @printf(ptr nonnull dereferenceable(1) @fmt_num, double 3.000000e+01)
  %puts = tail call i32 @puts(ptr nonnull dereferenceable(1) @str_true)
  %1 = tail call i32 (ptr, ...) @printf(ptr nonnull dereferenceable(1) @fmt_num, double 1.000000e+00)
  ret i32 0
}
```

- **GlobalOpt + InstCombine / 常量传播**：全局 `@g.*` 被提升并折叠，`sum`、`sum > 20 && sum < 40`、`sum == 30 ? 1 : 0` 全部变成常量
- **SimplifyCFG / LoopDeletion**：循环与所有 `br` 被删掉（`br` 10 → 0）
- **SimplifyLibCalls**：`@printf("%s\n", "true")` 被识别为 `@puts("true")`

### 2. `functions`：mem2reg / SROA 把栈槽位提升为 SSA + 调用点特化

优化前每个函数入口都有 `%v.N = alloca double` 与 `load/store`；优化后 `alloca` 5 → 0，全部变成 SSA 值与 `phi`：

```llvm
; fact 的 while 循环变成 phi 驱动的循环
while.body.3:                                     ; preds = %entry, %while.body.3
  %v.1.03 = phi double [ %t20, %while.body.3 ], [ 1.000000e+00, %entry ]
  %v.0.02 = phi double [ %t22, %while.body.3 ], [ %arg0, %entry ]
  %t20 = fmul double %v.0.02, %v.1.03
  %t22 = fadd double %v.0.02, -1.000000e+00
  ...
```

`main` 中 `add(2, 3.5)` 与 `fact(6)` 被内联并折叠为常量，只有递归的 `fib(10)` 保留调用（递归无法在编译期展开求值）：

```llvm
  %0 = tail call i32 (ptr, ...) @printf(ptr nonnull dereferenceable(1) @fmt_num, double 5.500000e+00)
  %t1 = tail call double @fn.fib(double 1.000000e+01)
  %1 = tail call i32 (ptr, ...) @printf(ptr nonnull dereferenceable(1) @fmt_num, double %t1)
  %2 = tail call i32 (ptr, ...) @printf(ptr nonnull dereferenceable(1) @fmt_num, double 7.200000e+02)
```

- **mem2reg / SROA**：`alloca/load/store` → `phi`（栈槽位进入 SSA）
- **Inliner + IPSCCP / 常量折叠**：`add`、`fact` 调用点直接常量化
- **SimplifyCFG**：`fib` 的两个 `return` 合并成 `common.ret` + `phi`

### 3. `opt_demo`：常量折叠 + 死分支删除 + 循环部分展开

`opt_demo.mini` 包含常量算术、`while (i <= 100)` 累加、`if (false)` 死分支、`square/cube` 函数调用：

- `a + b = 77` → `printf(..., double 7.700000e+01)`
- `if (false) { print 999; }` 整块被删，`br` 5 → 2
- `square(3) + square(4) + cube(2)` 内联并折叠为 `3.300000e+01`
- 累加循环被**部分展开 10 倍**（`while.body.1` 中 10 组 `fadd` + `phi`），但**没有折叠成常量 5050**

原因：语言里的 `fadd` 没有 `fast` / `reassoc` 标志，遵循 IEEE 浮点语义，浮点加法不满足结合律，编译器不能把循环求和重排成常量。这是一个重要观察：**IR 里的语义/标志位直接决定优化器能做什么**。

## 自己实现的 Pass：`mini_opt`

安装了 LLVM 23.1.7 MSI 后确认只带 `clang` 与 `LLVM-C.lib`，没有 `opt` / `lli` 和完整 C++ 头文件库（`include/llvm` 不存在）；`llvm-project/` 源码虽在本地但完整编译 `opt` 成本高。因此本目录实现了一个作用于 `mini_llvm` 输出 IR 文本的独立优化器 `mini_opt`，用真实 IR 演练三个 pass 的核心算法：

```powershell
.\build\Debug\mini_llvm.exe examples\opt_demo.mini -o build\opt\opt_demo.before.ll
.\build\Debug\mini_opt.exe build\opt\opt_demo.before.ll -o build\opt\opt_demo.ours.ll --stats --liveness
```

代码：`include/ir_optimizer.h`、`src/ir_optimizer.cpp`、`src/opt_main.cpp`；测试：`tests/optimizer_test.cpp`（28 组）。

### 1. mem2reg（`mem2regFunction`）

把内存变量提升为 SSA 值，消除 `alloca` / `load` / `store` 并在汇合点插入 `phi`：

- **可提升变量**：局部 `%v.N = alloca T`，以及所有使用都在同一个函数内、只作为 `load/store` 指针操作数、未取地址/未逃逸的 `@g.N` 全局变量（`analyzeGlobals` 判断）
- **CFG 与支配关系**：由 `br` 构造后继/前驱，BFS 求可达块；迭代数据流求支配集合 `dom[B]`，再求 `idom`（严格支配者中 `dom` 最大者）
- **支配边界与 phi 插入**：`DF[p]` 从多前驱块（汇合点）反推；用标准迭代支配边界算法对每个变量的定义块求工作集，在 `DF` 处插入 `phi`
- **重命名**：沿支配树 DFS，为每个变量维护值栈；`store` 推出新值、`load` 替换为栈顶值（常量或 SSA 名）并删除；在块末尾为后继块的 `phi` 追加 `[ 值, %前驱块 ]`；不可达前驱用零值补齐，保证 `phi` 前驱完整
- 提升后同步删除不再被引用的 `@g.` 全局声明
- 示例：`loop.mini` 的 `@g.0 / @g.1` 被提升，`while.cond` 出现两个 `phi`：

```llvm
while.cond.0:
  %t21 = phi double [ 0.0, %entry ], [ %t3, %if.end.4 ]
  %t23 = phi double [ 0.0, %entry ], [ %t22, %if.end.4 ]
  %t1 = fcmp olt double %t21, 10.0
  br i1 %t1, label %while.body.1, label %while.end.2
```

### 2. 常量折叠（`foldFunction`）

- 折叠 `fadd / fsub / fmul / fdiv / frem / fneg / fcmp / icmp / xor / select` 的常量操作数（除数为 0 或结果非有限时跳过）
- **块内内存常量传播**：同一基本块内 `store` 写 `@g.*` / `%v.*` 记录常量，后续 `load` 若指针命中则直接替换为常量；`call @fn.*` 保守清空（用户函数可能改全局），`printf` 不影响
- **分支/选择化简**：`br i1 true, label %A, label %B` → `br label %A`；`select i1 <常量>, ptr @str_true, ptr @str_false` → 选中的指针
- 只折叠「仅在本块使用」的 SSA 临时值（避免跨块支配分析），与 DCE 交替迭代到不动点

### 3. 死代码消除（`dceFunction`）

- 统计每个 SSA 结果在函数内的使用次数；结果未被使用且操作码**无副作用**（算术、比较、select、load、alloca、phi 等）时删除，并重新统计直到收敛
- `store`、`call`、`br`、`ret` 保留

### 4. 活跃变量分析（`appendLiveness`）

- 为每个函数构建 CFG（`br` 中的 `label %x` 为后继）、块内 `use/def` 集合；`phi` 的操作数按标准做法归入**前驱块**的 use
- 迭代数据流：`out[B] = ∪ in[S]`（S 为后继），`in[B] = use[B] ∪ (out[B] − def[B])`
- 输出每个块的 `live_in / live_out`，例如 `let x = 1; print x;` 的原始 IR：

```text
function @main
  block entry: live_in = { %t0, @g.0 } live_out = { }
```

### 5. 跨块常量传播（`propagateConstants`）

在 CFG / SSA 上做全局常量格不动点迭代（`unknown → const / overdefined`）：

- 支持 `phi` 的格连接（所有入边相同常量 → 常量；存在不同常量或 overdefined → overdefined）
- 对算术 / 比较 / 逻辑 / `select` 等纯指令，操作数经跨块常量解析后求值；无法折叠或 `load/call` 直接标为 overdefined
- 不动点收敛后，把所有已知常量名全局替换为常量字面量、删除产生常量的纯指令，并化简 `br i1 <常量>`
- 与 `foldFunction`（块内）和 `dceFunction` 交替迭代到不动点：例如 `let base = 2 + 3;` 在 `entry` 计算出 `%t_base`，跨块传播后把循环体内的 `base * 2` 折叠为 `10.0`

### 6. SimplifyCFG（`simplifyCfgFunction`）

- 分支常量折叠后，按当前 CFG 修正每个 `phi` 的入边（删除不再可达或已不是实际前驱的项）
- 删除不可达基本块
- 合并「单前驱 + 前驱无条件跳转 + 无 phi」的直通块，消除展开后残留的空块链
- 这是完全展开后能把整个循环折叠成常量的关键：先折叠分支 → 清理 phi 死入边 → 删除死块 → 合并直通块 → 下一轮常量传播即可折叠 `if` 内部的 `phi`

### 7. 标量演化（SCEV）与循环完全展开（`analyzeLoop` / `unrollLoop`）

- **SCEV 分析**：识别 `header` 有两个前驱（preheader / latch）的简单循环；在 header 的 `phi` 中找归纳变量：`backVal = fadd iv, const`（或 `fsub`），初始值为常量；header 条件为 `fcmp olt/ole/ogt/oge iv, bound`；模拟归纳变量演化求出精确 `tripCount`（上限 32）
- **约束**：单出口、无嵌套回边、非 header 块只能跳循环内、latch 为无条件跳回 header、循环外无引用循环标签的 `phi`
- **完全展开**：按迭代次数克隆循环块（新块标签 `原标签.u<serial>_<iter>`、新 SSA 名用新 `%tN`）；header `phi` 被消去，第 0 轮用 `init`，第 k 轮用上一轮 `backVal` 克隆值；块内原有 `phi` 随克隆重命名；latch 最后一轮跳到 exit；exit 后对 header `phi` 的使用替换为最后一轮 `backVal` 克隆值
- 展开与分支折叠、跨块常量传播、SimplifyCFG 交替迭代（最多 24 轮）后，`loop.mini` 的 10 次迭代全部变成常量：`printf 30.0`、`printf true`、`printf 1.0`，IR 65 → 16 行（甚至比 clang -O2 的 24 行更短）
- `opt_demo` 的 `while (i <= 100)` 有 100 次迭代，超过阈值 32，SCEV 识别后不展开（保留循环）；若需要可调大阈值或实现部分展开

### 8. 函数内联（`inlineFunctions`）

- 从函数头解析符号（`@fn.xxx`）、参数列表（`%arg0...`）与返回类型；调用 `%tN = call double @fn.x(double A, ...)`
- **递归检测**：构建调用图，DFS 判断是否能回到自身，递归 / 相互递归函数（如 `fib`、`isEven/isOdd`）不内联，避免代码爆炸
- **内联方式**：在被调函数块列表中预先把所有 SSA 结果映射为新 `%inl<serial>_<n>`（解决循环中 `phi` 回边值引用后续块的问题）、参数映射为实参文本；克隆块并用 `inl.<serial>.<原标签>` 重命名；`ret double v` 改为跳转到 continuation 块并记录返回值；单返回值直接替换调用结果，多返回值在 continuation 处生成 `phi`；拆分原调用块为「前缀 + 跳转到被调入口」与「continuation + 原后续指令」
- 内联完成后删除没有任何调用点的 `@fn.*` 定义（`removeUnusedFunctions`）
- 效果：`functions.mini` 中 `add`、`fact` 被内联到 `main`（`inlined=2`），随后 `fact` 的循环展开 5 轮并折叠为常量 `720`，最终 IR 76 → 30 行；`fib` 为递归函数保留调用

### 9. 嵌套循环的部分展开

- 外层循环有嵌套回边时被 `analyzeLoop` 跳过；但循环遍历会先找到内层循环并完全展开，然后重新分析：
  - 若内层展开后外层迭代次数 ≤ 32，则外层也会继续完全展开（`loop.mini` 10 次、`functions.mini` 中内联后的 `fact` 5 次）
  - 若外层迭代次数 > 32（如 `nested.mini` 外层 100 次），内层 4 次被展开、折叠进外层循环体，外层循环保留（`unrolled=1/4`）——即嵌套循环的部分展开
- `nested.mini` 对比：行数 49 → 32，`alloca` 1 → 0，`br` 6 → 3，输出 `20400` 与原始一致

### 10. 全局值编号（GVN）/ 公共子表达式消除（CSE）

`gvnFunction` 在支配树作用域上做基于值编号的哈希 GVN：

- 先为函数参数、字面量常量、各 SSA 结果分配值编号；表达式按「操作码 + 操作数值编号」构造规范 key
- **交换律规范化**：`fadd / fmul / xor` 及对称比较 `oeq / one / eq / ne` 将两个操作数按值编号排序；`ogt(a,b)` 规范化为 `olt(b,a)`、`oge→ole`，因此 `x + 1` 与 `1 + x`、`x > 0` 与 `0 < x` 会被视为同一个表达式
- 沿支配树 DFS 维护作用域哈希表：当前块及其支配祖先中已计算过的同 key 表达式直接复用代表值（替换 uses 并删除冗余指令）；离开子树时回滚本块新增项，保证复用值定义支配使用位置
- 在优化主循环中与折叠、跨块常量传播、DCE、SimplifyCFG 交替迭代

`examples/gvn.mini`：循环体内先算 `let k = i * 2`，`else` 分支又算 `i * 2`；`while.body` 支配 `else` 分支，GVN 将 else 中的重复乘法替换为 `k`（`gvn=1`），随后 LSR 把剩余的 `i * 2` 转为派生归纳变量加法链（`lsr=1`），输出 `9900` 不变，行数 52 → 37，`.obj` 1604 → 1475 B。

### 11. 循环不变量外提（LICM）

`licmFunction` 基于自然循环与循环前导块（preheader）外提不变量：

- 通过回边 `L → H`（`H` 支配 `L`）收集自然循环块集合；要求 header 在循环外恰有一个前驱 `preheader`
- 收集循环内全部定义名 `loopDefs`；纯运算指令（`fadd/fsub/fmul/fdiv/frem/fneg/fcmp/icmp/xor/select`）的操作数若全是常量或不在 `loopDefs` 中（或来自本循环已外提的指令），则视为循环不变量
- 外提时把指令移到 preheader 终止 `br` 之前、标记原指令删除，并记录到 `hoistedNames`；块内多指令链通过不动点迭代解决顺序依赖；嵌套循环由多轮外提逐步从内层移到外层
- 安全性：只外提无副作用的纯算术 / 比较 / `select`（按 LLVM 语义可安全推测执行），不提升 `store/call/phi`；`load` 外提结合 LAA 别名判断：循环内无 `call` 且 load 指针与循环内所有 `store` 指针均**不可别名**（不同 `@g.*` / 不同 `%v.*` / 全局与栈互斥）时外提（含跨函数共享、未被 mem2reg 提升的 `@g.*` 读取）
- **增强（P2-7）**：
  - **自动创建 preheader**：当 header 有多个循环外前驱时（如 `left` / `right` 两路汇入循环），插入 `preheader.licm` 块，用新 `phi` 合并各 header `phi` 的循环外入边，并把外部跳转重定向到新块；当唯一循环外前驱是条件分支（同块还有其他后后继）时，在 `pre→header` 边上切出专用 `preheader.licm`，避免不变量在未进入循环的路径上执行；下轮即可继续外提
  - **不变 load 外提**：结合别名判断，load 指针与循环内所有 store 不可别名且无 call 时把 `load` 提到 preheader（示例验证：共享全局 `g` 的循环内 load 提到循环前，输出仍为 `1010`；`a` 只读、`b` 读写时 `a` 的 load 可跨 `b` 的 store 外提）
  - **嵌套跨层外提**：多轮迭代将不变量先从内层提到内层 preheader，再提到外层 preheader（测试断言 `fgmul` 出现在外层循环标签之前）

`examples/licm.mini`：递归函数 `work` 中的循环计算 `offset = base * 3 + 7` 只依赖参数 `base`；`licm=2` 将 `base * 3` 与 `+ 7` 外提到循环前，LSR 接着把 `i * offset` 转为派生归纳变量加法链（`lsr=1`），输出 `111100` 不变，行数 62 → 41。

### 12. 循环强度削减（LSR）

`lsrFunction` 把循环内的乘法归纳表达式替换为增量加法链：

- 识别自然循环、唯一 preheader 与 latch；从 header `phi` 中找**基本归纳变量**：`backVal = fadd/fsub phi, const`，记录初值操作数与常量步长 `step`
- 在循环块中找 `fmul double %iv, mult`（或交换操作数），要求 `mult` 为循环不变量（常量或不在 `loopDefs` 中）
- 在 header 新增派生 `phi`：`sr = phi double [ initIv * mult, %preheader ], [ sr_next, %latch ]`；在 preheader 计算 `stepExpr = step * mult`（特例：`step=1` 直接用 `mult`、双常量直接折叠为字面量、初值 `0` 直接用 `0.0`）；在 latch 插入 `sr_next = fadd sr, stepExpr`
- 用派生 `phi` 替换原 `fmul` 的所有使用并删除乘法；`examples/gvn.mini` 与 `licm.mini` 各削减 1 个循环内乘法，输出不变

### 13. 循环内存访问分析（Loop Access Analysis）

`loopAccessReport` / `mayAliasPointers` 提供循环访存依赖分析，并由 LICM 复用别名结论：

- 对每个函数的自然循环收集 `load` / `store` 的指针与 `call` 数量
- 别名模型：相同指针必别名；两个不同 `@g.*` 全局、两个不同 `%v.*` alloca、全局与栈槽位均判定不可别名；未知指针保守视为可能别名
- 依赖判定：无写无 call 且仅有 load → `none (read-only memory)`、`parallelizable: yes`；无任何访存 → `none (no memory access)`；存在 store 时报告同指针 `RAW/WAR` 或 `WAW`，跨指针可能别名也报告；存在 call 报告可能访存；非只读循环 `parallelizable: no`
- CLI 通过 `--loop-access` 输出报告（与 `--liveness`、`--stats` 并列）

例（`--loop-access --stats`，只读/读写共享全局循环）：

```text
function @main
  loop header=while.cond.0 blocks=2 latch=while.body.1:
    loads : @g.1
    stores: @g.1
    calls : (none)
    dependence: read/write alias on @g.1 (loop-carried RAW/WAR)
    parallelizable: no
```

在 `a = 5; b = 0;` 双全局示例中：`@g.0 (a)` 仅被读取、循环内 `store @g.1 (b)` 与它不可别名，LICM 借助该分析把 `load @g.0` 提到循环前（`licm=1`），`load @g.1` 因与 `store @g.1` 别名留在循环内；clang 验证优化前后输出均为 `605`。

### 14. 完整优化管线集成（P2-9）

默认 `optimizeLlvmIr` 的 pass 编排：

```text
mem2reg（全函数）
  → inlineFunctions（内联非递归函数 + 删除未引用 @fn.*）
  → unrollLoop（SCEV 可数循环完全展开，嵌套循环先内层）
  → 固定点循环（最多 24 轮直到无变化）：
      foldFunction + propagateConstants（常量折叠 + 跨块常量传播）
      → licmFunction（preheader 归一化/切边 → 不变量外提，LAA 别名判定 load 外提，嵌套跨层）
      → gvnFunction（支配树作用域值编号 / CSE）
      → lsrFunction（归纳变量乘法 → 派生 phi + fadd）
      → dceFunction（死指令）
      → simplifyCfgFunction（phi 入边修正 + 死块删除 + 直通块合并）
```

- CLI：`--stats` 输出 `promoted / inlined / unrolled / gvn / licm / lsr / folded / removed`，`--loop-access` 输出循环访存分析，`--liveness` 输出活跃变量
- 综合示例 [examples/integrated.mini](../examples/integrated.mini)：`inlined=1`（`helper` 内联）、`gvn=2`（`k/k2` 公共子表达式）、`licm=5`（不变量计算外提 + `@g` load 借助 LAA 越过 `@h` store 外提）、`lsr=1`（`i*k` 强度削减）、`folded=6 removed=4`；IR 95 → 53 行，clang 验证优化前后输出均为 `114014`
- `.obj`：raw 2402 B → mini_opt **2197 B**（clang -O2：2277 B），端到端 8 个示例输出全部一致

### mini_opt 对比结果（同时用 clang 编译运行验证输出一致）

| 示例 | 行数 前→后 | alloca 前→后 | br 前→后 | `@g.` 次数 前→后 | 输出一致 |
|---|---|---|---|---|---|
| `basic` | 26 → 15 | 0 → 0 | 0 → 0 | 7 → 0 | `7, true` ✓ |
| `loop` | 65 → **16** | 0 → 0 | 10 → **0** | 18 → 0 | `30, true, 1` ✓ |
| `functions` | 76 → **30** | 5 → 0 | 4 → **1** | 0 → 0 | `5.5, 55, 720` ✓ |
| `opt_demo` | 79 → **27** | 2 → 0 | 5 → 3 | 18 → 0 | `77, 5050, 33` ✓ |
| `nested` | 49 → **32** | 1 → 0 | 6 → 3 | 11 → 0 | `20400` ✓ |
| `gvn` | 52 → **37** | 1 → 0 | 6 → 6 | 15 → 0 | `9900` ✓ |
| `licm` | 62 → **41** | 5 → 0 | 4 → 4 | 0 → 0 | `111100` ✓ |
| `integrated` | 95 → **53** | 7 → 0 | 4 → 4 | 9 → 7 | `114014` ✓ |

`loop` 的最终结果（65 → 16 行，SCEV 求出 10 次迭代 → 完全展开 → 全部常量折叠，比 clang -O2 的 24 行更短）：

```llvm
define i32 @main() {
entry:
  call i32 (ptr, ...) @printf(ptr @fmt_num, double 30.0)
  call i32 (ptr, ...) @printf(ptr @fmt_bool, ptr @str_true)
  call i32 (ptr, ...) @printf(ptr @fmt_num, double 1.0)
  ret i32 0
}
```

`basic` 的优化结果（26 → 15 行，全局变量全部提升并折叠，`main` 只剩两次 `printf`）：

```llvm
define i32 @main() {
entry:
  call i32 (ptr, ...) @printf(ptr @fmt_num, double 7.0)
  call i32 (ptr, ...) @printf(ptr @fmt_bool, ptr @str_true)
  ret i32 0
}
```

`opt_demo` 中 `a = 7`、`b = 70`、`print a + b` 折叠为 `printf double 7.7e+01`，`square/cube` 被内联后常量折叠为 `33.0`，`if (false)` 不可达块删除并合并直通块（79 → 27 行）；`while (i <= 100)` 因 100 次迭代超过完全展开阈值 32 而保留循环。

### 二进制 / 目标文件大小对比（`mini_opt` vs `clang -O2`）

对比流程：原始 IR 与 `mini_opt` 输出、clang -O2 优化后的 IR 均用同一个 `clang -x ir` 默认后端编译为 `.exe` / `.obj`（`scripts/compare-opt.cmd` 自动输出）。

```text
示例       .exe(raw/mini_opt/clang-O2)          .obj(raw / mini_opt / clang-O2)
basic      150016 / 150016 / 151040 B            1587 / 992  / 780 B
loop       151040 / 150016 / 151040 B            2235 / 1176 / 964 B
functions  150016 / 150016 / 150016 B            2180 / 1820 / 2014 B
opt_demo   150016 / 150016 / 150016 B            2637 / 1558 / 1676 B
nested     150016 / 150016 / 150016 B            1496 / 1517 / 1401 B
gvn        150528 / 151040 / 150016 B            1604 / 1475 / 1298 B
licm       150016 / 150016 / 150528 B            1786 / 1850 / 1653 B
integrated 150016 / 150016 / 150528 B            2402 / 2197 / 2277 B
```

观察：

- **`.exe` 大小几乎不变（约 146.5 KB）**：Windows 下 clang 默认链接 MSVC CRT 与 PE 头等固定开销，示例程序本身只有几百字节，差异被淹没（仅有 0–1 KB 的节对齐差）。对比小程序的优化效果，`.exe` 体积不是敏感指标
- **`.obj` 大小更能反映生成代码量**：`basic / loop / opt_demo` 上 `mini_opt` 把目标文件缩小 30%–41%；`functions` 中 `mini_opt`（1820 B）甚至小于 `clang-O2`（2014 B），因为 `add`/`fact` 内联后全部常量化且删除了未引用函数定义，而 `clang-O2` 仍保留这些外部符号定义；`nested` 中 `mini_opt`（1517 B）略大于原始（1496 B）且大于 `clang-O2`（1401 B）——循环展开是典型的**以代码体积换执行速度**，内层展开 4 份使代码变大
- 这说明内联/展开等 pass 不是「IR 越短，二进制一定越小」：`loop` 的 IR 折成常量后 `.obj` 最小；而 `nested` 的内层展开让 IR 行数减少但原生代码量增加
- `gvn` 示例中 GVN 消除跨块重复的 `i * 2`（`gvn=1`）后由 LSR 削减剩余乘法（`lsr=1`），`.obj` 从 1604 B 降到 1475 B（clang -O2 进一步利用循环优化做到 1298 B）

**局限**：

- GVN 只处理无副作用的算术 / 比较 / 逻辑 / `select`，不做代数重排（如 `(a+b)+c` 与 `a+(b+c)`）、不做 load/phi/call 的值编号；变量值编号为逐表达式哈希而非统一编号
- LICM 只处理纯算术 / 比较 / `select`，不提升 `store/call/phi`；`load` 需无 call 且与循环内所有 store 不可别名的别名分析支持；自动 preheader 要求所有外部边只进入 header（循环非 header 块不能有外部入口）；对可能不执行的路径做纯运算推测外提（LLVM FP 语义下安全）
- Loop Access Analysis 只做保守别名与循环级依赖分类，不支持数组/GEP 下标仿射分析、距离向量和跨迭代精确距离计算；未知指针统一视为可能别名
- LSR 仅处理「基本归纳变量（常量步长） × 循环不变量」的 `fmul`，不处理一般仿射表达式组 / 共享派生变量；浮点场景下 mul 与 add 延迟相近，演示意义大于实际性能收益
- SCEV 仅识别单出口、单 latch、单 header 的简单循环，要求初始值/步长/边界为常量；大循环（>32 次）不做部分展开因子分解，但嵌套循环可先展开内层、外层保留
- 仅内联非递归函数，递归 / 相互递归不内联；内联函数大小限制 32 块 / 200 指令
- 全局变量仅当只在一个函数内使用且未逃逸时才提升；跨函数共享的全局仍保留为内存
- 解析范围限定为 `mini_llvm` 生成的 IR 子集，不是通用 LLVM IR 解析器
- 后续若能基于 `llvm-project` 源码编译出 `opt` 或链接 LLVM 库，可把这些逻辑改写成真正的 LLVM New Pass Manager pass（`FunctionPass` / `DominatorTree` / `LoopInfo` / `ScalarEvolution`）

## 与 AI 编译器面试的联系

| 这次观察 | AI 编译器中的对应 |
|---|---|
| 常数传播、死分支消除 | TVM / Inductor 图级常量折叠、DCE、分支裁剪（dynamic shape 守卫） |
| mem2reg → SSA / phi | 任何中端优化的前提；理解 phi 才能看懂 MLIR/LLVM 优化结果 |
| 函数内联 + 调用点特化 | 算子内联、常量 shape/dtype 特化后消除动态检查 |
| 循环展开但不敢重排浮点 | 浮点语义、fast-math 与数值精度权衡；AI 编译里像 reassociation/重排 GEMM 累加顺序都涉及精度 |
| `printf("%s", "true")` → `puts` | 库调用识别 / pattern rewrite，对应 TVM 的算子 pattern 化简 |

## 下一步

- 目前用 `clang -O2 -S -emit-llvm` 驱动官方管线；MSI 未带 `opt`，写**自己的 pass** 可选：基于 LLVM C++ 库（`include/lib` 已安装在 `C:\Program Files\LLVM`）用 New Pass Manager 写独立工具，或写 clang 插件 / 用 `-mllvm` 注入分析
- 在 IR 生成器上实验：为 `fadd/fmul` 加 `fast` 标志、把全局 `let` 尽量降为局部或直接 SSA，再对比 clang -O2 结果变化
- 参考：本目录 `README.md`、`scripts/compare-opt.ps1`、`examples/opt_demo.mini`
