# P2-1 / P2-2：迷你语言 AST → LLVM IR 转换实现说明

本文记录 `02-llvm-pass` 如何将迷你语言子集转换为 LLVM IR 文本，对应 `mini_llvm` 的 P2-1 / P2-2 实现。

## 1. 总体流程

```text
main.cpp
  → 读取 .mini 源文件
  → mini::tokenize()    词法分析
  → mini::parse()       语法分析，得到 AST Program
  → mini::resolve()     语义分析，填充 slot / isGlobal / functionIndex
  → mini::emitLlvmIr()  调用 Emitter 生成 LLVM IR 文本
  → 输出到 stdout 或 -o 指定文件
```

入口在 `src/main.cpp`，IR 生成核心在 `src/llvm_emitter.cpp`。

### 1.1 前端复用

`src/main.cpp` 直接复用 `../01-mini-compiler` 的 Lexer / Parser / Resolver：

```cpp
const auto tokens = mini::tokenize(source, diags);
const auto program = mini::parse(tokens, diags);
mini::resolve(*program, diags);
const std::string ir = mini::emitLlvmIr(*program, diags);
```

`02-llvm-pass` 不重复写词法、语法和语义分析，只负责：

- 校验 P2 子集的静态类型规则
- 把 AST 翻译成 LLVM IR 文本
- 通过 `DiagnosticSink` 输出错误信息

`resolve()` 会填充 AST 中的：

- `VariableExpr::slot` / `isGlobal`
- `AssignExpr::slot` / `isGlobal`
- `CallExpr::functionIndex`
- 全局与局部变量槽位信息

Emitter 根据这些信息生成 `%v.N` 或 `@g.N`。

## 2. Emitter 的整体结构

`src/llvm_emitter.cpp` 中定义了内部类 `Emitter`。

### 2.1 类型模型

```cpp
enum class IrType { None, Double, Bool };

struct Value {
  std::string operand;  // SSA 值、常量或 %tN
  IrType type;          // Double -> double, Bool -> i1
};
```

`IrType` 到 LLVM 类型文本的映射：

```text
IrType::Double  →  "double"
IrType::Bool    →  "i1"
```

### 2.2 输出状态

```cpp
std::string body_;          // 当前函数体（main 或某个 fn）
std::string entryAllocas_;  // 函数入口块中的 alloca
std::string globalsDecl_;   // 全局变量声明
std::unordered_map<int, IrType> globalTypes_; // 全局槽位类型
std::vector<IrType> localTypes_;              // 局部槽位类型
std::string currentBlock_;  // 当前基本块标签
bool terminated_;           // 当前块是否已经以 br/ret 结束
int tempCounter_;           // %t0, %t1, ...
int labelCounter_;          // if.then.0 / while.cond.1 ...
bool failed_;               // 是否已经报错
```

两个关键点：

1. **alloca 统一放在函数入口块**：生成 `alloca` 时写入 `entryAllocas_`，不写入 `body_`，最后统一输出在 `entry:` 下。
2. **`terminated_` 避免在终止指令后继续发射指令**：执行 `br` 或 `ret` 后将 `terminated_ = true`，后续语句跳过；遇到新基本块时由 `startBlock()` 重新置为 `false`。

## 3. 模块头部与 `main`

`Emitter::emit()` 先输出固定模块内容：

```llvm
target triple = "x86_64-pc-windows-msvc"
@fmt_num = private unnamed_addr constant [4 x i8] c"%g\0A\00"
@fmt_bool = private unnamed_addr constant [4 x i8] c"%s\0A\00"
@str_true = private unnamed_addr constant [5 x i8] c"true\00"
@str_false = private unnamed_addr constant [6 x i8] c"false\00"
declare i32 @printf(ptr, ...)
```

- `double` 用 `%g\n` 输出
- `bool` 通过 `select` 选择 `@str_true` / `@str_false`，再用 `%s\n` 输出

顶层语句放在 C 风格 `main` 中：

```llvm
define i32 @main() {
entry:
  ...
  ret i32 0
}
```

如果顶层最后已经 `return` / 终止，则不会补 `ret i32 0`。

## 4. 变量：槽位映射到 `alloca` 或全局

### 4.1 局部变量

`emitLet()` 中：

- 如果是局部变量：调用 `declareLocal(slot, type)`
  - 记录 `localTypes_[slot]`
  - 向 `entryAllocas_` 追加：
    ```llvm
    %v.0 = alloca double
    ```
  - 然后在 `body_` 中写入初始化：
    ```llvm
    store double %t1, ptr %v.0
    ```

### 4.2 全局变量

如果是顶层全局变量（`s.isGlobal == true`）：

