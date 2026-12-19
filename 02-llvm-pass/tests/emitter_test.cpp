#include <sstream>
#include <string>

#include "llvm_emitter.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "test_framework.h"

namespace {

struct EmitResult {
  std::string ir;
  std::string err;
};

EmitResult emitSource(const std::string& source) {
  EmitResult result;
  mini::DiagnosticSink diags;

  const auto tokens = mini::tokenize(source, diags);
  std::string ir;
  if (!diags.hasErrors()) {
    const auto program = mini::parse(tokens, diags);
    if (program && !diags.hasErrors()) {
      mini::resolve(*program, diags);
      if (!diags.hasErrors()) {
        ir = mini::emitLlvmIr(*program, diags);
      }
    }
  }

  std::ostringstream errStream;
  diags.printTo(errStream);
  result.ir = ir;
  result.err = errStream.str();
  return result;
}

bool contains(const std::string& text, const std::string& needle) {
  return text.find(needle) != std::string::npos;
}

}  // namespace

TEST(emitter_golden_let_and_print) {
  const auto r = emitSource("let x = 1 + 2 * 3;\nprint x;\n");
  const std::string expected = R"IR(; 由 mini-compiler 前端生成（P2-2 子集：double / bool + 函数，无字符串）
target triple = "x86_64-pc-windows-msvc"
@fmt_num = private unnamed_addr constant [4 x i8] c"%g\0A\00"
@fmt_bool = private unnamed_addr constant [4 x i8] c"%s\0A\00"
@str_true = private unnamed_addr constant [5 x i8] c"true\00"
@str_false = private unnamed_addr constant [6 x i8] c"false\00"
declare i32 @printf(ptr, ...)

@g.0 = internal global double 0.0

define i32 @main() {
entry:
  %t0 = fmul double 2.0, 3.0
  %t1 = fadd double 1.0, %t0
  store double %t1, ptr @g.0
  %t2 = load double, ptr @g.0
  call i32 (ptr, ...) @printf(ptr @fmt_num, double %t2)
  ret i32 0
}
)IR";
  CHECK_EQ(r.ir, expected);
}

TEST(emitter_golden_function_and_call) {
  const auto r = emitSource(
      "fn add(a, b) {\n"
      "  return a + b;\n"
      "}\n"
      "print add(2, 3.5);\n");
  const std::string expected = R"IR(; 由 mini-compiler 前端生成（P2-2 子集：double / bool + 函数，无字符串）
target triple = "x86_64-pc-windows-msvc"
@fmt_num = private unnamed_addr constant [4 x i8] c"%g\0A\00"
@fmt_bool = private unnamed_addr constant [4 x i8] c"%s\0A\00"
@str_true = private unnamed_addr constant [5 x i8] c"true\00"
@str_false = private unnamed_addr constant [6 x i8] c"false\00"
declare i32 @printf(ptr, ...)

define i32 @main() {
entry:
  %t0 = call double @fn.add(double 2.0, double 3.5)
  call i32 (ptr, ...) @printf(ptr @fmt_num, double %t0)
  ret i32 0
}

define double @fn.add(double %arg0, double %arg1) {
entry:
  %v.0 = alloca double
  store double %arg0, ptr %v.0
  %v.1 = alloca double
  store double %arg1, ptr %v.1
  %t1 = load double, ptr %v.0
  %t2 = load double, ptr %v.1
  %t3 = fadd double %t1, %t2
  ret double %t3
}
)IR";
  CHECK_EQ(r.ir, expected);
}

TEST(emitter_functions_recursion_and_branch_returns) {
  const auto r = emitSource(
      "fn fib(n) {\n"
      "  if (n < 2) { return n; }\n"
      "  return fib(n - 1) + fib(n - 2);\n"
      "}\n"
      "fn sign(x) {\n"
      "  if (x > 0) { return 1; } else { return -1; }\n"
      "}\n"
      "fn fact(n) {\n"
      "  let r = 1;\n"
      "  while (n > 1) { r = r * n; n = n - 1; }\n"
      "  return r;\n"
      "}\n"
      "print fib(10);\n"
      "print sign(2);\n"
      "print fact(6);\n");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "define double @fn.fib(double %arg0)"));
  CHECK_TRUE(contains(r.ir, "define double @fn.sign(double %arg0)"));
  CHECK_TRUE(contains(r.ir, "define double @fn.fact(double %arg0)"));
  CHECK_TRUE(contains(r.ir, "call double @fn.fib("));
  CHECK_TRUE(contains(r.ir, "while.cond."));
  CHECK_TRUE(contains(r.ir, "ret double"));

  // 两个分支都 return 时，不应生成不可达的 if.end 块
  const auto bothReturn = emitSource(
      "fn sign(x) { if (x > 0) { return 1; } else { return -1; } }\n"
      "print sign(1);\n");
  CHECK_TRUE(bothReturn.ir.size() > 0);
  CHECK_TRUE(bothReturn.err.empty());
  CHECK_FALSE(contains(bothReturn.ir, "if.end."));
}

