# 02-llvm-pass

P2 学习项目：LLVM IR 与 Pass。复用 `01-mini-compiler` 的 Lexer / Parser / Resolver，先把迷你语言子集翻译成 LLVM IR 文本，再在此基础上写 LLVM pass。

## 当前状态

- [x] P2-1：迷你语言子集 → LLVM IR 文本生成（本目录已实现并通过单元测试，实现说明见 [docs/p2-1-p2-2-llvm-ir-emission.md](docs/p2-1-p2-2-llvm-ir-emission.md)）
- [x] P2-2：函数声明 / 调用 / 返回的 LLVM IR 翻译（参数与返回值统一 `double`，所有路径必须有 `return`）
- [x] 用 clang 编译并执行生成的 `.ll`：`basic → 7 / true`，`loop → 30 / true / 1`，`functions → 5.5 / 55 / 720`，相互递归 `isEven/isOdd(40) → 1 / 0`
- [x] P2-3：用 `clang -O2 -S -emit-llvm` 对比优化前后 IR（4 个示例输出全部一致），报告见 [docs/p2-3-opt-comparison.md](docs/p2-3-opt-comparison.md)
- [x] P2-3 ~ P2-9：自己实现优化器 `mini_opt`（mem2reg、函数内联、SCEV 标量演化 + 循环展开与嵌套循环部分展开、跨块常量传播、常量折叠、GVN/CSE、完整集成 LICM（preheader 归一化/切边 + LAA 别名辅助的 load 外提 + 嵌套跨层外提）、LSR 强度削减、Loop Access Analysis 访存依赖分析、DCE、SimplifyCFG、活跃变量分析），28 组单测通过；8 个示例经 clang 编译验证输出一致（`loop` 65→16、`functions` 76→30、`integrated` 95→53 且内联/GVN/LICM/LSR 同场生效）

