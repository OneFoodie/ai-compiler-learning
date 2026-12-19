#include "mini/parser.h"

#include <cstddef>

namespace mini {

namespace {

class Parser {
 public:
  Parser(const std::vector<Token>& tokens, DiagnosticSink& diags)
      : tokens_(tokens), diags_(diags) {}

  std::unique_ptr<Program> parseProgram() {
    auto program = std::make_unique<Program>();
    while (!isAtEnd()) {
      const std::size_t start = current_;
      if (match(TokenType::FN)) {
        FunctionDecl fn;
        if (!parseFunction(fn)) {
          synchronize(start);
          continue;
        }
        program->functions.push_back(std::move(fn));
        continue;
      }
      StmtPtr stmt = parseStatement();
      if (!stmt) {
        synchronize(start);
        continue;
      }
      program->statements.push_back(std::move(stmt));
    }
    return program;
  }

 private:
  const Token& peek() const { return tokens_[current_]; }

  const Token& previous() const { return tokens_[current_ - 1]; }

  const Token& peekNext() const {
    if (current_ + 1 >= tokens_.size()) return tokens_.back();
    return tokens_[current_ + 1];
  }

  bool isAtEnd() const { return peek().type == TokenType::END_OF_FILE; }

  bool check(TokenType type) const {
    if (isAtEnd()) return type == TokenType::END_OF_FILE;
    return peek().type == type;
  }

  const Token& advance() {
    if (!isAtEnd()) ++current_;
    return previous();
  }

  bool match(TokenType type) {
    if (!check(type)) return false;
    advance();
    return true;
  }

  bool consume(TokenType type, const char* message) {
    if (check(type)) {
      advance();
      return true;
    }
    errorAt(peek(), message);
    return false;
  }

  void errorAt(const Token& token, const std::string& message) {
    diags_.error(token.line, token.col, message);
  }

  // 出错后跳过若干 Token，保证至少前进一个，停在下一个语句边界
  void synchronize(std::size_t start) {
    if (current_ == start && !isAtEnd()) advance();
    while (!isAtEnd()) {
      if (previous().type == TokenType::SEMICOLON) return;
      switch (peek().type) {
        case TokenType::LET:
        case TokenType::PRINT:
        case TokenType::LEFT_BRACE:
        case TokenType::RIGHT_BRACE:
        case TokenType::IF:
        case TokenType::WHILE:
        case TokenType::RETURN:
        case TokenType::FN:
          return;
        default:
          break;
      }
      advance();
    }
  }

  // ---------- 语句 ----------

  StmtPtr parseStatement() {
    if (match(TokenType::LET)) return parseLet();
    if (match(TokenType::PRINT)) return parsePrint();
    if (match(TokenType::LEFT_BRACE)) return parseBlock();
    if (match(TokenType::IF)) return parseIf(previous());
    if (match(TokenType::WHILE)) return parseWhile(previous());
    if (match(TokenType::RETURN)) return parseReturn(previous());
    if (check(TokenType::FN)) {
      errorAt(peek(), "函数只能在顶层声明");
      advance();
      return nullptr;
    }
    if (check(TokenType::ELSE)) {
      errorAt(peek(), "else 没有匹配的 if");
      advance();
      return nullptr;
    }
    return parseExprStmt();
  }

  // if (cond) block [else (ifStmt | block)]
  StmtPtr parseIf(const Token& ifToken) {
    if (!consume(TokenType::LEFT_PAREN, "if 后缺少 '('")) return nullptr;
    ExprPtr condition = parseExpression();
    if (!condition) return nullptr;
    if (!consume(TokenType::RIGHT_PAREN, "if 条件缺少 ')'")) return nullptr;
    if (!match(TokenType::LEFT_BRACE)) {
      errorAt(peek(), "if 语句体必须使用 '{ }' 块");
      return nullptr;
    }
    StmtPtr thenBranch = parseBlock();
    if (!thenBranch) return nullptr;

    StmtPtr elseBranch;
    if (match(TokenType::ELSE)) {
      if (match(TokenType::IF)) {
        elseBranch = parseIf(previous());
      } else if (match(TokenType::LEFT_BRACE)) {
        elseBranch = parseBlock();
      } else {
        errorAt(peek(), "else 后应为 '{ }' 块或 if 语句");
        return nullptr;
      }
      if (!elseBranch) return nullptr;
    }

    IfStmt stmt;
    stmt.condition = std::move(condition);
    stmt.thenBranch = std::move(thenBranch);
    stmt.elseBranch = std::move(elseBranch);
    stmt.line = ifToken.line;
    stmt.col = ifToken.col;
    return makeStmt(std::move(stmt));
  }

