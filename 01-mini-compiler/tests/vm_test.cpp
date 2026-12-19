#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "mini/compiler.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "mini/vm.h"
#include "test_framework.h"

namespace {

struct RunResult {
  int exitCode = 0;
  std::string out;
  std::string err;
};

RunResult runSource(const std::string& source) {
  RunResult result;
  mini::DiagnosticSink diags;

  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) {
    result.exitCode = 1;
  } else {
    const auto program = mini::parse(tokens, diags);
    if (!program || diags.hasErrors()) {
      result.exitCode = 1;
    } else {
      mini::resolve(*program, diags);
      if (diags.hasErrors()) {
        result.exitCode = 1;
      } else {
        const mini::Module module = mini::compile(*program);
        std::ostringstream captured;
        std::streambuf* oldBuffer = std::cout.rdbuf(captured.rdbuf());
        const mini::InterpretResult vmResult = mini::run(module, diags);
        std::cout.rdbuf(oldBuffer);
        result.out = captured.str();
        result.exitCode =
            (vmResult == mini::InterpretResult::OK) ? 0 : 2;
      }
    }
  }

  std::ostringstream errStream;
  diags.printTo(errStream);
  result.err = errStream.str();
  return result;
}

bool errContains(const RunResult& result, const std::string& needle) {
  return result.err.find(needle) != std::string::npos;
}

}  // namespace

TEST(vm_let_assign_and_arithmetic) {
  const auto r = runSource("let x = 2; x = x * 3 + 1; print x;");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("7\n"));
}

TEST(vm_prints_all_value_types) {
  const auto r = runSource(
      "let s = \"hi\"; let b = true; print s; print b; print nil; print 3.5;");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("hi\ntrue\nnil\n3.5\n"));
}

TEST(vm_block_scope_and_shadowing) {
  const auto r =
      runSource("let x = 1; { let x = 2; x = 3; print x; } print x;");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("3\n1\n"));
}

TEST(vm_comparisons_and_equality) {
  const auto r = runSource(
      "print 1 < 2; print 2 <= 2; print 3 > 4; print 3 >= 3;\n"
      "print 1 == 1; print 1 != 2; print 1 == true; print \"a\" == \"a\";");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("true\ntrue\nfalse\ntrue\ntrue\ntrue\nfalse\ntrue\n"));
}