**LLVM 工具链现状**：已安装 LLVM 23.1.7（`C:\Program Files\LLVM\`，`clang version 23.1.7`）。官方 Windows MSI 的 `bin` 中**不包含** `lli.exe / opt.exe / llc.exe / llvm-as.exe`，因此用 `clang -x ir` 验证 IR 并生成可执行文件：

```powershell
$clang = "C:\Program Files\LLVM\bin\clang.exe"
.\build\Debug\mini_llvm.exe examples\basic.mini -o build\basic.ll
& $clang -x ir build\basic.ll -o build\basic.exe
.\build\basic.exe       # 输出 7 / true
.\build\Debug\mini_llvm.exe examples\loop.mini -o build\loop.ll
& $clang -x ir build\loop.ll -o build\loop.exe
.\build\loop.exe        # 输出 30 / true / 1
.\build\Debug\mini_llvm.exe examples\functions.mini -o build\functions.ll
& $clang -x ir build\functions.ll -o build\functions.exe
.\build\functions.exe   # 输出 5.5 / 55 / 720
```

> 注意：PowerShell 5 的 `>` 重定向会写 UTF-16 BOM 文件，LLVM 解析会报 `expected top-level entity`；请使用 `-o <out.ll>` 输出（二进制写入，无 BOM）。

**优化前后 IR 对比**（P2-3）：

```powershell
.\scripts\compare-opt.cmd            # 默认跑 basic / loop / functions / opt_demo
.\scripts\compare-opt.cmd opt_demo   # 只跑指定示例
```

脚本会生成 `build/opt/<name>.before.ll`、`<name>.ours.ll`（自己实现的 `mini_opt`）与 `<name>.after.ll`（clang -O2），分别编译运行并检查输出一致，同时打印行数、`alloca`、`br`、全局 `@g.` 的变化。完整结果与观察见 [docs/p2-3-opt-comparison.md](docs/p2-3-opt-comparison.md)。

**自己实现的优化 pass（`mini_opt`）**：

```powershell
.\build\Debug\mini_llvm.exe examples\opt_demo.mini -o build\opt\opt_demo.before.ll
.\build\Debug\mini_opt.exe build\opt\opt_demo.before.ll -o build\opt\opt_demo.ours.ll --stats --liveness
```

- mem2reg：支配集合 / `idom` / 支配边界 + `phi` 插入 + 支配树 DFS 重命名；提升局部 alloca 与单函数非逃逸 `@g.*` 全局
- 函数内联：调用图递归检测（递归/相互递归不内联）+ 参数代入 + SSA 预重命名 + 多返回值 `phi` + 删除未引用 `@fn.*`
- SCEV + 循环展开：识别归纳变量 `phi`、常量 init/step/bound 与 header 比较条件，模拟求 `tripCount`（上限 32）；支持嵌套循环先展开内层、外层可保留（部分展开）
- 跨块常量传播：CFG/SSA 常量格不动点（含 `phi` 连接）+ 常量分支化简
- GVN / CSE：支配树作用域哈希值编号，交换律规范化（`fadd/fmul/xor` 与对称比较），跨块复用支配块中的表达式
- 增强 LICM：自然循环、纯算术/比较/`select` 外提，链式不动点 + 嵌套跨层外提；header 多外前驱时自动创建合并 preheader、条件前驱边自动切出专用 preheader；结合别名分析外提与循环内 store 不可别名的 `load`
- LSR：基本归纳变量 × 循环不变量的 `fmul` → 派生 `phi` + latch 增量 `fadd`
- 循环内存访问分析（LAA）：保守指针别名判断（不同 `@g.*` / `%v.*` / 全局与栈不可别名）、循环访存列表、RAW/WAR/WAW 依赖判定与 `parallelizable` 结论；`--loop-access` 输出报告，LICM 复用其别名结果
- SimplifyCFG：按当前 CFG 修正 `phi` 入边、删除不可达块、合并直通块
- 块内常量折叠、`select` 折叠、DCE（删除未使用的纯指令）
- 活跃变量分析：块级 CFG + `use/def` + 反向迭代 `live_in/live_out`（`phi` 操作数归属前驱块）
- 测试 `tests/optimizer_test.cpp` 28 组；局限：GVN 不做代数重排/load 编号，LICM 不提升 store/call、load 需别名分析证明与循环 store 不可别名，LAA 不支持数组/GEP 仿射下标与距离向量，LSR 仅处理常量步长归纳变量 × 不变乘数，大循环（>32 次）不做部分展开因子分解，递归函数不内联，跨函数共享全局不提升

## 构建与测试

```powershell
.\build.cmd                  # 配置 + 构建 + 跑测试
.\build\Debug\mini_llvm.exe examples\basic.mini
```

测试为 9 组用例（`tests/emitter_test.cpp`，另有 10 组优化器用例在 `tests/optimizer_test.cpp`）：golden IR、函数与调用、控制流与局部 alloca、短路 / 三目 phi、bool 运算、空程序、不支持构造 / 类型错误用例。

## P2-1 子集范围

| 源语言 | LLVM 类型 | 说明 |
|---|---|---|
| Number | `double` | 算术 `fadd/fsub/fmul/fdiv/frem`，比较 `fcmp` |
| Bool | `i1` | `&& / \|\|` 短路用 `br + phi`，`!` 用 `xor i1` |
| `let` / 赋值表达式 | `alloca`（入口块）/ `@g.N` 全局 | 局部变量用槽位号 `%v.N`，全局变量用 `@g.N`（运行时 store 初始化） |
| `if / else`、`while` | `br` + 标签 | `if.then/if.else/if.end`、`while.cond/while.body/while.end` |
| `?:` | `br + phi` | 只求值选中的分支 |
| `print` | `@printf` | Number 用 `%g\n`；Bool 用 `select` 选 `@str_true / @str_false` 再走 `%s\n`，与 P1 的 `true / false` 输出一致 |
| `fn` 声明 | `define double @fn.<name>(double %arg0, ...)` | 函数名加 `@fn.` 前缀避免与 C 库符号冲突；参数槽位 0..arity-1 在入口块 `alloca + store` |
| 函数调用 | `call double @fn.<name>(...)` | 实参按从左到右求值，统一要求 `number`；支持递归与相互递归（LLVM 模块级符号解析） |
| `return` | `ret double <v>` | 返回值必须为 `number`；静态检查所有路径必须 `return`，两分支都 return 时省略不可达的结束块 |

暂不支持（遇到会给出明确诊断并返回退出码 1）：

- 字符串、`nil`
- 函数参数 / 返回值只能是 `number(double)`：`return true;`、`f(true)` 报静态类型错误
- 函数所有路径必须 `return number`（不支持隐式 `nil` 返回）
- 位运算 `& | ^ ~ << >>`（P2 只有 double / bool）
- 动态类型混用（赋值 / 三目分支 / `==` 两侧类型必须静态一致）
- 顶层 `let` 需先执行初始化；函数体可访问任意顶层全局变量（在初始化前调用读到零值/默认值）

## 目录

```text
02-llvm-pass/
├─ CMakeLists.txt
├─ build.ps1 / build.cmd
├─ include/
│  ├─ llvm_emitter.h
│  └─ ir_optimizer.h        # 优化器 API（折叠 / DCE / 活跃变量分析）
├─ src/
│  ├─ llvm_emitter.cpp      # AST -> LLVM IR 文本
│  ├─ ir_optimizer.cpp      # 常量折叠 / DCE / liveness（作用于 mini_llvm IR 文本）
│  ├─ main.cpp              # mini_llvm <source-file> [-o out.ll]
│  └─ opt_main.cpp          # mini_opt <in.ll> [-o out.ll] [--liveness] [--stats]
├─ tests/
│  ├─ test_main.cpp
│  ├─ emitter_test.cpp      # 9 组
│  └─ optimizer_test.cpp    # 28 组
├─ scripts/
│  ├─ compare-opt.ps1      # P2-3 优化前后 IR 对比脚本
│  └─ compare-opt.cmd
├─ docs/
│  ├─ p2-1-p2-2-llvm-ir-emission.md   # AST → LLVM IR 转换实现说明
│  └─ p2-3-opt-comparison.md
└─ examples/
   ├─ basic.mini
   ├─ loop.mini
   ├─ functions.mini       # 函数声明 / 递归 / 调用
   ├─ opt_demo.mini        # P2-3 优化对比示例
   ├─ nested.mini          # 嵌套循环：内层展开、外层保留
   ├─ gvn.mini             # GVN/CSE：跨块复用重复表达式
   ├─ licm.mini            # LICM：循环不变量外提到 preheader
   └─ integrated.mini      # 内联 + GVN + LICM(LAA) + LSR 综合示例
```

## 下一步

1. 进阶 pass 能力：给 `mini_opt` 增加 mem2reg（alloca → SSA 寄存器，配合 `phi` 简化）、跨块常量传播 / 可达块删除，或利用本地 `llvm-project` 源码编译出 `opt` 后改写为真正的 LLVM New Pass Manager pass
2. 在 IR 生成器上实验：为浮点指令加 `fast` 标志、把全局 `let` 尽量降为 SSA/局部，再观察 `clang -O2` 变换差异
3. 可选扩展：字符串常量与 `print "..."`、函数参数/返回支持 Bool（类型标注或约束推导）
