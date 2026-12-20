#include "mini/Frontend.h"

#include <cctype>
#include <cstdlib>
#include <limits>
#include <sstream>
#include <utility>

namespace mini {

namespace {

class Lexer {
public:
  Lexer(const std::string &source, std::vector<Token> &tokens,
        std::string &error)
      : source(source), tokens(tokens), error(error) {}

  bool run() {
    while (true) {
      skipTrivia();
      if (atEnd()) break;
      if (!scanToken()) return false;
    }
    Token eof;
    eof.kind = TokenKind::Eof;
    eof.line = line;
    eof.col = col;
    tokens.push_back(std::move(eof));
    return true;
  }

private:
  const std::string &source;
  std::vector<Token> &tokens;
  std::string &error;
  size_t pos = 0;
  int line = 1;
  int col = 1;

  bool atEnd() const { return pos >= source.size(); }
  char peek(size_t offset = 0) const {
    return pos + offset < source.size() ? source[pos + offset] : '\0';
  }
  char advance() {
    char c = source[pos++];
    if (c == '\n') {
      ++line;
      col = 1;
    } else {
      ++col;
    }
    return c;
  }
  bool match(char expected) {
    if (peek() != expected) return false;
    advance();
    return true;
  }

  void skipTrivia() {
    while (!atEnd()) {
      char c = peek();
      if (std::isspace(static_cast<unsigned char>(c))) {
        advance();
        continue;
      }
      if (c == '/' && peek(1) == '/') {
        while (!atEnd() && peek() != '\n') advance();
        continue;
      }
      if (c == '/' && peek(1) == '*') {
        advance();
        advance();
        while (!atEnd()) {
          if (peek() == '*' && peek(1) == '/') {
            advance();
            advance();
            break;
          }
          advance();
        }
        continue;
      }
      break;
    }
  }

  bool fail(const std::string &message) {
    error = std::to_string(line) + ":" + std::to_string(col) + ": " + message;
    return false;
  }

  void add(TokenKind kind, int startLine, int startCol, const std::string &text,
           int64_t value = 0) {
    Token token;
    token.kind = kind;
    token.text = text;
    token.intValue = value;
    token.line = startLine;
    token.col = startCol;
    tokens.push_back(std::move(token));
  }

  bool scanToken() {
    int startLine = line;
    int startCol = col;
    char c = advance();

    switch (c) {
    case '(': add(TokenKind::LParen, startLine, startCol, "("); return true;
    case ')': add(TokenKind::RParen, startLine, startCol, ")"); return true;
    case '{': add(TokenKind::LBrace, startLine, startCol, "{"); return true;
    case '}': add(TokenKind::RBrace, startLine, startCol, "}"); return true;
    case ';': add(TokenKind::Semi, startLine, startCol, ";"); return true;
    case ',': add(TokenKind::Comma, startLine, startCol, ","); return true;
    case '+': add(TokenKind::Plus, startLine, startCol, "+"); return true;
    case '-': add(TokenKind::Minus, startLine, startCol, "-"); return true;
    case '*': add(TokenKind::Star, startLine, startCol, "*"); return true;
    case '/': add(TokenKind::Slash, startLine, startCol, "/"); return true;
    case '=':
      if (match('=')) add(TokenKind::Eq, startLine, startCol, "==");
      else add(TokenKind::Assign, startLine, startCol, "=");
      return true;
    case '!':
      if (match('=')) {
        add(TokenKind::Ne, startLine, startCol, "!=");
        return true;
      }
      return fail("unexpected character '!' (use '!=' for not equal)");
    case '<':
      if (match('=')) add(TokenKind::Le, startLine, startCol, "<=");
      else add(TokenKind::Lt, startLine, startCol, "<");
      return true;
    case '>':
      if (match('=')) add(TokenKind::Ge, startLine, startCol, ">=");
      else add(TokenKind::Gt, startLine, startCol, ">");
      return true;
    default:
      break;
    }

    if (std::isdigit(static_cast<unsigned char>(c))) {
      std::string text(1, c);
      while (std::isdigit(static_cast<unsigned char>(peek()))) {
        text.push_back(advance());
      }
      try {
        size_t used = 0;
        unsigned long long parsed = std::stoull(text, &used, 10);
        if (used != text.size()) return fail("invalid integer literal");
        if (parsed > static_cast<unsigned long long>(
                         std::numeric_limits<int32_t>::max())) {
          return fail("integer literal out of i32 range: " + text);
        }
        add(TokenKind::IntLit, startLine, startCol, text,
            static_cast<int64_t>(parsed));
      } catch (...) {
        return fail("invalid integer literal: " + text);
      }
      return true;
    }

    if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
      std::string text(1, c);
      while (std::isalnum(static_cast<unsigned char>(peek())) ||
             peek() == '_') {
        text.push_back(advance());
      }
      if (text == "int") add(TokenKind::KwInt, startLine, startCol, text);
      else if (text == "return")
        add(TokenKind::KwReturn, startLine, startCol, text);
      else if (text == "if") add(TokenKind::KwIf, startLine, startCol, text);
      else if (text == "else")
        add(TokenKind::KwElse, startLine, startCol, text);
      else if (text == "while")
        add(TokenKind::KwWhile, startLine, startCol, text);
      else if (text == "print")
        add(TokenKind::KwPrint, startLine, startCol, text);
      else add(TokenKind::Ident, startLine, startCol, text);
      return true;
    }