TEST(emitter_function_reads_global) {
  const auto r = emitSource(
      "let g = 2;\n"
      "fn scale(x) { return x * g; }\n"
      "print scale(3);\n");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "@g.0 = internal global double 0.0"));
  CHECK_TRUE(contains(r.ir, "define double @fn.scale(double %arg0)"));
  CHECK_TRUE(contains(r.ir, "load double, ptr @g.0"));
}

TEST(emitter_control_flow_and_local_allocas) {
  const auto r = emitSource(
      "let i = 0;\n"
      "if (i < 3) { let local = 1; i = local; } else { i = 2; }\n"
      "while (i < 3) { i = i + 1; }\n"
      "print i;\n");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "@g.0 = internal global double 0.0"));
  CHECK_TRUE(contains(r.ir, "%v.0 = alloca double"));
  CHECK_TRUE(contains(r.ir, "fcmp olt double"));
  CHECK_TRUE(contains(r.ir, "if.then."));
  CHECK_TRUE(contains(r.ir, "if.else."));
  CHECK_TRUE(contains(r.ir, "if.end."));
  CHECK_TRUE(contains(r.ir, "while.cond."));
  CHECK_TRUE(contains(r.ir, "while.body."));
  CHECK_TRUE(contains(r.ir, "while.end."));
  CHECK_TRUE(contains(r.ir, "ret i32 0"));

  // alloca 应放在 entry 块头部（早于第一个分支 / store）
  const std::size_t entry = r.ir.find("entry:");
  const std::size_t allocaPos = r.ir.find("%v.0 = alloca double");
  const std::size_t branchPos = r.ir.find("br i1");
  CHECK_TRUE(entry != std::string::npos);
  CHECK_TRUE(allocaPos != std::string::npos);
  CHECK_TRUE(branchPos != std::string::npos);
  CHECK_TRUE(entry < allocaPos);
  CHECK_TRUE(allocaPos < branchPos);
}

TEST(emitter_short_circuit_and_ternary_phi) {
  const auto r = emitSource(
      "let flag = true;\n"
      "print false && (1 / 0.0 == 0.0);\n"
      "print flag ? 1 : 2;\n");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "and.rhs."));
  CHECK_TRUE(contains(r.ir, "and.end."));
  CHECK_TRUE(contains(r.ir, "phi i1"));
  CHECK_TRUE(contains(r.ir, "cond.then."));
  CHECK_TRUE(contains(r.ir, "cond.else."));
  CHECK_TRUE(contains(r.ir, "cond.end."));
  CHECK_TRUE(contains(r.ir, "phi double"));
  CHECK_TRUE(contains(r.ir, "fcmp oeq"));
  CHECK_TRUE(contains(r.ir, "fdiv double"));
  CHECK_TRUE(contains(r.ir, "select i1"));
  CHECK_TRUE(contains(r.ir, "@str_true"));
  CHECK_TRUE(contains(r.ir, "@fmt_bool"));
  CHECK_TRUE(contains(r.ir, "@fmt_num"));
}

TEST(emitter_bool_operators_and_or_short_circuit) {
  const auto r = emitSource(
      "print true == false;\n"
      "print !true;\n"
      "print true || false;\n");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "icmp eq i1"));
  CHECK_TRUE(contains(r.ir, "xor i1"));
  CHECK_TRUE(contains(r.ir, "or.rhs."));
  CHECK_TRUE(contains(r.ir, "or.end."));
  CHECK_TRUE(contains(r.ir, "phi i1"));
}

TEST(emitter_empty_program) {
  const auto r = emitSource("");
  CHECK_TRUE(r.ir.size() > 0);
  CHECK_TRUE(r.err.empty());
  CHECK_TRUE(contains(r.ir, "define i32 @main()"));
  CHECK_TRUE(contains(r.ir, "ret i32 0"));
}

TEST(emitter_rejects_unsupported_constructs_and_types) {
  struct Case {
    const char* source;
    const char* needle;
  };
  const Case cases[] = {
      {"print \"hi\";", "暂不支持字符串"},
      {"print nil;", "暂不支持 nil"},
      {"fn f() {}", "所有路径都有 return"},
      {"fn f(x) { if (x > 0) { return 1; } }", "所有路径都有 return"},
      {"fn f() { return true; } print f();", "return 的值为 number"},
      {"fn f(a) { return a; } print f(true);", "参数必须是 number"},
      {"print 1 + true;", "需要两个 number"},
      {"print 1 && true;", "需要 bool 操作数"},
      {"if (1) { }", "if 条件 必须是 bool"},
      {"while (1) { }", "while 条件 必须是 bool"},
      {"let x = 1; x = true;", "赋值类型不匹配"},
      {"print 1 & 3;", "暂不支持位运算"},
      {"print ~1;", "暂不支持位运算 '~'"},
      {"print true ? 2 : false;", "三目两个分支类型不一致"},
      {"print 1 == true;", "相等比较需要同类型操作数"},
      {"print y;", "未定义变量"},
  };
  for (const auto& c : cases) {
    const auto r = emitSource(c.source);
    CHECK_TRUE(r.ir.empty());
    CHECK_TRUE(contains(r.err, c.needle));
  }
}
