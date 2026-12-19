#include <memory>
#include <string>
#include <variant>

#include "mini/lexer.h"
#include "mini/parser.h"
#include "test_framework.h"

namespace {

std::unique_ptr<mini::Program> parseSource(const std::string& source,
                                           mini::DiagnosticSink& diags) {
  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) return nullptr;
  return mini::parse(tokens, diags);
}

bool hasMessageContaining(const mini::DiagnosticSink& diags,
                          const std::string& needle) {
  for (const auto& d : diags.diagnostics()) {
    if (d.message.find(needle) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

TEST(parser_let_and_assign) {
  mini::DiagnosticSink diags;
  const auto program = parseSource("let x = 1 + 2 * 3; x = x - 1; print x;",
                                   diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(3));

  const auto& letStmt = std::get<mini::LetStmt>(program->statements[0]->node);
  CHECK_EQ(letStmt.name, std::string("x"));
  const auto& add = std::get<mini::BinaryExpr>(letStmt.initializer->node);
  CHECK_TRUE(add.op == mini::BinaryOp::ADD);
  CHECK_EQ(std::get<mini::NumberExpr>(add.left->node).value, 1.0);
  const auto& mul = std::get<mini::BinaryExpr>(add.right->node);
  CHECK_TRUE(mul.op == mini::BinaryOp::MULTIPLY);
  CHECK_EQ(std::get<mini::NumberExpr>(mul.left->node).value, 2.0);
  CHECK_EQ(std::get<mini::NumberExpr>(mul.right->node).value, 3.0);

  const auto& assignStmt =
      std::get<mini::ExprStmt>(program->statements[1]->node);
  const auto& assign = std::get<mini::AssignExpr>(assignStmt.expr->node);
  CHECK_EQ(assign.name, std::string("x"));
  CHECK_TRUE(std::get<mini::BinaryExpr>(assign.value->node).op ==
             mini::BinaryOp::SUBTRACT);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[2]->node);
  CHECK_TRUE(std::holds_alternative<mini::VariableExpr>(printStmt.value->node));
}

TEST(parser_precedence_and_associativity) {
  mini::DiagnosticSink diags;
  const auto program = parseSource("print 1 - 2 - 3; print a || b && c;", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(2));

  // 1 - 2 - 3 左结合：(1 - 2) - 3
  const auto& firstValue =
      std::get<mini::PrintStmt>(program->statements[0]->node).value;
  const auto& sub = std::get<mini::BinaryExpr>(firstValue->node);
  CHECK_TRUE(sub.op == mini::BinaryOp::SUBTRACT);
  CHECK_TRUE(std::get<mini::BinaryExpr>(sub.left->node).op ==
             mini::BinaryOp::SUBTRACT);
  CHECK_EQ(std::get<mini::NumberExpr>(sub.right->node).value, 3.0);

  // a || b && c：&& 优先于 ||
  const auto& secondValue =
      std::get<mini::PrintStmt>(program->statements[1]->node).value;
  const auto& orExpr = std::get<mini::BinaryExpr>(secondValue->node);
  CHECK_TRUE(orExpr.op == mini::BinaryOp::OR);
  CHECK_TRUE(std::get<mini::BinaryExpr>(orExpr.right->node).op ==
             mini::BinaryOp::AND);
}

TEST(parser_assignment_expression_is_right_associative) {
  mini::DiagnosticSink diags;
  const auto program = parseSource("a = b = 1 + 2; print a = 3;", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& exprStmt =
      std::get<mini::ExprStmt>(program->statements[0]->node);
  const auto& outer = std::get<mini::AssignExpr>(exprStmt.expr->node);
  CHECK_EQ(outer.name, std::string("a"));
  const auto& inner = std::get<mini::AssignExpr>(outer.value->node);
  CHECK_EQ(inner.name, std::string("b"));
  CHECK_TRUE(std::get<mini::BinaryExpr>(inner.value->node).op ==
             mini::BinaryOp::ADD);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[1]->node);
  const auto& inPrint = std::get<mini::AssignExpr>(printStmt.value->node);
  CHECK_EQ(inPrint.name, std::string("a"));
}

TEST(parser_conditional_is_right_associative) {
  mini::DiagnosticSink diags;
  const auto program =
      parseSource("print a || b ? 1 + 2 : c ? 3 : 4;", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  const auto& printStmt =
      std::get<mini::PrintStmt>(program->statements[0]->node);
  const auto& cond = std::get<mini::ConditionalExpr>(printStmt.value->node);
  CHECK_TRUE(std::get<mini::BinaryExpr>(cond.condition->node).op ==
             mini::BinaryOp::OR);
  CHECK_TRUE(std::get<mini::BinaryExpr>(cond.thenBranch->node).op ==
             mini::BinaryOp::ADD);
  const auto& elseCond =
      std::get<mini::ConditionalExpr>(cond.elseBranch->node);
  CHECK_EQ(std::get<mini::NumberExpr>(elseCond.thenBranch->node).value, 3.0);
  CHECK_EQ(std::get<mini::NumberExpr>(elseCond.elseBranch->node).value, 4.0);
}

TEST(parser_bitwise_shift_and_modulo_precedence) {
  mini::DiagnosticSink diags;
  const auto program = parseSource(
      "print 1 + 2 % 3 << 1; print a & b | c ^ d; print ~a;", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);

  // (1 + (2 % 3)) << 1
  const auto& first =
      std::get<mini::PrintStmt>(program->statements[0]->node).value;
  const auto& shift = std::get<mini::BinaryExpr>(first->node);
  CHECK_TRUE(shift.op == mini::BinaryOp::SHIFT_LEFT);
  const auto& add = std::get<mini::BinaryExpr>(shift.left->node);
  CHECK_TRUE(add.op == mini::BinaryOp::ADD);
  CHECK_TRUE(std::get<mini::BinaryExpr>(add.right->node).op ==
             mini::BinaryOp::MODULO);

  // (a & b) | (c ^ d)
  const auto& second =
      std::get<mini::PrintStmt>(program->statements[1]->node).value;
  const auto& orExpr = std::get<mini::BinaryExpr>(second->node);
  CHECK_TRUE(orExpr.op == mini::BinaryOp::BITWISE_OR);
  CHECK_TRUE(std::get<mini::BinaryExpr>(orExpr.left->node).op ==
             mini::BinaryOp::BITWISE_AND);
  CHECK_TRUE(std::get<mini::BinaryExpr>(orExpr.right->node).op ==
             mini::BinaryOp::BITWISE_XOR);

  // ~a
  const auto& third =
      std::get<mini::PrintStmt>(program->statements[2]->node).value;
  const auto& notExpr = std::get<mini::UnaryExpr>(third->node);
  CHECK_TRUE(notExpr.op == mini::UnaryOp::BITWISE_NOT);
}

TEST(parser_block_and_unary) {
  mini::DiagnosticSink diags;
  const auto program = parseSource("{ let x = !true; }", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(1));

  const auto& block =
      std::get<mini::BlockStmt>(program->statements[0]->node);
  CHECK_EQ(block.statements.size(), static_cast<std::size_t>(1));
  const auto& letStmt = std::get<mini::LetStmt>(block.statements[0]->node);
  const auto& unary = std::get<mini::UnaryExpr>(letStmt.initializer->node);
  CHECK_TRUE(unary.op == mini::UnaryOp::NOT);
  CHECK_TRUE(std::holds_alternative<mini::BoolExpr>(unary.operand->node));
}

TEST(parser_error_recovery_continues_next_statement) {
  mini::DiagnosticSink diags;
  const auto program = parseSource("let x = ; print 1;", diags);
  CHECK_TRUE(diags.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags, "期望表达式"));
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(1));
  CHECK_TRUE(std::holds_alternative<mini::PrintStmt>(
      program->statements[0]->node));
}

TEST(parser_if_else_and_while) {
  mini::DiagnosticSink diags;
  const auto program = parseSource(
      "if (x > 0) { print 1; } else if (x == 0) { print 0; } else { print -1; }\n"
      "while (x < 3) { x = x + 1; }\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(2));

  const auto& ifStmt = std::get<mini::IfStmt>(program->statements[0]->node);
  CHECK_TRUE(std::get<mini::BinaryExpr>(ifStmt.condition->node).op ==
             mini::BinaryOp::GREATER);
  CHECK_TRUE(std::holds_alternative<mini::BlockStmt>(ifStmt.thenBranch->node));
  CHECK_TRUE(ifStmt.elseBranch != nullptr);
  CHECK_TRUE(std::holds_alternative<mini::IfStmt>(ifStmt.elseBranch->node));
  const auto& nested = std::get<mini::IfStmt>(ifStmt.elseBranch->node);
  CHECK_TRUE(nested.elseBranch != nullptr);
  CHECK_TRUE(std::holds_alternative<mini::BlockStmt>(nested.elseBranch->node));

  const auto& whileStmt = std::get<mini::WhileStmt>(program->statements[1]->node);
  CHECK_TRUE(std::get<mini::BinaryExpr>(whileStmt.condition->node).op ==
             mini::BinaryOp::LESS);
  CHECK_TRUE(std::holds_alternative<mini::BlockStmt>(whileStmt.body->node));
}

TEST(parser_functions_return_and_calls) {
  mini::DiagnosticSink diags;
  const auto program = parseSource(
      "fn add(a, b) { return a + b; }\n"
      "fn zero() { return 0; }\n"
      "print add(1, zero());\n",
      diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_TRUE(program != nullptr);
  CHECK_EQ(program->functions.size(), static_cast<std::size_t>(2));

  const auto& addFn = program->functions[0];
  CHECK_EQ(addFn.name, std::string("add"));
  CHECK_EQ(addFn.params.size(), static_cast<std::size_t>(2));
  CHECK_EQ(addFn.body.size(), static_cast<std::size_t>(1));
  CHECK_TRUE(std::holds_alternative<mini::ReturnStmt>(addFn.body[0]->node));

  const auto& zeroFn = program->functions[1];
  CHECK_EQ(zeroFn.name, std::string("zero"));
  CHECK_EQ(zeroFn.params.size(), static_cast<std::size_t>(0));

  CHECK_EQ(program->statements.size(), static_cast<std::size_t>(1));
  const auto& printStmt = std::get<mini::PrintStmt>(program->statements[0]->node);
  const auto& call = std::get<mini::CallExpr>(printStmt.value->node);
  CHECK_EQ(call.name, std::string("add"));
  CHECK_EQ(call.arguments.size(), static_cast<std::size_t>(2));
  CHECK_TRUE(std::holds_alternative<mini::CallExpr>(call.arguments[1]->node));
}

TEST(parser_control_flow_syntax_errors) {
  {
    mini::DiagnosticSink diags;
    parseSource("if (true) print 1;", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "必须使用 '{ }' 块"));
  }
  {
    mini::DiagnosticSink diags;
    parseSource("while (true) print 1;", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "必须使用 '{ }' 块"));
  }
  {
    mini::DiagnosticSink diags;
    parseSource("fn f() { fn g() {} }", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "函数只能在顶层声明"));
  }
  {
    mini::DiagnosticSink diags;
    parseSource("else { print 1; }", diags);
    CHECK_TRUE(diags.hasErrors());
    CHECK_TRUE(hasMessageContaining(diags, "else 没有匹配的 if"));
  }
}