    return fail(std::string("unexpected character '") + c + "'");
  }
};

class Parser {
public:
  explicit Parser(std::vector<Token> tokens)
      : tokens(std::move(tokens)) {}

  bool parseModule(ModuleAST &module) {
    while (!check(TokenKind::Eof)) {
      auto function = parseFunction();
      if (!function) return false;
      module.functions.push_back(std::move(*function));
      if (failed) return false;
    }
    return !failed;
  }

private:
  std::vector<Token> tokens;
  size_t current = 0;
  bool failed = false;
  std::string error;

  const Token &peek(size_t offset = 0) const {
    size_t index = current + offset;
    if (index >= tokens.size()) index = tokens.size() - 1;
    return tokens[index];
  }
  bool check(TokenKind kind) const { return peek().kind == kind; }
  const Token &advance() {
    if (!check(TokenKind::Eof)) ++current;
    return tokens[current - 1];
  }
  bool match(TokenKind kind) {
    if (!check(kind)) return false;
    advance();
    return true;
  }

  bool fail(const Token &token, const std::string &message) {
    if (!failed) {
      error = std::to_string(token.line) + ":" + std::to_string(token.col) +
              ": " + message;
    }
    failed = true;
    return false;
  }

  bool expect(TokenKind kind, const char *message) {
    if (check(kind)) {
      advance();
      return true;
    }
    return fail(peek(), message);
  }

  static ExprPtr makeExpr(ExprKind kind, const Token &token) {
    auto expr = std::make_unique<Expr>();
    expr->kind = kind;
    expr->line = token.line;
    expr->col = token.col;
    return expr;
  }

  std::unique_ptr<FunctionAST> parseFunction() {
    if (!expect(TokenKind::KwInt, "expected 'int' before function name"))
      return nullptr;
    if (!check(TokenKind::Ident)) {
      fail(peek(), "expected function name");
      return nullptr;
    }
    Token name = advance();
    auto function = std::make_unique<FunctionAST>();
    function->name = name.text;
    function->line = name.line;
    function->col = name.col;

    if (!expect(TokenKind::LParen, "expected '(' after function name"))
      return nullptr;
    if (!check(TokenKind::RParen)) {
      while (true) {
        if (!expect(TokenKind::KwInt, "expected 'int' parameter type"))
          return nullptr;
        if (!check(TokenKind::Ident)) {
          fail(peek(), "expected parameter name");
          return nullptr;
        }
        function->params.push_back(advance().text);
        if (!match(TokenKind::Comma)) break;
      }
    }
    if (!expect(TokenKind::RParen, "expected ')' after parameters"))
      return nullptr;

    auto body = parseBlock();
    if (!body) return nullptr;
    function->body = std::move(body->body);
    return function;
  }