TEST(vm_logical_short_circuit) {
  const auto r = runSource(
      "print false && (1 / 0 == 0);\n"
      "print true || (1 / 0 == 0);\n"
      "print true && false;\n"
      "print false || true;\n"
      "print !false;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("false\ntrue\nfalse\ntrue\ntrue\n"));
}

TEST(vm_modulo_and_bitwise_operators) {
  const auto r = runSource(
      "print 7 % 4;\n"
      "print -7 % 4;\n"
      "print 6 & 3;\n"
      "print 6 | 3;\n"
      "print 6 ^ 3;\n"
      "print ~0;\n"
      "print 1 << 4;\n"
      "print 16 >> 2;\n"
      "print -16 >> 2;\n"
      "print 1 + 2 % 3 << 1;\n"
      "print 5.9 & 3;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("3\n-3\n2\n7\n5\n-1\n16\n4\n-4\n6\n1\n"));
}

TEST(vm_string_concatenation) {
  const auto r = runSource(
      "let s = \"mini\" + \" \" + \"compiler\";\n"
      "print s;\n"
      "print \"a\" + s;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("mini compiler\namini compiler\n"));

  const auto typeError = runSource("print \"a\" + 1;");
  CHECK_EQ(typeError.exitCode, 2);
  CHECK_TRUE(errContains(typeError, "类型不匹配"));
}

TEST(vm_ternary_short_circuit_and_assignment_expression) {
  const auto r = runSource(
      "let x = 0;\n"
      "print x = 5;\n"
      "print x;\n"
      "let a = 0; let b = 0;\n"
      "a = b = 7;\n"
      "print a; print b;\n"
      "print (x = 10) + 1;\n"
      "print x;\n"
      "print true ? 1 : (1 / 0);\n"
      "print false ? (1 / 0) : 2;\n"
      "print true ? (a = 1) : (a = 2);\n"
      "print a;\n"
      "print false ? 1 : true ? 2 : 3;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("5\n5\n7\n7\n11\n10\n1\n2\n1\n1\n2\n"));
}

TEST(vm_new_expression_runtime_errors) {
  const auto modZero = runSource("print 5 % 0;");
  CHECK_EQ(modZero.exitCode, 2);
  CHECK_TRUE(errContains(modZero, "除数"));

  const auto condType = runSource("print 1 ? 2 : 3;");
  CHECK_EQ(condType.exitCode, 2);
  CHECK_TRUE(errContains(condType, "条件需要 bool"));

  const auto bitType = runSource("print true & 1;");
  CHECK_EQ(bitType.exitCode, 2);
  CHECK_TRUE(errContains(bitType, "位运算需要 number"));

  const auto bitRange = runSource("print 3000000000 & 1;");
  CHECK_EQ(bitRange.exitCode, 2);
  CHECK_TRUE(errContains(bitRange, "32 位"));
}

TEST(vm_if_else_and_else_if) {
  const auto r = runSource(
      "let x = 2;\n"
      "if (x == 1) { print \"one\"; } else if (x == 2) { print \"two\"; } "
      "else { print \"other\"; }\n"
      "if (x > 5) { print \"big\"; }\n"
      "print \"done\";\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("two\ndone\n"));
}

TEST(vm_while_sum) {
  const auto r = runSource(
      "let sum = 0;\n"
      "let i = 1;\n"
      "while (i <= 10) { sum = sum + i; i = i + 1; }\n"
      "print sum;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("55\n"));
}

TEST(vm_functions_and_implicit_nil) {
  const auto r = runSource(
      "fn add(a, b) { return a + b; }\n"
      "fn noReturn() { print 1; }\n"
      "print add(2, 3.5);\n"
      "print noReturn();\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("5.5\n1\nnil\n"));
}

TEST(vm_recursion_fib_and_fact) {
  const auto r = runSource(
      "fn fib(n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }\n"
      "print fib(10);\n"
      "fn fact(n) { let r = 1; while (n > 1) { r = r * n; n = n - 1; } "
      "return r; }\n"
      "print fact(6);\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("55\n720\n"));
}

TEST(vm_mutual_recursion_and_forward_call) {
  const auto r = runSource(
      "print isEven(4);\n"
      "print isOdd(5);\n"
      "fn isEven(n) { if (n == 0) { return true; } return isOdd(n - 1); }\n"
      "fn isOdd(n) { if (n == 0) { return false; } return isEven(n - 1); }\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("true\ntrue\n"));
}

TEST(vm_function_scope_and_call_in_expression) {
  const auto r = runSource(
      "let x = 10;\n"
      "fn f(x) { let y = x + 1; { let x = 100; y = y + x; } return y; }\n"
      "print f(1);\n"
      "print x;\n"
      "fn twice(v) { return v * 2; }\n"
      "print 1 + twice(3) * 2;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("102\n10\n13\n"));
}

TEST(vm_return_exits_loop_early) {
  const auto r = runSource(
      "fn findFirst(n) {\n"
      "  let i = 0;\n"
      "  while (i < n) { if (i == 3) { return i; } i = i + 1; }\n"
      "  return -1;\n"
      "}\n"
      "print findFirst(10);\n"
      "print findFirst(2);\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, std::string("3\n-1\n"));
}

TEST(vm_runtime_error_includes_call_stack) {
  const auto r = runSource(
      "fn inner(x) { return x + true; }\n"
      "fn outer(y) { return inner(y); }\n"
      "print outer(1);\n");
  CHECK_EQ(r.exitCode, 2);
  CHECK_TRUE(errContains(r, "类型不匹配"));
  const std::size_t posInner = r.err.find("at inner");
  const std::size_t posOuter = r.err.find("at outer");
  const std::size_t posMain = r.err.find("at main");
  CHECK_TRUE(posInner != std::string::npos);
  CHECK_TRUE(posOuter != std::string::npos);
  CHECK_TRUE(posMain != std::string::npos);
  CHECK_TRUE(posInner < posOuter);
  CHECK_TRUE(posOuter < posMain);
}

TEST(vm_call_stack_overflow) {
  const auto r = runSource(
      "fn loop(n) { return loop(n + 1); }\n"
      "print loop(0);\n");
  CHECK_EQ(r.exitCode, 2);
  CHECK_TRUE(errContains(r, "调用栈溢出"));
}

TEST(vm_stress_program_matches_expected_output) {
  std::ifstream in(std::string(MINI_SOURCE_DIR) + "/examples/stress.mini",
                   std::ios::binary);
  CHECK_TRUE(in.good());
  std::ostringstream source;
  source << in.rdbuf();

  const auto r = runSource(source.str());
  const std::string expected =
      "21\n"
      "true\n"
      "false\n"
      "0\n"
      "8\n"
      "31\n"
      "3628800\n"
      "610\n"
      "61\n"
      "97\n"
      "-306\n"
      "EOEO\n"
      "false\n"
      "true\n"
      "0\n"
      "6\n"
      "5\n"
      "lucky\n"
      "5\n"
      "10\n"
      "100\n"
      "28\n"
      "-3\n"
      "-4\n"
      "0\n"
      "15\n"
      "1027\n"
      "255\n"
      "871\n"
      "178\n"
      "115\n";
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out, expected);
}

TEST(vm_runtime_errors) {
  const auto divideByZero = runSource("print 1 / 0;");
  CHECK_EQ(divideByZero.exitCode, 2);
  CHECK_TRUE(errContains(divideByZero, "除数"));
  CHECK_TRUE(errContains(divideByZero, ":1:"));

  const auto typeError = runSource("print 1 + true;");
  CHECK_EQ(typeError.exitCode, 2);
  CHECK_TRUE(errContains(typeError, "类型不匹配"));

  const auto logicalTypeError = runSource("print true && 1;");
  CHECK_EQ(logicalTypeError.exitCode, 2);
  CHECK_TRUE(errContains(logicalTypeError, "bool"));

  const auto notTypeError = runSource("print !1;");
  CHECK_EQ(notTypeError.exitCode, 2);
  CHECK_TRUE(errContains(notTypeError, "bool"));
}

TEST(vm_compile_errors_surface_before_execution) {
  const auto undefinedVar = runSource("print y;");
  CHECK_EQ(undefinedVar.exitCode, 1);
  CHECK_TRUE(errContains(undefinedVar, "未定义变量 'y'"));
  CHECK_EQ(undefinedVar.out, std::string(""));

  const auto duplicate = runSource("let x = 1; let x = 2;");
  CHECK_EQ(duplicate.exitCode, 1);
  CHECK_TRUE(errContains(duplicate, "重复声明变量 'x'"));

  const auto syntax = runSource("let x = ;");
  CHECK_EQ(syntax.exitCode, 1);
  CHECK_TRUE(errContains(syntax, "期望表达式"));

  const auto lexical = runSource("@");
  CHECK_EQ(lexical.exitCode, 1);
  CHECK_TRUE(errContains(lexical, "非法字符"));
}
