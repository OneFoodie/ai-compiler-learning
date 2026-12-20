#ifndef MINI_FRONTEND_H
#define MINI_FRONTEND_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mini {

enum class TokenKind {
  Eof,
  Ident,
  IntLit,
  KwInt,
  KwReturn,
  KwIf,
  KwElse,
  KwWhile,
  KwPrint,
  LParen,
  RParen,
  LBrace,
  RBrace,
  Semi,
  Comma,
  Assign,
  Plus,
  Minus,
  Star,
  Slash,
  Eq,
  Ne,
  Lt,
  Le,
  Gt,
  Ge
};

struct Token {
  TokenKind kind = TokenKind::Eof;
  std::string text;
  int64_t intValue = 0;
  int line = 1;
  int col = 1;
};

enum class ExprKind { IntLit, Var, Unary, Binary, Call };

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

struct Expr {
  ExprKind kind = ExprKind::IntLit;
  int line = 1;
  int col = 1;
  int64_t intValue = 0;
  std::string name;  // 变量名 / 函数名 / 运算符
  std::vector<ExprPtr> operands;
};

enum class StmtKind { VarDecl, Assign, If, While, Return, Print, Block };

struct Stmt;
using StmtPtr = std::unique_ptr<Stmt>;

struct Stmt {
  StmtKind kind = StmtKind::Block;
  int line = 1;
  int col = 1;
  std::string name;       // VarDecl / Assign
  ExprPtr expr;           // VarDecl 初始化、Assign 值、Return/Print 表达式
  ExprPtr cond;           // If / While 条件
  StmtPtr thenStmt;       // If then / While body
  StmtPtr elseStmt;       // If else
  std::vector<StmtPtr> body;  // Block
};

struct FunctionAST {
  std::string name;
  std::vector<std::string> params;
  std::vector<StmtPtr> body;
  int line = 1;
  int col = 1;
};

struct ModuleAST {
  std::vector<FunctionAST> functions;
};

/// 词法 + 语法分析：C 风格 mini 子集 -> AST。
bool parseSource(const std::string &source, ModuleAST &module,
                 std::string &error);

}  // namespace mini

#endif  // MINI_FRONTEND_H