  StmtPtr parseBlock() {
    Token lbrace = peek();
    if (!expect(TokenKind::LBrace, "expected '{'")) return nullptr;
    auto block = std::make_unique<Stmt>();
    block->kind = StmtKind::Block;
    block->line = lbrace.line;
    block->col = lbrace.col;
    while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
      auto stmt = parseStatement();
      if (!stmt) return nullptr;
      block->body.push_back(std::move(stmt));
    }
    if (!expect(TokenKind::RBrace, "expected '}'")) return nullptr;
    return block;
  }

  StmtPtr parseStatement() {
    if (check(TokenKind::KwInt)) return parseVarDecl();
    if (check(TokenKind::KwIf)) return parseIf();
    if (check(TokenKind::KwWhile)) return parseWhile();
    if (check(TokenKind::KwReturn)) return parseReturn();
    if (check(TokenKind::KwPrint)) return parsePrint();
    if (check(TokenKind::LBrace)) return parseBlock();
    if (check(TokenKind::Ident)) return parseAssign();
    fail(peek(), "expected statement");
    return nullptr;
  }

  ExprPtr parseIntLiteral() {
    Token token = advance();
    auto expr = makeExpr(ExprKind::IntLit, token);
    expr->intValue = token.intValue;
    return expr;
  }

  StmtPtr parseVarDecl() {
    Token start = advance();  // int
    if (!check(TokenKind::Ident)) {
      fail(peek(), "expected variable name");
      return nullptr;
    }
    Token name = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::VarDecl;
    stmt->name = name.text;
    stmt->line = start.line;
    stmt->col = start.col;
    if (match(TokenKind::Assign)) {
      stmt->expr = parseExpression();
      if (!stmt->expr) return nullptr;
    } else {
      Token zero = start;
      zero.intValue = 0;
      auto expr = makeExpr(ExprKind::IntLit, zero);
      expr->intValue = 0;
      stmt->expr = std::move(expr);
    }
    if (!expect(TokenKind::Semi, "expected ';' after variable declaration"))
      return nullptr;
    return stmt;
  }

  StmtPtr parseAssign() {
    Token name = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::Assign;
    stmt->name = name.text;
    stmt->line = name.line;
    stmt->col = name.col;
    if (!expect(TokenKind::Assign, "expected '=' in assignment"))
      return nullptr;
    stmt->expr = parseExpression();
    if (!stmt->expr) return nullptr;
    if (!expect(TokenKind::Semi, "expected ';' after assignment"))
      return nullptr;
    return stmt;
  }

  StmtPtr parseIf() {
    Token start = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::If;
    stmt->line = start.line;
    stmt->col = start.col;
    if (!expect(TokenKind::LParen, "expected '(' after if")) return nullptr;
    stmt->cond = parseExpression();
    if (!stmt->cond) return nullptr;
    if (!expect(TokenKind::RParen, "expected ')' after if condition"))
      return nullptr;
    stmt->thenStmt = parseBlock();
    if (!stmt->thenStmt) return nullptr;
    if (match(TokenKind::KwElse)) {
      stmt->elseStmt = parseBlock();
      if (!stmt->elseStmt) return nullptr;
    }
    return stmt;
  }

  StmtPtr parseWhile() {
    Token start = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::While;
    stmt->line = start.line;
    stmt->col = start.col;
    if (!expect(TokenKind::LParen, "expected '(' after while")) return nullptr;
    stmt->cond = parseExpression();
    if (!stmt->cond) return nullptr;
    if (!expect(TokenKind::RParen, "expected ')' after while condition"))
      return nullptr;
    stmt->thenStmt = parseBlock();
    if (!stmt->thenStmt) return nullptr;
    return stmt;
  }

  StmtPtr parseReturn() {
    Token start = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::Return;
    stmt->line = start.line;
    stmt->col = start.col;
    stmt->expr = parseExpression();
    if (!stmt->expr) return nullptr;
    if (!expect(TokenKind::Semi, "expected ';' after return")) return nullptr;
    return stmt;
  }

