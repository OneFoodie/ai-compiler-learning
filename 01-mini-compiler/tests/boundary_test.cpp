#include <iostream>
#include <sstream>
#include <string>

#include "mini/compiler.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "mini/token.h"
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
        result.exitCode = (vmResult == mini::InterpretResult::OK) ? 0 : 2;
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

bool hasMessageContaining(const mini::DiagnosticSink& diags,
                          const std::string& needle) {
  for (const auto& d : diags.diagnostics()) {
    if (d.message.find(needle) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

// ---------- 词法：临界与异常 ----------

TEST(boundary_lexer_literals_positions_and_errors) {
  // 空源码只有 EOF
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("", diags);
    CHECK_FALSE(diags.hasErrors());
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(1));
    CHECK_TRUE(tokens[0].type == mini::TokenType::END_OF_FILE);
    CHECK_EQ(tokens[0].line, 1);
    CHECK_EQ(tokens[0].col, 1);
  }
  // 只有注释且末尾无换行
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("// comment only", diags);
    CHECK_FALSE(diags.hasErrors());
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(1));
  }
  // CRLF 下的行列号
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("let x = 1;\r\nprint x;\r\n", diags);
    CHECK_FALSE(diags.hasErrors());
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(9));
    CHECK_TRUE(tokens[5].type == mini::TokenType::PRINT);
    CHECK_EQ(tokens[5].line, 2);
    CHECK_EQ(tokens[5].col, 1);
  }
  // 数字与十六进制临界值
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("0 0.0 12.34 0x0 0xffffffff", diags);
    CHECK_FALSE(diags.hasErrors());
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(6));
    CHECK_EQ(std::get<double>(tokens[0].literal), 0.0);
    CHECK_EQ(std::get<double>(tokens[1].literal), 0.0);
    CHECK_EQ(std::get<double>(tokens[2].literal), 12.34);
    CHECK_EQ(std::get<double>(tokens[3].literal), 0.0);
    CHECK_EQ(std::get<double>(tokens[4].literal), 4294967295.0);
  }
  // `12.` 只报一次错，仍产出 12
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("12.", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_EQ(diags.diagnostics().size(), static_cast<std::size_t>(1));
    CHECK_EQ(diags.diagnostics()[0].col, 3);
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(2));
    CHECK_EQ(std::get<double>(tokens[0].literal), 12.0);
  }
  // 空字符串与全部转义
  {
    mini::DiagnosticSink diags;
    const auto tokens = mini::tokenize("\"\" \"a\\tb\\nc\\\"d\\\\\"", diags);
    CHECK_FALSE(diags.hasErrors());
    CHECK_EQ(tokens.size(), static_cast<std::size_t>(3));
    CHECK_EQ(std::get<std::string>(tokens[0].literal), std::string(""));
    CHECK_EQ(std::get<std::string>(tokens[1].literal),
             std::string("a\tb\nc\"d\\"));
  }
  // 字符串内换行：未闭合，位置指向起始引号
  {
    mini::DiagnosticSink diags;
    mini::tokenize("let s = \"abc\nprint s;", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_EQ(diags.diagnostics()[0].line, 1);
    CHECK_EQ(diags.diagnostics()[0].col, 9);
    CHECK_TRUE(hasMessageContaining(diags, "未闭合字符串"));
  }
  // 非法字符 / 未知转义 / 非法十六进制
  {
    mini::DiagnosticSink diags;
    mini::tokenize("$ \"a\\q\" 0x", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_EQ(diags.diagnostics().size(), static_cast<std::size_t>(3));
    CHECK_TRUE(hasMessageContaining(diags, "非法字符"));
    CHECK_TRUE(hasMessageContaining(diags, "未知转义字符"));
    CHECK_TRUE(hasMessageContaining(diags, "十六进制字面量缺少数字"));
  }
}

// ---------- 数值与打印：临界 ----------

TEST(boundary_number_printing_and_equality) {
  const auto r = runSource(
      "print 999999999999999;\n"
      "print -999999999999999;\n"
      "print 1000000 * 1000000000;\n"
      "print 1.5;\n"
      "print 1 / 3;\n"
      "print 0 == -0;\n"
      "print 1 == 1.0;\n"
      "print \"a\" == \"a\";\n"
      "print 1 == \"1\";\n"
      "print nil == nil;\n"
      "print true == 1;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("999999999999999\n"
                       "-999999999999999\n"
                       "1e+15\n"
                       "1.5\n"
                       "0.333333\n"
                       "true\n"
                       "true\n"
                       "true\n"
                       "false\n"
                       "true\n"
                       "false\n"));
}