  // while (cond) block
  StmtPtr parseWhile(const Token& whileToken) {
    if (!consume(TokenType::LEFT_PAREN, "while 后缺少 '('")) return nullptr;
    ExprPtr condition = parseExpression();
    if (!condition) return nullptr;
    if (!consume(TokenType::RIGHT_PAREN, "while 条件缺少 ')'")) return nullptr;
    if (!match(TokenType::LEFT_BRACE)) {
      errorAt(peek(), "while 语句体必须使用 '{ }' 块");
      return nullptr;
    }
    StmtPtr body = parseBlock();
    if (!body) return nullptr;

    WhileStmt stmt;
    stmt.condition = std::move(condition);
    stmt.body = std::move(body);
    stmt.line = whileToken.line;
    stmt.col = whileToken.col;
    return makeStmt(std::move(stmt));
  }

  // return expr;
  StmtPtr parseReturn(const Token& returnToken) {
    ExprPtr value = parseExpression();
    if (!value) return nullptr;
    if (!consume(TokenType::SEMICOLON, "return 语句末尾缺少 ';'")) return nullptr;

    ReturnStmt stmt;
    stmt.value = std::move(value);
    stmt.line = returnToken.line;
    stmt.col = returnToken.col;
    return makeStmt(std::move(stmt));
  }

  // 顶层函数声明：fn IDENT "(" [params] ")" block
  bool parseFunction(FunctionDecl& out) {
    if (!consume(TokenType::IDENTIFIER, "fn 后应为函数名")) return false;
    const Token name = previous();
    out.name = name.lexeme;
    out.line = name.line;
    out.col = name.col;
    if (!consume(TokenType::LEFT_PAREN, "函数名后缺少 '('")) return false;
    if (!check(TokenType::RIGHT_PAREN)) {
      do {
        if (!consume(TokenType::IDENTIFIER, "参数列表中应为参数名")) {
          return false;
        }
        out.params.push_back(previous().lexeme);
      } while (match(TokenType::COMMA));
    }
    if (!consume(TokenType::RIGHT_PAREN, "参数列表缺少 ')'")) return false;
    if (!match(TokenType::LEFT_BRACE)) {
      errorAt(peek(), "函数体必须使用 '{ }' 块");
      return false;
    }
    StmtPtr block = parseBlock();
    if (!block) return false;
    auto& blockStmt = std::get<BlockStmt>(block->node);
    out.body = std::move(blockStmt.statements);
    return true;
  }

  StmtPtr parseLet() {
    if (!consume(TokenType::IDENTIFIER, "let 后应为变量名")) return nullptr;
    const Token name = previous();
    if (!consume(TokenType::EQUAL, "let 声明的变量必须带初始值（缺少 '='）")) {
      return nullptr;
    }
    ExprPtr initializer = parseExpression();
    if (!initializer) return nullptr;
    if (!consume(TokenType::SEMICOLON, "let 语句末尾缺少 ';'")) return nullptr;

    LetStmt stmt;
    stmt.name = name.lexeme;
    stmt.initializer = std::move(initializer);
    stmt.line = name.line;
    stmt.col = name.col;
    return makeStmt(std::move(stmt));
  }

  StmtPtr parsePrint() {
    const Token keyword = previous();
    ExprPtr value = parseExpression();
    if (!value) return nullptr;
    if (!consume(TokenType::SEMICOLON, "print 语句末尾缺少 ';'")) return nullptr;

    PrintStmt stmt;
    stmt.value = std::move(value);
    stmt.line = keyword.line;
    stmt.col = keyword.col;
    return makeStmt(std::move(stmt));
  }

  StmtPtr parseBlock() {
    BlockStmt block;
    while (!check(TokenType::RIGHT_BRACE) && !isAtEnd()) {
      const std::size_t start = current_;
      StmtPtr stmt = parseStatement();
      if (!stmt) {
        synchronize(start);
        continue;
      }
      block.statements.push_back(std::move(stmt));
    }
    if (!consume(TokenType::RIGHT_BRACE, "代码块缺少 '}'")) return nullptr;
    return makeStmt(std::move(block));
  }

  StmtPtr parseExprStmt() {
    const Token start = peek();
    ExprPtr expr = parseExpression();
    if (!expr) return nullptr;
    if (!consume(TokenType::SEMICOLON, "表达式语句末尾缺少 ';'")) {
      return nullptr;
    }
    ExprStmt stmt;
    stmt.expr = std::move(expr);
    stmt.line = start.line;
    stmt.col = start.col;
    return makeStmt(std::move(stmt));
  }

  // ---------- 表达式 ----------

  ExprPtr parseExpression() { return parseAssignment(); }