```llvm
@g.0 = internal global double 0.0
```

并在 `main` 中执行初始化 store：

```llvm
store double %t1, ptr @g.0
```

`slotPtr(isGlobal, slot)` 统一生成：

```text
局部：%v.<slot>
全局：@g.<slot>
```

读取变量时生成 `load`：

```llvm
%t2 = load double, ptr @g.0
```

## 5. 表达式：递归 `eval()` 返回 `Value`

`eval(const Expr&)` 使用 `std::visit` 按 AST 节点类型分发，递归求值并返回 `{operand, type}`。

### 5.1 字面量与变量

| AST 节点 | 生成 IR |
|---|---|
| `NumberExpr` | `double` 常量，如 `2.0`、`3.0` |
| `BoolExpr` | `true` / `false`，类型 `i1` |
| `VariableExpr` | 从 `%v.N` / `@g.N` `load` |
| `GroupingExpr` | 递归求值内部表达式 |

`formatDouble()` 负责把浮点数格式化为合法的 LLVM double 文本，整数值会补 `.0`。

### 5.2 算术与比较

二元运算：

```text
+  → fadd double
-  → fsub double
*  → fmul double
/  → fdiv double
%  → frem double
```

比较：

```text
>   → fcmp ogt
>=  → fcmp oge
<   → fcmp olt
<=  → fcmp ole
==  → fcmp oeq / icmp eq
!=  → fcmp one / icmp ne
```

结果类型统一为 `bool` → `i1`。

### 5.3 一元运算

```text
-  → fneg double
!  → xor i1 %v, true
```

### 5.4 短路 `&&` / `||`

`evalLogical()` 不直接生成单个逻辑指令，而是生成控制流：

```llvm
%lhs = ...
br i1 %lhs, label %and.rhs, label %and.end
and.rhs:
  ...
  br label %and.end
and.end:
  %t = phi i1 [ false, %lhsBlock ], [ %rhs, %and.rhsBlock ]
```

这样 `false && rhs` 时不会执行 `rhs`；`||` 类似，短路值为 `true`。

### 5.5 三目表达式 `?:`

`evalConditional()` 生成：

```text
cond.then ← 条件为真
cond.else ← 条件为假
cond.end  ← phi 合并两个分支的值
```

并且要求两个分支类型一致。

### 5.6 赋值

`evalAssign()`：

1. 先对右值 `eval(*e.value)`
2. 检查目标槽位类型与右值类型一致
3. 生成 `store` 指令
4. 返回右值的 `Value`

### 5.7 函数调用

`evalCall()`：

1. 逐个求值实参，要求全部是 `double`
2. 用 `CallExpr::functionIndex` 检查函数索引
3. 生成：
   ```llvm
   %tN = call double @fn.add(double %t0, double %t1)
   ```
4. 返回类型为 `double` 的 `Value`

函数名统一加 `@fn.` 前缀，避免和 C 库符号冲突。

## 6. 语句：通过基本块与分支构造 CFG

`emitStmt()` 分发：

| 语句 | 生成方式 |
|---|---|
| `let` | 入口 `alloca`/全局声明 + `store` 初始化 |
| `print` | 调用 `@printf`，bool 先用 `select` 选 true/false 字符串 |
| 表达式语句 | 只求值，产生副作用 store/call |
| 块 | 顺序遍历 `statements` |
| `if / else` | 生成 `if.then` / `if.else` / `if.end` 标签，`br i1` 分支 |
| `while` | 生成 `while.cond` / `while.body` / `while.end`，body 末尾回跳 cond |
| `return` | 求值必须为 `double`，生成 `ret double %v` |

### 6.1 `if / else`

```text
条件求值
  br i1 %cond, label %if.then, label %if.else/if.end
if.then:
  ...
  br label %if.end
if.else:
  ...
  br label %if.end
if.end:
  ...
```

如果 then 和 else 都以 `return` 结束，则 `if.end` 不可达，`terminated_` 保持为 `true`，后续不会强行生成不可达结束块。

### 6.2 `while`

```text
entry:
  br label %while.cond
while.cond:
  ...
  br i1 %cond, label %while.body, label %while.end
while.body:
  ...
  br label %while.cond
while.end:
  ...
```

## 7. 函数：`define double @fn.<name>`

`emitFunction(fn)` 的处理步骤：

1. 保存当前 `main` 的生成状态：
   - `body_`
   - `entryAllocas_`
   - `localTypes_`
   - `currentBlock_`
   - `terminated_`
2. 为每个参数生成入口槽位：
   ```llvm
   %v.0 = alloca double
   store double %arg0, ptr %v.0
   ```
