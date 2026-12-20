#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "mini/c_type.h"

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

enum class UnaryOp { NEGATE, NOT, BITWISE_NOT, ADDRESS_OF, DEREF };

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

// C 前端：按具体数值类型区分的字面量节点（各自保存对应宽度的值）
template <typename T, CTypeKind K>
struct TypedLiteralExpr {
  T value{};
  int line = 0;
  int col = 0;
  static constexpr CTypeKind literalKind = K;
};

using IntLiteralExpr = TypedLiteralExpr<int32_t, CTypeKind::Int>;
using UIntLiteralExpr = TypedLiteralExpr<uint32_t, CTypeKind::UInt>;
using LongLiteralExpr = TypedLiteralExpr<int32_t, CTypeKind::Long>;
using ULongLiteralExpr = TypedLiteralExpr<uint32_t, CTypeKind::ULong>;
using LongLongLiteralExpr = TypedLiteralExpr<int64_t, CTypeKind::LongLong>;
using ULongLongLiteralExpr = TypedLiteralExpr<uint64_t, CTypeKind::ULongLong>;
using FloatLiteralExpr = TypedLiteralExpr<float, CTypeKind::Float>;
using DoubleLiteralExpr = TypedLiteralExpr<double, CTypeKind::Double>;
using LongDoubleLiteralExpr =
    TypedLiteralExpr<long double, CTypeKind::LongDouble>;

template <typename T>
struct IsTypedLiteralExpr : std::false_type {};
template <typename T, CTypeKind K>
struct IsTypedLiteralExpr<TypedLiteralExpr<T, K>> : std::true_type {};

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
  std::string name;        // 纯迷你语言：简单变量名
  ExprPtr target;          // C 前端：通用左值表达式（为空时走 name 路径）
  ExprPtr value;
  bool isCompound = false;
  BinaryOp compoundOp = BinaryOp::ADD;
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

// C 显式类型转换（如 (int)x）
struct CastExpr {
  ExprPtr operand;
  CType target;
  int line = 0;
  int col = 0;
};

// C 数组下标 a[i]
struct IndexExpr {
  ExprPtr base;
  ExprPtr index;
  int line = 0;
  int col = 0;
};

// C 成员访问 s.m / p->m
struct MemberExpr {
  ExprPtr object;
  bool arrow = false;
  std::string member;
  int line = 0;
  int col = 0;
};

// C 前缀/后缀自增自减
struct IncDecExpr {
  ExprPtr target;
  bool isIncrement = true;
  bool isPrefix = false;
  int line = 0;
  int col = 0;
};

// C sizeof(expr)：操作数类型由类型检查填充
struct SizeofExpr {
  ExprPtr operand;
  CType operandType;
  int line = 0;
  int col = 0;
};

// C 聚合初始化列表 { ... }
struct InitListExpr {
  std::vector<ExprPtr> elements;
  int line = 0;
  int col = 0;
};

struct Expr {
  using Node = std::variant<NumberExpr, IntLiteralExpr, UIntLiteralExpr,
                            LongLiteralExpr, ULongLiteralExpr,
                            LongLongLiteralExpr, ULongLongLiteralExpr,
                            FloatLiteralExpr, DoubleLiteralExpr,
                            LongDoubleLiteralExpr, StringExpr, BoolExpr,
                            NilExpr, VariableExpr, UnaryExpr, BinaryExpr,
                            AssignExpr, ConditionalExpr, CallExpr,
                            GroupingExpr, CastExpr, IndexExpr, MemberExpr,
                            IncDecExpr, SizeofExpr, InitListExpr>;
  Node node;
  // C 前端类型检查结果；纯迷你语言默认为 Unknown
  CType ctype;
  explicit Expr(Node n) : node(std::move(n)) {}
};

template <typename T>
ExprPtr makeExpr(T node) {
  return std::make_unique<Expr>(Expr::Node{std::move(node)});
}

// 若表达式是 C 类型化字面量节点，返回其静态类型
inline bool typedLiteralKind(const Expr::Node& node, CTypeKind& out) {
  return std::visit(
      Overloaded{
          [&out](const auto& n) -> bool {
            using N = std::decay_t<decltype(n)>;
            if constexpr (IsTypedLiteralExpr<N>::value) {
              out = N::literalKind;
              return true;
            } else {
              return false;
            }
          },
      },
      node);
}

// ---------- 语句节点 ----------

struct LetStmt {
  std::string name;
  ExprPtr initializer;
  CType declType;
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

// C 风格 printf(format, args...)：支持前后缀与多参数格式化
struct PrintfStmt {
  ExprPtr format;
  std::vector<ExprPtr> arguments;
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
  using Node = std::variant<LetStmt, PrintStmt, PrintfStmt, ExprStmt,
                            BlockStmt, IfStmt, WhileStmt, ReturnStmt>;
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
  CType returnType;
  std::vector<CType> paramTypes;
  std::vector<StmtPtr> body;
  int line = 0;
  int col = 0;
  // 由 Resolver 填充：包含参数在内的局部槽位总数
  int localCount = 0;
};

struct Program {
  std::vector<FunctionDecl> functions;  // 顶层函数，下标即函数索引
  std::vector<StmtPtr> statements;
  bool isC = false;  // C 风格前端：启用 C 类型语义
  // 由 Resolver 填充
  int localCount = 0;
  int globalCount = 0;
  std::vector<std::string> globalNames;
};

}  // namespace mini