  // 赋值表达式（右结合）：IDENT "=" assignment
  ExprPtr parseAssignment() {
    if (check(TokenType::IDENTIFIER) && peekNext().type == TokenType::EQUAL) {
      const Token name = advance();
      advance();  // 消耗 '='
      ExprPtr value = parseAssignment();
      if (!value) return nullptr;
      AssignExpr expr;
      expr.name = name.lexeme;
      expr.value = std::move(value);
      expr.line = name.line;
      expr.col = name.col;
      return makeExpr(std::move(expr));
    }
    return parseConditional();
  }

  // 三目表达式（右结合）：logicOr "?" expr ":" conditional
  ExprPtr parseConditional() {
    ExprPtr condition = parseLogicOr();
    if (!condition) return nullptr;
    if (!match(TokenType::QUESTION)) return condition;
    const Token question = previous();
    ExprPtr thenBranch = parseExpression();
    if (!thenBranch) return nullptr;
    if (!consume(TokenType::COLON, "三目表达式缺少 ':'")) return nullptr;
    ExprPtr elseBranch = parseConditional();
    if (!elseBranch) return nullptr;
    ConditionalExpr expr;
    expr.condition = std::move(condition);
    expr.thenBranch = std::move(thenBranch);
    expr.elseBranch = std::move(elseBranch);
    expr.line = question.line;
    expr.col = question.col;
    return makeExpr(std::move(expr));
  }

  ExprPtr makeBinary(ExprPtr left, BinaryOp op, const Token& opToken,
                     ExprPtr right) {
    BinaryExpr expr;
    expr.left = std::move(left);
    expr.op = op;
    expr.right = std::move(right);
    expr.line = opToken.line;
    expr.col = opToken.col;
    return makeExpr(std::move(expr));
  }

