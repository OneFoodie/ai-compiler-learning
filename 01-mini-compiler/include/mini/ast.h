#pragma once

#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace mini {

struct Expr;
struct Stmt;
using ExprPtr = std::unique_ptr<Expr>;
using StmtPtr = std::unique_ptr<Stmt>;

// std::visit 辅助：组合多个 lambda 处理 variant
template <typename... Ts>
struct Overloaded : Ts... {
  using Ts::operator()...;
};
template <typename... Ts>
Overloaded(Ts...) -> Overloaded<Ts...>;

enum class UnaryOp { NEGATE, NOT, BITWISE_NOT };

enum class BinaryOp {
  ADD,
  SUBTRACT,
  MULTIPLY,
  DIVIDE,
  MODULO,
  EQUAL,
  NOT_EQUAL,
  GREATER,
  GREATER_EQUAL,
  LESS,
  LESS_EQUAL,
  BITWISE_AND,
  BITWISE_OR,
  BITWISE_XOR,
  SHIFT_LEFT,
  SHIFT_RIGHT,
  AND,
  OR
};

// ---------- 表达式节点 ----------

struct NumberExpr {
  double value = 0.0;
  int line = 0;
  int col = 0;
};

struct StringExpr {
  std::string value;
  int line = 0;
  int col = 0;
};

struct BoolExpr {
  bool value = false;
  int line = 0;
  int col = 0;
};

struct NilExpr {
  int line = 0;
  int col = 0;
};

struct VariableExpr {
  std::string name;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充
  int slot = -1;
  bool isGlobal = false;
};

struct UnaryExpr {
  UnaryOp op = UnaryOp::NEGATE;
  ExprPtr operand;
  int line = 0;
  int col = 0;
};

struct BinaryExpr {
  ExprPtr left;
  BinaryOp op = BinaryOp::ADD;
  ExprPtr right;
  int line = 0;
  int col = 0;
};

struct AssignExpr {
  std::string name;
  ExprPtr value;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充
  int slot = -1;
  bool isGlobal = false;
};

struct ConditionalExpr {
  ExprPtr condition;
  ExprPtr thenBranch;
  ExprPtr elseBranch;
  int line = 0;
  int col = 0;
};

struct CallExpr {
  std::string name;
  std::vector<ExprPtr> arguments;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充
  int functionIndex = -1;
};

struct GroupingExpr {
  ExprPtr expr;
  int line = 0;
  int col = 0;
};

struct Expr {
  using Node = std::variant<NumberExpr, StringExpr, BoolExpr, NilExpr,
                            VariableExpr, UnaryExpr, BinaryExpr, AssignExpr,
                            ConditionalExpr, CallExpr, GroupingExpr>;
  Node node;
  explicit Expr(Node n) : node(std::move(n)) {}
};

template <typename T>
ExprPtr makeExpr(T node) {
  return std::make_unique<Expr>(Expr::Node{std::move(node)});
}

// ---------- 语句节点 ----------

struct LetStmt {
  std::string name;
  ExprPtr initializer;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充
  int slot = -1;
  bool isGlobal = false;
};

struct PrintStmt {
  ExprPtr value;
  int line = 0;
  int col = 0;
};

struct ExprStmt {
  ExprPtr expr;
  int line = 0;
  int col = 0;
};

struct BlockStmt {
  std::vector<StmtPtr> statements;
};

struct IfStmt {
  ExprPtr condition;
  StmtPtr thenBranch;  // 必为 BlockStmt
  StmtPtr elseBranch;  // BlockStmt / IfStmt / nullptr
  int line = 0;
  int col = 0;
};

struct WhileStmt {
  ExprPtr condition;
  StmtPtr body;  // BlockStmt
  int line = 0;
  int col = 0;
};

struct ReturnStmt {
  ExprPtr value;
  int line = 0;
  int col = 0;
};

struct Stmt {
  using Node = std::variant<LetStmt, PrintStmt, ExprStmt, BlockStmt, IfStmt,
                            WhileStmt, ReturnStmt>;
  Node node;
  explicit Stmt(Node n) : node(std::move(n)) {}
};

template <typename T>
StmtPtr makeStmt(T node) {
  return std::make_unique<Stmt>(Stmt::Node{std::move(node)});
}

// ---------- 函数与程序 ----------

struct FunctionDecl {
  std::string name;
  std::vector<std::string> params;
  std::vector<StmtPtr> body;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充：包含参数在内的局部槽位总数
  int localCount = 0;
};

struct Program {
  std::vector<FunctionDecl> functions;  // 顶层函数，下标即函数索引
  std::vector<StmtPtr> statements;
  // 由 Resolver 填充
  int localCount = 0;
  int globalCount = 0;
  std::vector<std::string> globalNames;
};

}  // namespace mini