3. 遍历函数体，生成对应 IR
4. 输出：
   ```llvm
   define double @fn.add(double %arg0, double %arg1) {
   entry:
     ...
   }
   ```
5. 恢复 `main` 的生成状态，继续处理下一个函数

在生成前还会用 `bodyGuaranteesReturn()` / `stmtGuaranteesReturn()` 做静态检查：**P2-2 子集要求所有路径都有 `return number`**，否则直接报错，不生成 IR。

## 8. 实际例子：`basic.mini` → LLVM IR

`examples/basic.mini`：

```text
let x = 1 + 2 * 3;
print x;

let flag = x > 5;
print flag;
```

实际生成的 IR：

```llvm
target triple = "x86_64-pc-windows-msvc"
@fmt_num = private unnamed_addr constant [4 x i8] c"%g\0A\00"
@fmt_bool = private unnamed_addr constant [4 x i8] c"%s\0A\00"
@str_true = private unnamed_addr constant [5 x i8] c"true\00"
@str_false = private unnamed_addr constant [6 x i8] c"false\00"
declare i32 @printf(ptr, ...)

@g.0 = internal global double 0.0
@g.1 = internal global i1 false

define i32 @main() {
entry:
  %t0 = fmul double 2.0, 3.0
  %t1 = fadd double 1.0, %t0
  store double %t1, ptr @g.0
  %t2 = load double, ptr @g.0
  call i32 (ptr, ...) @printf(ptr @fmt_num, double %t2)
  %t3 = load double, ptr @g.0
  %t4 = fcmp ogt double %t3, 5.0
  store i1 %t4, ptr @g.1
  %t5 = load i1, ptr @g.1
  %t6 = select i1 %t5, ptr @str_true, ptr @str_false
  call i32 (ptr, ...) @printf(ptr @fmt_bool, ptr %t6)
  ret i32 0
}
```

可以对照上面的规则逐条理解：

- `2 * 3` → `fmul double 2.0, 3.0`
- `1 + ...` → `fadd double 1.0, %t0`
- `let x` → `@g.0` 是全局槽位，`store` 写入
- `print x` → `load @g.0` 后调用 `printf`
- `x > 5` → `fcmp ogt double %t3, 5.0`
- `print flag` → `select` 选字符串再 `printf`

## 9. 静态检查与当前限制

Emitter 内部完成 P2 子集的静态类型检查，失败时写入 `DiagnosticSink` 并返回空字符串：

- `if` / `while` 条件必须是 `bool`
- `!` 需要 `bool`，一元 `-` 需要 `double`
- 算术和大小比较要求两个 `double`
- `==` / `!=` 要求两侧类型相同
- 赋值要求左值槽位类型与右值类型一致
- 函数调用实参必须是 `double`
- `return` 必须是 `double`，且所有路径必须 `return`
- 三目表达式两个分支类型必须一致

当前 P2 子集暂不支持：

- 字符串、`nil`
- 函数参数/返回值只能是 `double`
- 位运算 `& | ^ ~ << >>`
- `printf` 语句及 C 前端扩展出的其他表达式类型（会给出诊断，不生成 IR）

> 备注：`01-mini-compiler` 的 AST 后来扩展了 C 语言相关节点（类型化字面量、`CastExpr`、`IndexExpr`、`MemberExpr`、`IncDecExpr`、`SizeofExpr`、`InitListExpr`、`PrintfStmt` 等）。`llvm_emitter.cpp` 对表达式分发和语句分发增加了通用回退诊断，保证 P2 子集之外的类型会明确报错而不是编译失败。`location()` 使用通用 lambda 从任意表达式节点读取 `line/col`。

## 10. 调试时重点关注的位置

`src/main.cpp`：

- `mini::tokenize(...)`
- `mini::parse(...)`
- `mini::resolve(...)`
- `mini::emitLlvmIr(...)`

`src/llvm_emitter.cpp`：

- `Emitter::emit()`：模块整体输出顺序
- `emitStmt()`：语句分派
- `emitLet()` / `emitPrint()` / `emitIf()` / `emitWhile()` / `emitReturn()`
- `eval()`：表达式分派
- `evalBinary()` / `evalUnary()` / `evalLogical()` / `evalConditional()` / `evalCall()`
- `emitFunction()`：函数定义与参数槽位
- `declareLocal()` / `slotPtr()` / `newTemp()` / `newLabel()`

建议调试时在 `emitLlvmIr()` 入口、`emitStmt()`、`eval()`、`emitFunction()` 设断点，逐步观察 `Value` 的 `operand`/`type` 以及 `body_` 的变化。