  ExprPtr parseLogicOr() {
    ExprPtr expr = parseLogicAnd();
    if (!expr) return nullptr;
    while (match(TokenType::OR_OR)) {
      const Token op = previous();
      ExprPtr right = parseLogicAnd();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), BinaryOp::OR, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseLogicAnd() {
    ExprPtr expr = parseBitwiseOr();
    if (!expr) return nullptr;
    while (match(TokenType::AND_AND)) {
      const Token op = previous();
      ExprPtr right = parseBitwiseOr();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), BinaryOp::AND, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseBitwiseOr() {
    ExprPtr expr = parseBitwiseXor();
    if (!expr) return nullptr;
    while (match(TokenType::PIPE)) {
      const Token op = previous();
      ExprPtr right = parseBitwiseXor();
      if (!right) return nullptr;
      expr =
          makeBinary(std::move(expr), BinaryOp::BITWISE_OR, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseBitwiseXor() {
    ExprPtr expr = parseBitwiseAnd();
    if (!expr) return nullptr;
    while (match(TokenType::CARET)) {
      const Token op = previous();
      ExprPtr right = parseBitwiseAnd();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), BinaryOp::BITWISE_XOR, op,
                        std::move(right));
    }
    return expr;
  }

  ExprPtr parseBitwiseAnd() {
    ExprPtr expr = parseEquality();
    if (!expr) return nullptr;
    while (match(TokenType::AMPERSAND)) {
      const Token op = previous();
      ExprPtr right = parseEquality();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), BinaryOp::BITWISE_AND, op,
                        std::move(right));
    }
    return expr;
  }

  ExprPtr parseEquality() {
    ExprPtr expr = parseComparison();
    if (!expr) return nullptr;
    while (check(TokenType::EQUAL_EQUAL) || check(TokenType::BANG_EQUAL)) {
      const Token op = advance();
      BinaryOp kind = (op.type == TokenType::EQUAL_EQUAL)
                          ? BinaryOp::EQUAL
                          : BinaryOp::NOT_EQUAL;
      ExprPtr right = parseComparison();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), kind, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseShift() {
    ExprPtr expr = parseTerm();
    if (!expr) return nullptr;
    while (check(TokenType::LESS_LESS) || check(TokenType::GREATER_GREATER)) {
      const Token op = advance();
      const BinaryOp kind = (op.type == TokenType::LESS_LESS)
                                ? BinaryOp::SHIFT_LEFT
                                : BinaryOp::SHIFT_RIGHT;
      ExprPtr right = parseTerm();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), kind, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseComparison() {
    ExprPtr expr = parseShift();
    if (!expr) return nullptr;
    while (check(TokenType::GREATER) || check(TokenType::GREATER_EQUAL) ||
           check(TokenType::LESS) || check(TokenType::LESS_EQUAL)) {
      const Token op = advance();
      BinaryOp kind = BinaryOp::GREATER;
      switch (op.type) {
        case TokenType::GREATER: kind = BinaryOp::GREATER; break;
        case TokenType::GREATER_EQUAL: kind = BinaryOp::GREATER_EQUAL; break;
        case TokenType::LESS: kind = BinaryOp::LESS; break;
        case TokenType::LESS_EQUAL: kind = BinaryOp::LESS_EQUAL; break;
        default: break;
      }
      ExprPtr right = parseShift();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), kind, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseTerm() {
    ExprPtr expr = parseFactor();
    if (!expr) return nullptr;
    while (check(TokenType::PLUS) || check(TokenType::MINUS)) {
      const Token op = advance();
      const BinaryOp kind =
          (op.type == TokenType::PLUS) ? BinaryOp::ADD : BinaryOp::SUBTRACT;
      ExprPtr right = parseFactor();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), kind, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseFactor() {
    ExprPtr expr = parseUnary();
    if (!expr) return nullptr;
    while (check(TokenType::STAR) || check(TokenType::SLASH) ||
           check(TokenType::PERCENT)) {
      const Token op = advance();
      BinaryOp kind = BinaryOp::DIVIDE;
      if (op.type == TokenType::STAR) {
        kind = BinaryOp::MULTIPLY;
      } else if (op.type == TokenType::PERCENT) {
        kind = BinaryOp::MODULO;
      }
      ExprPtr right = parseUnary();
      if (!right) return nullptr;
      expr = makeBinary(std::move(expr), kind, op, std::move(right));
    }
    return expr;
  }

  ExprPtr parseUnary() {
    if (check(TokenType::BANG) || check(TokenType::MINUS) ||
        check(TokenType::TILDE)) {
      const Token op = advance();
      ExprPtr operand = parseUnary();
      if (!operand) return nullptr;
      UnaryExpr expr;
      UnaryOp kind = UnaryOp::NEGATE;
      if (op.type == TokenType::BANG) {
        kind = UnaryOp::NOT;
      } else if (op.type == TokenType::TILDE) {
        kind = UnaryOp::BITWISE_NOT;
      }
      expr.op = kind;
      expr.operand = std::move(operand);
      expr.line = op.line;
      expr.col = op.col;
      return makeExpr(std::move(expr));
    }
    return parsePrimary();
  }

  ExprPtr parsePrimary() {
    if (match(TokenType::NUMBER)) {
      const Token tok = previous();
      NumberExpr expr;
      expr.value = std::get<double>(tok.literal);
      expr.line = tok.line;
      expr.col = tok.col;
      return makeExpr(std::move(expr));
    }
    if (match(TokenType::STRING)) {
      const Token tok = previous();
      StringExpr expr;
      expr.value = std::get<std::string>(tok.literal);
      expr.line = tok.line;
      expr.col = tok.col;
      return makeExpr(std::move(expr));
    }
    if (match(TokenType::TRUE) || match(TokenType::FALSE)) {
      const Token tok = previous();
      BoolExpr expr;
      expr.value = (tok.type == TokenType::TRUE);
      expr.line = tok.line;
      expr.col = tok.col;
      return makeExpr(std::move(expr));
    }
    if (match(TokenType::NIL)) {
      const Token tok = previous();
      NilExpr expr;
      expr.line = tok.line;
      expr.col = tok.col;
      return makeExpr(std::move(expr));
    }
    if (match(TokenType::IDENTIFIER)) {
      const Token tok = previous();
      if (match(TokenType::LEFT_PAREN)) {
        CallExpr call;
        call.name = tok.lexeme;
        call.line = tok.line;
        call.col = tok.col;
        if (!check(TokenType::RIGHT_PAREN)) {
          do {
            ExprPtr argument = parseExpression();
            if (!argument) return nullptr;
            call.arguments.push_back(std::move(argument));
          } while (match(TokenType::COMMA));
        }
        if (!consume(TokenType::RIGHT_PAREN, "函数调用缺少 ')'")) {
          return nullptr;
        }
        return makeExpr(std::move(call));
      }
      VariableExpr expr;
      expr.name = tok.lexeme;
      expr.line = tok.line;
      expr.col = tok.col;
      return makeExpr(std::move(expr));
    }
    if (match(TokenType::LEFT_PAREN)) {
      const Token open = previous();
      ExprPtr inner = parseExpression();
      if (!inner) return nullptr;
      if (!consume(TokenType::RIGHT_PAREN, "分组表达式缺少 ')'")) {
        return nullptr;
      }
      GroupingExpr expr;
      expr.expr = std::move(inner);
      expr.line = open.line;
      expr.col = open.col;
      return makeExpr(std::move(expr));
    }

    errorAt(peek(), std::string("期望表达式，遇到 '") + peek().lexeme + "'");
    return nullptr;
  }

  const std::vector<Token>& tokens_;
  DiagnosticSink& diags_;
  std::size_t current_ = 0;
};

}  // namespace

std::unique_ptr<Program> parse(const std::vector<Token>& tokens,
                               DiagnosticSink& diags) {
  Parser parser(tokens, diags);
  return parser.parseProgram();
}

}  // namespace mini