// ---------- 位运算与取模：int32 临界值 ----------

TEST(boundary_bitwise_int32_and_shifts) {
  const auto r = runSource(
      "print 2147483647 & 2147483647;\n"
      "print -2147483648 & 2147483647;\n"
      "print -2147483648 & -1;\n"
      "print ~(-2147483648);\n"
      "print 2147483647.9 & 1;\n"
      "print -2147483648.9 & -1;\n"
      "print 1 << 0;\n"
      "print 1 << 31;\n"
      "print 1 << 32;\n"
      "print 1 << 33;\n"
      "print 1 << -1;\n"
      "print -1 >> 31;\n"
      "print -2147483648 >> 31;\n"
      "print -3 >> 1;\n"
      "print 16 >> 32;\n"
      "print 5 % 2;\n"
      "print -5 % 2;\n"
      "print 5 % -2;\n"
      "print -5 % -2;\n"
      "print 5.5 % 2;\n"
      "print 0 % 5;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("2147483647\n"
                       "0\n"
                       "-2147483648\n"
                       "2147483647\n"
                       "1\n"
                       "-2147483648\n"
                       "1\n"
                       "-2147483648\n"
                       "1\n"
                       "2\n"
                       "-2147483648\n"
                       "-1\n"
                       "-1\n"
                       "-2\n"
                       "16\n"
                       "1\n"
                       "-1\n"
                       "1\n"
                       "-1\n"
                       "1.5\n"
                       "0\n"));
}

TEST(boundary_bitwise_range_errors) {
  const char* sources[] = {
      "print 2147483648 & 1;",
      "print -2147483649 | 0;",
      "print ~3000000000;",
      "print 1000000 * 1000000000 * 1000000 & 1;",
      "print 1 << 3000000000;",
  };
  for (const char* source : sources) {
    const auto r = runSource(source);
    CHECK_EQ(r.exitCode, 2);
    CHECK_TRUE(errContains(r, "32 位"));
  }
}

// ---------- 短路、三目：所有分支 ----------

