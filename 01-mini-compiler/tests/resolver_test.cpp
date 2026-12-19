#include <memory>
#include <string>

#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "test_framework.h"

namespace {

std::unique_ptr<mini::Program> resolveSource(const std::string& source,
                                             mini::DiagnosticSink& diags) {
  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) return nullptr;
  auto program = mini::parse(tokens, diags);
  if (!program || diags.hasErrors()) return nullptr;
  mini::resolve(*program, diags);
  return program;
}

bool hasMessageContaining(const mini::DiagnosticSink& diags,
                          const std::string& needle) {
  for (const auto& d : diags.diagnostics()) {
    if (d.message.find(needle) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

TEST(resolver_globals_and_locals) {
  mini::DiagnosticSink diags;
  const auto program = resolveSource(
      "let g = 1;\n"
      "{\n"
      "  let a = g;\n"
      "  let b = a;\n"
      "  print b;\n"
      "}\n"
      "print g;\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->globalCount, 1);
  CHECK_EQ(program->localCount, 2);
  CHECK_EQ(program->globalNames.size(), static_cast<std::size_t>(1));
  CHECK_EQ(program->globalNames[0], std::string("g"));

  const auto& gLet = std::get<mini::LetStmt>(program->statements[0]->node);
  CHECK_TRUE(gLet.isGlobal);
  CHECK_EQ(gLet.slot, 0);

  const auto& block =
      std::get<mini::BlockStmt>(program->statements[1]->node);
  CHECK_EQ(block.statements.size(), static_cast<std::size_t>(3));

  const auto& aLet = std::get<mini::LetStmt>(block.statements[0]->node);
  CHECK_FALSE(aLet.isGlobal);
  CHECK_EQ(aLet.slot, 0);
  const auto& gRef = std::get<mini::VariableExpr>(aLet.initializer->node);
  CHECK_TRUE(gRef.isGlobal);
  CHECK_EQ(gRef.slot, 0);

  const auto& bLet = std::get<mini::LetStmt>(block.statements[1]->node);
  CHECK_FALSE(bLet.isGlobal);
  CHECK_EQ(bLet.slot, 1);
  const auto& aRef = std::get<mini::VariableExpr>(bLet.initializer->node);
  CHECK_FALSE(aRef.isGlobal);
  CHECK_EQ(aRef.slot, 0);

  const auto& innerPrint =
      std::get<mini::PrintStmt>(block.statements[2]->node);
  const auto& bRef = std::get<mini::VariableExpr>(innerPrint.value->node);
  CHECK_FALSE(bRef.isGlobal);
  CHECK_EQ(bRef.slot, 1);

  const auto& outerPrint =
      std::get<mini::PrintStmt>(program->statements[2]->node);
  const auto& gRef2 = std::get<mini::VariableExpr>(outerPrint.value->node);
  CHECK_TRUE(gRef2.isGlobal);
  CHECK_EQ(gRef2.slot, 0);
}

TEST(resolver_shadowing_and_assignment) {
  mini::DiagnosticSink diags;
  const auto program = resolveSource(
      "let x = 1;\n"
      "{\n"
      "  let x = 2;\n"
      "  x = 3;\n"
      "  print x;\n"
      "}\n"
      "print x;\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& block =
      std::get<mini::BlockStmt>(program->statements[1]->node);
  const auto& assignStmt =
      std::get<mini::ExprStmt>(block.statements[1]->node);
  const auto& assign = std::get<mini::AssignExpr>(assignStmt.expr->node);
  CHECK_FALSE(assign.isGlobal);
  CHECK_EQ(assign.slot, 0);

  const auto& innerPrint =
      std::get<mini::PrintStmt>(block.statements[2]->node);
  const auto& innerRef = std::get<mini::VariableExpr>(innerPrint.value->node);
  CHECK_FALSE(innerRef.isGlobal);
  CHECK_EQ(innerRef.slot, 0);

  const auto& outerPrint =
      std::get<mini::PrintStmt>(program->statements[2]->node);
  const auto& outerRef = std::get<mini::VariableExpr>(outerPrint.value->node);
  CHECK_TRUE(outerRef.isGlobal);
  CHECK_EQ(outerRef.slot, 0);
}

TEST(resolver_conditional_and_assignment_expression) {
  mini::DiagnosticSink diags;
  const auto program = resolveSource(
      "let x = 1;\n"
      "print x > 0 ? (x = 2) : x;\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[1]->node);
  const auto& cond = std::get<mini::ConditionalExpr>(printStmt.value->node);
  const auto& condRef =
      std::get<mini::VariableExpr>(
          std::get<mini::BinaryExpr>(cond.condition->node).left->node);
  CHECK_TRUE(condRef.isGlobal);
  CHECK_EQ(condRef.slot, 0);

  const auto& thenGroup =
      std::get<mini::GroupingExpr>(cond.thenBranch->node);
  const auto& thenAssign =
      std::get<mini::AssignExpr>(thenGroup.expr->node);
  CHECK_TRUE(thenAssign.isGlobal);
  CHECK_EQ(thenAssign.slot, 0);

  const auto& elseRef = std::get<mini::VariableExpr>(cond.elseBranch->node);
  CHECK_TRUE(elseRef.isGlobal);
  CHECK_EQ(elseRef.slot, 0);
}

TEST(resolver_function_calls_and_slots) {
  mini::DiagnosticSink diags;
  const auto program = resolveSource(
      "fn add(a, b) { return a + b; }\n"
      "print add(1, 2);\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[0]->node);
  const auto& call = std::get<mini::CallExpr>(printStmt.value->node);
  CHECK_EQ(call.functionIndex, 0);

  CHECK_EQ(program->functions[0].localCount, 2);
  const auto& ret =
      std::get<mini::ReturnStmt>(program->functions[0].body[0]->node);
  const auto& addExpr = std::get<mini::BinaryExpr>(ret.value->node);
  const auto& aRef = std::get<mini::VariableExpr>(addExpr.left->node);
  CHECK_FALSE(aRef.isGlobal);
  CHECK_EQ(aRef.slot, 0);
  const auto& bRef = std::get<mini::VariableExpr>(addExpr.right->node);
  CHECK_FALSE(bRef.isGlobal);
  CHECK_EQ(bRef.slot, 1);
}

TEST(resolver_mutual_recursion_and_forward_call) {
  mini::DiagnosticSink diags;
  const auto program = resolveSource(
      "print isEven(4);\n"
      "fn isEven(n) { if (n == 0) { return true; } return isOdd(n - 1); }\n"
      "fn isOdd(n) { if (n == 0) { return false; } return isEven(n - 1); }\n"
      "fn f() { return g; }\n"
      "let g = 1;\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[0]->node);
  CHECK_EQ(std::get<mini::CallExpr>(printStmt.value->node).functionIndex, 0);

  const auto& isEven = program->functions[0];
  CHECK_EQ(isEven.localCount, 1);
  const auto& ret =
      std::get<mini::ReturnStmt>(isEven.body[1]->node);
  CHECK_EQ(std::get<mini::CallExpr>(ret.value->node).functionIndex, 1);

  // 函数体可引用顶层全局变量（即使声明在其后）
  const auto& gRet =
      std::get<mini::ReturnStmt>(program->functions[2].body[0]->node);
  const auto& gRef = std::get<mini::VariableExpr>(gRet.value->node);
  CHECK_TRUE(gRef.isGlobal);
  CHECK_EQ(gRef.slot, 0);
}

TEST(resolver_function_errors) {
  {
    mini::DiagnosticSink diags;
    resolveSource("print nope(1);", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "未定义函数 'nope'"));
  }
  {
    mini::DiagnosticSink diags;
    resolveSource("fn f(a) { return a; } print f();", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "需要 1 个参数"));
  }
  {
    mini::DiagnosticSink diags;
    resolveSource("return 1;", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "return 只能在函数体内使用"));
  }
  {
    mini::DiagnosticSink diags;
    resolveSource("fn f() { return 1; } fn f() { return 2; }", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "重复声明函数 'f'"));
  }
  {
    mini::DiagnosticSink diags;
    resolveSource("let f = 1; fn f() { return 2; }", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "重复声明变量 'f'"));
  }
  {
    mini::DiagnosticSink diags;
    resolveSource("fn f(a, a) { return a; }", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "重复声明参数 'a'"));
  }
}

TEST(resolver_reports_undefined_variables) {
  mini::DiagnosticSink diags1;
  resolveSource("print y;", diags1);
  CHECK_TRUE(diags1.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags1, "未定义变量 'y'"));

  mini::DiagnosticSink diags2;
  resolveSource("z = 1;", diags2);
  CHECK_TRUE(diags2.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags2, "未定义变量 'z'"));
}

TEST(resolver_reports_duplicate_declarations) {
  mini::DiagnosticSink diags1;
  resolveSource("let x = 1; let x = 2;", diags1);
  CHECK_TRUE(diags1.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags1, "重复声明变量 'x'"));

  mini::DiagnosticSink diags2;
  resolveSource("{ let a = 1; let a = 2; }", diags2);
  CHECK_TRUE(diags2.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags2, "重复声明变量 'a'"));
}

TEST(resolver_initializer_does_not_see_itself) {
  mini::DiagnosticSink diags;
  resolveSource("let x = x;", diags);
  CHECK_TRUE(diags.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags, "未定义变量 'x'"));
}