  StmtPtr parsePrint() {
    Token start = advance();
    auto stmt = std::make_unique<Stmt>();
    stmt->kind = StmtKind::Print;
    stmt->line = start.line;
    stmt->col = start.col;
    if (!expect(TokenKind::LParen, "expected '(' after print")) return nullptr;
    stmt->expr = parseExpression();
    if (!stmt->expr) return nullptr;
    if (!expect(TokenKind::RParen, "expected ')' after print argument"))
      return nullptr;
    if (!expect(TokenKind::Semi, "expected ';' after print")) return nullptr;
    return stmt;
  }

  ExprPtr makeBinary(Token opToken, ExprPtr lhs, ExprPtr rhs) {
    auto expr = makeExpr(ExprKind::Binary, opToken);
    expr->name = opToken.text;
    expr->operands.push_back(std::move(lhs));
    expr->operands.push_back(std::move(rhs));
    return expr;
  }

  ExprPtr parseExpression() { return parseComparison(); }

  ExprPtr parseComparison() {
    auto lhs = parseAdditive();
    if (!lhs) return nullptr;
    while (check(TokenKind::Eq) || check(TokenKind::Ne) ||
           check(TokenKind::Lt) || check(TokenKind::Le) ||
           check(TokenKind::Gt) || check(TokenKind::Ge)) {
      Token op = advance();
      auto rhs = parseAdditive();
      if (!rhs) return nullptr;
      lhs = makeBinary(op, std::move(lhs), std::move(rhs));
    }
    return lhs;
  }

  ExprPtr parseAdditive() {
    auto lhs = parseMultiplicative();
    if (!lhs) return nullptr;
    while (check(TokenKind::Plus) || check(TokenKind::Minus)) {
      Token op = advance();
      auto rhs = parseMultiplicative();
      if (!rhs) return nullptr;
      lhs = makeBinary(op, std::move(lhs), std::move(rhs));
    }
    return lhs;
  }

  ExprPtr parseMultiplicative() {
    auto lhs = parseUnary();
    if (!lhs) return nullptr;
    while (check(TokenKind::Star) || check(TokenKind::Slash)) {
      Token op = advance();
      auto rhs = parseUnary();
      if (!rhs) return nullptr;
      lhs = makeBinary(op, std::move(lhs), std::move(rhs));
    }
    return lhs;
  }

  ExprPtr parseUnary() {
    if (check(TokenKind::Minus)) {
      Token op = advance();
      auto operand = parseUnary();
      if (!operand) return nullptr;
      auto expr = makeExpr(ExprKind::Unary, op);
      expr->name = "-";
      expr->operands.push_back(std::move(operand));
      return expr;
    }
    return parsePrimary();
  }

  ExprPtr parsePrimary() {
    if (check(TokenKind::IntLit)) return parseIntLiteral();
    if (check(TokenKind::LParen)) {
      advance();
      auto expr = parseExpression();
      if (!expr) return nullptr;
      if (!expect(TokenKind::RParen, "expected ')' after expression"))
        return nullptr;
      return expr;
    }
    if (check(TokenKind::Ident)) {
      Token name = advance();
      if (match(TokenKind::LParen)) {
        auto call = makeExpr(ExprKind::Call, name);
        call->name = name.text;
        if (!check(TokenKind::RParen)) {
          while (true) {
            auto arg = parseExpression();
            if (!arg) return nullptr;
            call->operands.push_back(std::move(arg));
            if (!match(TokenKind::Comma)) break;
          }
        }
        if (!expect(TokenKind::RParen, "expected ')' after call arguments"))
          return nullptr;
        return call;
      }
      auto var = makeExpr(ExprKind::Var, name);
      var->name = name.text;
      return var;
    }
    fail(peek(), "expected expression");
    return nullptr;
  }

public:
  const std::string &getError() const { return error; }
};

}  // namespace

bool parseSource(const std::string &source, ModuleAST &module,
                 std::string &error) {
  std::vector<Token> tokens;
  if (!Lexer(source, tokens, error).run()) return false;
  Parser parser(std::move(tokens));
  if (!parser.parseModule(module)) {
    error = parser.getError();
    return false;
  }
  return true;
}

}  // namespace mini