TEST(boundary_logical_short_circuit_and_ternary_branches) {
  const auto r = runSource(
      "let x = 0;\n"
      "print false && (1 / 0 == 0);\n"
      "print true || (1 / 0 == 0);\n"
      "print false && ((x = 1) == 1);\n"
      "print true || ((x = 2) == 2);\n"
      "print x;\n"
      "print false && 1;\n"
      "print true || 1;\n"
      "print false ? (1 / 0) : 42;\n"
      "print true ? 42 : (1 / 0);\n"
      "print true ? false ? 1 : 2 : 3;\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("false\ntrue\nfalse\ntrue\n0\nfalse\ntrue\n42\n42\n2\n"));
}

// ---------- 控制流与函数：全分支与递归局部变量 ----------

TEST(boundary_empty_program_and_whitespace) {
  const auto empty = runSource("");
  CHECK_EQ(empty.exitCode, 0);
  CHECK_EQ(empty.out, std::string(""));

  const auto spaces = runSource("  \n\t // only comment\n");
  CHECK_EQ(spaces.exitCode, 0);
  CHECK_EQ(spaces.out, std::string(""));
}

TEST(boundary_control_flow_and_function_branches) {
  const auto r = runSource(
      "fn classify(n) {\n"
      "  if (n < 0) { return \"neg\"; }\n"
      "  else if (n == 0) { return \"zero\"; }\n"
      "  else { return \"pos\"; }\n"
      "}\n"
      "fn noop() {}\n"
      "fn sumTo(n) {\n"
      "  if (n == 0) { return 0; }\n"
      "  let prev = sumTo(n - 1);\n"
      "  return prev + n;\n"
      "}\n"
      "fn spin(n) {\n"
      "  let i = 0;\n"
      "  while (i < n) { i = i + 1; }\n"
      "  return i;\n"
      "}\n"
      "print classify(-5); print classify(0); print classify(5);\n"
      "print noop();\n"
      "print sumTo(100);\n"
      "while (false) { print \"never\"; }\n"
      "print spin(0); print spin(5);\n"
      "if (false) { print \"no\"; }\n"
      "if (true) { print \"yes\"; } else { print \"no\"; }\n"
      "if (false) { print \"no\"; } else { print \"else\"; }\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.out,
           std::string("neg\nzero\npos\nnil\n5050\n0\n5\nyes\nelse\n"));
}

TEST(boundary_call_depth_limit_exact) {
  const std::string fnDef =
      "fn down(n) { if (n == 0) { return 0; } return 1 + down(n - 1); }\n";

  // main + 255 层函数帧 = 256 帧：允许
  const auto ok = runSource(fnDef + "print down(254);\n");
  CHECK_EQ(ok.exitCode, 0);
  CHECK_EQ(ok.out, std::string("254\n"));

  // 再深一层触发调用栈溢出
  const auto overflow = runSource(fnDef + "print down(255);\n");
  CHECK_EQ(overflow.exitCode, 2);
  CHECK_TRUE(errContains(overflow, "调用栈溢出"));
}

// ---------- 语法与语义错误：所有错误分支 ----------

TEST(boundary_parse_and_semantic_error_branches) {
  struct Case {
    const char* source;
    const char* needle;
  };
  const Case cases[] = {
      {"@", "非法字符"},
      {"print 1", "缺少 ';'"},
      {"let x = 1 print x;", "缺少 ';'"},
      {"let x 1;", "缺少 '='"},
      {"let = 1;", "应为变量名"},
      {"print ;", "期望表达式"},
      {"1 = 2;", "缺少 ';'"},
      {"print (1 + 2;", "缺少 ')'"},
      {"if true { }", "if 后缺少 '('"},
      {"if (true) { print 1;", "缺少 '}'"},
      {"while (true) print 1;", "必须使用 '{ }' 块"},
      {"fn () {}", "应为函数名"},
      {"fn f(1) {}", "应为参数名"},
      {"fn f() print 1;", "必须使用 '{ }' 块"},
      {"else { }", "else 没有匹配的 if"},
      {"fn f() { fn g() {} }", "函数只能在顶层声明"},
      {"print f(1, );", "期望表达式"},
      {"print y;", "未定义变量"},
      {"x = 1;", "未定义变量"},
      {"let x = x;", "未定义变量"},
      {"let x = 1; let x = 2;", "重复声明变量"},
      {"{ let a = 1; let a = 2; }", "重复声明变量"},
      {"fn f(a) { let a = 1; return a; }", "重复声明变量"},
      {"fn f(a, a) { return a; }", "重复声明参数"},
      {"fn f() {} fn f() {}", "重复声明函数"},
      {"let f = 1; fn f() {}", "重复声明变量"},
      {"return 1;", "return 只能在函数体内使用"},
      {"print nope();", "未定义函数"},
      {"fn f(a) { return a; } print f();", "需要 1 个参数"},
  };
  for (const auto& c : cases) {
    const auto r = runSource(c.source);
    CHECK_EQ(r.exitCode, 1);
    CHECK_TRUE(errContains(r, c.needle));
  }
}

// ---------- 运行时错误：所有运算分支 ----------

TEST(boundary_runtime_error_branches) {
  struct Case {
    const char* source;
    const char* needle;
  };
  const Case cases[] = {
      {"print -true;", "number"},
      {"print !1;", "bool"},
      {"print ~true;", "number"},
      {"print 1 + true;", "类型不匹配"},
      {"print true + false;", "类型不匹配"},
      {"print \"a\" + 1;", "类型不匹配"},
      {"print 1 - true;", "number"},
      {"print 1 * true;", "number"},
      {"print 1 / true;", "number"},
      {"print 1 % true;", "number"},
      {"print 1 < true;", "number"},
      {"print 1 <= true;", "number"},
      {"print 1 > true;", "number"},
      {"print 1 >= true;", "number"},
      {"print true & 1;", "位运算需要 number"},
      {"print 1 | true;", "位运算需要 number"},
      {"print 1 ^ true;", "位运算需要 number"},
      {"print true << 1;", "位运算需要 number"},
      {"print 1 >> true;", "位运算需要 number"},
      {"print 1 / 0;", "除数"},
      {"print 0 / 0;", "除数"},
      {"print 5 % 0;", "除数"},
      {"print true && 1;", "bool"},
      {"print 1 && true;", "bool"},
      {"print false || 1;", "bool"},
      {"print 1 || false;", "bool"},
      {"if (1) { }", "条件需要 bool"},
      {"while (1) { }", "条件需要 bool"},
      {"print 1 ? 2 : 3;", "条件需要 bool"},
  };
  for (const auto& c : cases) {
    const auto r = runSource(c.source);
    CHECK_EQ(r.exitCode, 2);
    CHECK_TRUE(errContains(r, c.needle));
  }
}
