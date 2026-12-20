#include "mini/c_parser.h"

#include "mini/c_type.h"

#include <cctype>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace mini {

namespace {

bool isBuiltinTypeWord(const std::string& s) {
  static const char* kWords[] = {
      "int",      "double",   "float",    "char",     "bool",
      "_Bool",    "void",     "size_t",   "ssize_t",  "ptrdiff_t",
      "int8_t",   "uint8_t",  "int16_t",  "uint16_t", "int32_t",
      "uint32_t", "int64_t",  "uint64_t"};
  for (const char* w : kWords) {
    if (s == w) return true;
  }
  return false;
}

// 去掉 /* ... */ 与行首 #include/#define 预处理器行，保留换行用于行列号。
std::string stripCCommentsAndDirectives(const std::string& source) {
  std::string out;
  out.reserve(source.size());
  bool inBlock = false;
  bool inString = false;
  bool inChar = false;
  bool lineStart = true;
  bool skippingDirective = false;

  for (std::size_t i = 0; i < source.size(); ++i) {
    const char c = source[i];
    const char next = (i + 1 < source.size()) ? source[i + 1] : '\0';

    if (inBlock) {
      if (c == '*' && next == '/') {
        out += "  ";
        ++i;
        inBlock = false;
      } else {
        out.push_back(c == '\n' ? '\n' : ' ');
      }
      continue;
    }

    if (inString) {
      out.push_back(c);
      if (c == '\\' && i + 1 < source.size()) {
        out.push_back(next);
        ++i;
      } else if (c == '"' || c == '\n') {
        inString = false;
      }
      continue;
    }

    if (inChar) {
      out.push_back(c);
      if (c == '\\' && i + 1 < source.size()) {
        out.push_back(next);
        ++i;
      } else if (c == '\'' || c == '\n') {
        inChar = false;
      }
      continue;
    }

    if (skippingDirective) {
      if (c == '\n') {
        skippingDirective = false;
        lineStart = true;
        out.push_back('\n');
      }
      continue;
    }

    if (c == '/' && next == '*') {
      inBlock = true;
      out += "  ";
      ++i;
      continue;
    }
    if (c == '"') {
      inString = true;
      out.push_back(c);
      continue;
    }
    if (c == '\'') {
      inChar = true;
      out.push_back(c);
      continue;
    }
    if (c == '#' && lineStart) {
      skippingDirective = true;
      continue;
    }
    if (c == '\n') {
      lineStart = true;
      out.push_back(c);
      continue;
    }
    if (c == ' ' || c == '\t' || c == '\r') {
      out.push_back(c);
      continue;
    }
    lineStart = false;
    out.push_back(c);
  }
  return out;
}

// 从词法文本精确解析整数大小（支持十进制与 0x 十六进制），不经过 double
void parseIntegerMagnitude(const std::string& lex, bool isHex, uint64_t& out,
                           bool& overflow) {
  out = 0;
  overflow = false;
  const uint64_t kMax = ~static_cast<uint64_t>(0);
  const int base = isHex ? 16 : 10;
  const std::size_t start = isHex ? 2 : 0;
  for (std::size_t i = start; i < lex.size(); ++i) {
    const char c = lex[i];
    int digit = -1;
    if (c >= '0' && c <= '9') {
      digit = c - '0';
    } else if (isHex && c >= 'a' && c <= 'f') {
      digit = c - 'a' + 10;
    } else if (isHex && c >= 'A' && c <= 'F') {
      digit = c - 'A' + 10;
    }
    if (digit < 0) continue;
    const uint64_t d = static_cast<uint64_t>(digit);
    if (out > (kMax - d) / static_cast<uint64_t>(base)) {
      overflow = true;
    } else {
      out = out * static_cast<uint64_t>(base) + d;
    }
  }
}

// 按 C 语言整数字面量规则（Windows x64 / LLP64：long 为 32 位）选择类型
CTypeKind chooseIntegerLiteralKind(uint64_t value, bool isHex, bool hasU,
                                   int lCount, bool& invalidSignedDecimal) {
  invalidSignedDecimal = false;
  constexpr uint64_t kIntMax = 2147483647ULL;
  constexpr uint64_t kUIntMax = 4294967295ULL;
  constexpr uint64_t kLLMax = 9223372036854775807ULL;
  if (isHex) {
    if (lCount >= 2) {
      if (hasU) return CTypeKind::ULongLong;
      return value <= kLLMax ? CTypeKind::LongLong : CTypeKind::ULongLong;
    }
    if (lCount == 1) {
      if (hasU) {
        return value <= kUIntMax ? CTypeKind::ULong : CTypeKind::ULongLong;
      }
      if (value <= kIntMax) return CTypeKind::Long;
      if (value <= kUIntMax) return CTypeKind::ULong;
      if (value <= kLLMax) return CTypeKind::LongLong;
      return CTypeKind::ULongLong;
    }
    if (hasU) {
      return value <= kUIntMax ? CTypeKind::UInt : CTypeKind::ULongLong;
    }
    if (value <= kIntMax) return CTypeKind::Int;
    if (value <= kUIntMax) return CTypeKind::UInt;
    if (value <= kLLMax) return CTypeKind::LongLong;
    return CTypeKind::ULongLong;
  }
  // 十进制
  if (lCount >= 2) {
    if (hasU) return CTypeKind::ULongLong;
    if (value <= kLLMax) return CTypeKind::LongLong;
    invalidSignedDecimal = true;
    return CTypeKind::ULongLong;
  }
  if (lCount == 1) {
    if (hasU) {
      return value <= kUIntMax ? CTypeKind::ULong : CTypeKind::ULongLong;
    }
    if (value <= kIntMax) return CTypeKind::Long;
    if (value <= kLLMax) return CTypeKind::LongLong;
    invalidSignedDecimal = true;
    return CTypeKind::ULongLong;
  }
  if (hasU) {
    return value <= kUIntMax ? CTypeKind::UInt : CTypeKind::ULongLong;
  }
  if (value <= kIntMax) return CTypeKind::Int;
  if (value <= kLLMax) return CTypeKind::LongLong;
  invalidSignedDecimal = true;
  return CTypeKind::ULongLong;
}

}  // namespace

std::string preprocessCSource(const std::string& source) {
  return stripCCommentsAndDirectives(source);
}

bool looksLikeCSource(const std::string& source) {
  if (source.find("printf") != std::string::npos) return true;
  for (std::size_t i = 0; i < source.size(); ++i) {
    if (source[i] == '#' && (i == 0 || source[i - 1] == '\n')) return true;
  }
  if (source.find("struct ") != std::string::npos ||
      source.find("typedef ") != std::string::npos ||
      source.find("enum ") != std::string::npos) {
    return true;
  }
  // 粗略识别 int/double/void main(
  for (const char* type : {"int", "void", "double"}) {
    const std::string pat = std::string(type) + " main";
    if (source.find(pat) != std::string::npos) return true;
  }
  return false;
}

class CParser {
 public:
  CParser(const std::vector<Token>& tokens, DiagnosticSink& diags)
      : tokens_(tokens), diags_(diags) {}

  std::unique_ptr<Program> parseProgram() {
    auto program = std::make_unique<Program>();
    program->isC = true;
    bool hasMain = false;

    while (!isAtEnd()) {
      if (match(TokenType::SEMICOLON)) continue;

      if (checkIdent("typedef")) {
        parseTypedef();
        continue;
      }

      if (!isTypeStart()) {
        errorAt(peek(), "expected C declaration or function definition");
        synchronizeTopLevel();
        continue;
      }

      const CType base = parseTypeSpecifier();
      if (match(TokenType::SEMICOLON)) {
        // 仅类型定义或前置声明，例如 struct Point { ... };
        continue;
      }
      if (isAtEnd()) break;

      CType ptrBase = parsePointerPrefix(base);
      if (peek().type != TokenType::IDENTIFIER) {
        errorAt(peek(), "expected identifier after type");
        synchronizeTopLevel();
        continue;
      }
      const Token name = advance();

      if (check(TokenType::LEFT_PAREN)) {
        std::vector<CType> paramTypes;
        std::vector<std::string> params = parseParams(paramTypes);
        if (match(TokenType::SEMICOLON)) {
          // 函数原型：注册类型信息由后续同名定义提供，这里直接跳过
          continue;
        }
        std::vector<StmtPtr> body = parseBlockContents();
        FunctionDecl fn;
        fn.name = name.lexeme;
        fn.params = std::move(params);
        fn.paramTypes = std::move(paramTypes);
        fn.returnType = ptrBase;
        fn.body = std::move(body);
        fn.line = name.line;
        fn.col = name.col;
        if (fn.name == "main") hasMain = true;
        program->functions.push_back(std::move(fn));
        continue;
      }

      // 全局变量（支持逗号分隔多个声明）
      parseGlobalDeclarators(program.get(), base, ptrBase, name);
    }

    if (!hasMain) {
      const Token& eof = tokens_.empty() ? peek() : tokens_.back();
      diags_.error(eof.line, eof.col, "C 子集程序需要 main 函数");
    } else {
      // 把 C main() 包装成顶层调用：先执行全局初始化，再调用 main。
      CallExpr call;
      call.name = "main";
      call.line = 1;
      call.col = 1;
      ExprStmt stmt;
      stmt.expr = makeExpr(std::move(call));
      stmt.line = 1;
      stmt.col = 1;
      program->statements.push_back(makeStmt(std::move(stmt)));
    }
    return program;
  }

 private:
  const std::vector<Token>& tokens_;
  DiagnosticSink& diags_;
  std::size_t current_ = 0;
  std::unordered_map<std::string, CType> typedefs_;
  std::unordered_map<std::string, std::shared_ptr<CRecord>> records_;
  std::unordered_map<std::string, long long> enumConsts_;

  const Token& peek(std::size_t offset = 0) const {
    if (tokens_.empty()) {
      static Token eof;
      return eof;
    }
    const std::size_t idx = current_ + offset;
    if (idx >= tokens_.size()) return tokens_.back();
    return tokens_[idx];
  }

  bool isAtEnd() const { return peek().type == TokenType::END_OF_FILE; }

  const Token& advance() {
    if (!isAtEnd()) ++current_;
    return tokens_[current_ - 1];
  }

  bool check(TokenType type) const { return peek().type == type; }

  bool match(TokenType type) {
    if (!check(type)) return false;
    advance();
    return true;
  }

  bool checkIdent(const char* text) const {
    return peek().type == TokenType::IDENTIFIER && peek().lexeme == text;
  }

  bool matchIdent(const char* text) {
    if (!checkIdent(text)) return false;
    advance();
    return true;
  }

  void errorAt(const Token& tok, const std::string& message) {
    diags_.error(tok.line, tok.col, message);
  }

  const Token& consume(TokenType type, const std::string& message) {
    if (check(type)) return advance();
    errorAt(peek(), message);
    return peek();
  }

  void skipQualifiers() {
    while (peek().type == TokenType::IDENTIFIER &&
           (peek().lexeme == "const" || peek().lexeme == "volatile" ||
            peek().lexeme == "restrict")) {
      advance();
    }
  }

  void synchronizeTopLevel() {
    while (!isAtEnd()) {
      const Token& t = peek();
      if (t.type == TokenType::SEMICOLON) {
        advance();
        return;
      }
      if (t.type == TokenType::RIGHT_BRACE) {
        advance();
        return;
      }
      advance();
    }
  }

  void synchronizeStatement() {
    while (!isAtEnd()) {
      const Token& t = peek();
      if (t.type == TokenType::SEMICOLON) {
        advance();
        return;
      }
      if (t.type == TokenType::RIGHT_BRACE) return;
      advance();
    }
  }

  bool isTypeStart(std::size_t offset = 0) const {
    const Token& t = peek(offset);
    if (t.type != TokenType::IDENTIFIER) return false;
    if (isBuiltinTypeWord(t.lexeme)) return true;
    if (t.lexeme == "struct" || t.lexeme == "enum" || t.lexeme == "unsigned" ||
        t.lexeme == "signed" || t.lexeme == "long" || t.lexeme == "short" ||
        t.lexeme == "const" || t.lexeme == "static" || t.lexeme == "volatile") {
      return true;
    }
    return typedefs_.find(t.lexeme) != typedefs_.end();
  }

  // ---------- 类型解析 ----------

  CType parseTypeSpecifier() {
    bool isUnsigned = false;
    bool isSigned = false;
    int longCount = 0;
    int shortCount = 0;
    bool sawType = false;
    std::string base;

    while (!isAtEnd() && peek().type == TokenType::IDENTIFIER) {
      const std::string& w = peek().lexeme;
      if (w == "const" || w == "static" || w == "inline" ||
          w == "register" || w == "volatile" || w == "restrict" ||
          w == "extern" || w == "auto") {
        advance();
        continue;
      }
      if (w == "unsigned") {
        isUnsigned = true;
        sawType = true;
        advance();
        continue;
      }
      if (w == "signed") {
        isSigned = true;
        sawType = true;
        advance();
        continue;
      }
      if (w == "long") {
        ++longCount;
        sawType = true;
        advance();
        continue;
      }
      if (w == "short") {
        ++shortCount;
        sawType = true;
        advance();
        continue;
      }
      if (w == "struct") {
        if (!base.empty() || sawType) break;
        CType t = parseStructSpecifier();
        skipQualifiers();
        return t;
      }
      if (w == "enum") {
        if (!base.empty() || sawType) break;
        CType t = parseEnumSpecifier();
        skipQualifiers();
        return t;
      }
      if (isBuiltinTypeWord(w)) {
        if (!base.empty()) break;
        base = w;
        sawType = true;
        advance();
        continue;
      }
      if (base.empty() && !sawType) {
        auto it = typedefs_.find(w);
        if (it != typedefs_.end()) {
          CType t = it->second;
          advance();
          skipQualifiers();
          return t;
        }
      }
      break;
    }

    if (!sawType) {
      errorAt(peek(), "expected C type");
      return makeCType(CTypeKind::Unknown);
    }

    CTypeKind kind = CTypeKind::Int;
    if (base == "void") {
      kind = CTypeKind::Void;
    } else if (base == "bool" || base == "_Bool") {
      kind = CTypeKind::Bool;
    } else if (base == "float") {
      kind = CTypeKind::Float;
    } else if (base == "double") {
      kind = longCount > 0 ? CTypeKind::LongDouble : CTypeKind::Double;
    } else if (base == "char") {
      if (isUnsigned) {
        kind = CTypeKind::UChar;
      } else if (isSigned) {
        kind = CTypeKind::SChar;
      } else {
        kind = CTypeKind::Char;
      }
    } else if (base == "int8_t") {
      kind = CTypeKind::SChar;
    } else if (base == "uint8_t") {
      kind = CTypeKind::UChar;
    } else if (base == "int16_t") {
      kind = CTypeKind::Short;
    } else if (base == "uint16_t") {
      kind = CTypeKind::UShort;
    } else if (base == "int32_t") {
      kind = CTypeKind::Int;
    } else if (base == "uint32_t") {
      kind = CTypeKind::UInt;
    } else if (base == "int64_t") {
      kind = CTypeKind::LongLong;
    } else if (base == "uint64_t" || base == "size_t") {
      kind = CTypeKind::ULongLong;
    } else if (base == "ssize_t" || base == "ptrdiff_t") {
      kind = CTypeKind::LongLong;
    } else if (base.empty() || base == "int") {
      if (shortCount > 0) {
        kind = isUnsigned ? CTypeKind::UShort : CTypeKind::Short;
      } else if (longCount >= 2) {
        kind = isUnsigned ? CTypeKind::ULongLong : CTypeKind::LongLong;
      } else if (longCount == 1) {
        kind = isUnsigned ? CTypeKind::ULong : CTypeKind::Long;
      } else {
        kind = isUnsigned ? CTypeKind::UInt : CTypeKind::Int;
      }
    }
    return makeCType(kind);
  }

  CType parseStructSpecifier() {
    advance();  // struct
    std::string tag;
    if (peek().type == TokenType::IDENTIFIER) {
      tag = advance().lexeme;
    }
    if (match(TokenType::LEFT_BRACE)) {
      std::shared_ptr<CRecord> rec;
      if (!tag.empty()) {
        auto it = records_.find(tag);
        if (it != records_.end() && !it->second->complete) {
          rec = it->second;
        } else {
          rec = std::make_shared<CRecord>();
          rec->tag = tag;
          records_[tag] = rec;
        }
      } else {
        rec = std::make_shared<CRecord>();
      }
      if (!rec->tag.empty()) rec->tag = tag;
      rec->fields.clear();
      rec->complete = false;

      while (!check(TokenType::RIGHT_BRACE) && !isAtEnd()) {
        if (match(TokenType::SEMICOLON)) continue;
        if (!isTypeStart()) {
          errorAt(peek(), "expected struct member type");
          synchronizeStatement();
          continue;
        }
        const CType fieldBase = parseTypeSpecifier();
        if (match(TokenType::SEMICOLON)) continue;
        while (true) {
          CType ftype = parsePointerPrefix(fieldBase);
          if (peek().type != TokenType::IDENTIFIER) {
            errorAt(peek(), "expected struct member name");
            break;
          }
          const Token fname = advance();
          ftype = parseArraySuffix(ftype);
          if (match(TokenType::COLON)) {
            // 位域不支持：跳过宽度表达式
            parseConditional();
            errorAt(fname, "C 子集暂不支持位域");
          }
          CField field;
          field.name = fname.lexeme;
          field.type = ftype;
          rec->fields.push_back(field);
          if (!match(TokenType::COMMA)) break;
        }
        consume(TokenType::SEMICOLON, "expected ';' after struct member");
      }
      consume(TokenType::RIGHT_BRACE, "expected '}' after struct definition");

      int offset = 0;
      int maxAlign = 1;
      for (auto& f : rec->fields) {
        int a = cAlignOf(f.type);
        if (a < 1) a = 1;
        offset = (offset + a - 1) / a * a;
        f.offset = offset;
        offset += cSizeOf(f.type);
        if (a > maxAlign) maxAlign = a;
      }
      rec->align = maxAlign;
      rec->size = (offset + maxAlign - 1) / maxAlign * maxAlign;
      rec->complete = true;
      CType t = makeCType(CTypeKind::Struct);
      t.record = rec;
      return t;
    }
    if (tag.empty()) {
      errorAt(peek(), "expected struct tag or definition");
      return makeCType(CTypeKind::Unknown);
    }
    auto it = records_.find(tag);
    std::shared_ptr<CRecord> rec;
    if (it == records_.end()) {
      rec = std::make_shared<CRecord>();
      rec->tag = tag;
      rec->complete = false;
      records_[tag] = rec;
    } else {
      rec = it->second;
    }
    CType t = makeCType(CTypeKind::Struct);
    t.record = rec;
    return t;
  }

  CType parseEnumSpecifier() {
    advance();  // enum
    std::string tag;
    if (peek().type == TokenType::IDENTIFIER) {
      tag = advance().lexeme;
    }
    if (match(TokenType::LEFT_BRACE)) {
      long long nextValue = 0;
      while (!check(TokenType::RIGHT_BRACE) && !isAtEnd()) {
        if (peek().type != TokenType::IDENTIFIER) {
          errorAt(peek(), "expected enumerator name");
          break;
        }
        const Token name = advance();
        long long value = nextValue;
        if (match(TokenType::EQUAL)) {
          ExprPtr expr = parseConditional();
          long long v = 0;
          if (!evalConst(*expr, v)) {
            errorAt(name, "枚举值必须是整数常量表达式");
            v = nextValue;
          }
          value = v;
        }
        enumConsts_[name.lexeme] = value;
        nextValue = value + 1;
        if (!match(TokenType::COMMA)) break;
        if (check(TokenType::RIGHT_BRACE)) break;
      }
      consume(TokenType::RIGHT_BRACE, "expected '}' after enum definition");
      return makeCType(CTypeKind::Enum);
    }
    if (tag.empty()) {
      errorAt(peek(), "expected enum tag or definition");
    }
    return makeCType(CTypeKind::Enum);
  }

  CType parsePointerPrefix(CType base) {
    while (match(TokenType::STAR)) {
      skipQualifiers();
      base = makePointerType(base);
    }
    return base;
  }

  CType parseArraySuffix(CType base) {
    std::vector<int> dims;
    while (match(TokenType::LEFT_BRACKET)) {
      if (match(TokenType::RIGHT_BRACKET)) {
        dims.push_back(0);
        continue;
      }
      ExprPtr sizeExpr = parseConditional();
      long long v = 0;
      const Token at = peek();
      if (!evalConst(*sizeExpr, v) || v <= 0) {
        errorAt(at, "数组长度必须是正整数常量表达式");
        v = 1;
      }
      consume(TokenType::RIGHT_BRACKET, "expected ']' after array length");
      dims.push_back(static_cast<int>(v));
    }
    for (int i = static_cast<int>(dims.size()) - 1; i >= 0; --i) {
      base = makeArrayType(base, dims[i]);
    }
    return base;
  }

  CType parseTypeName() {
    CType base = parseTypeSpecifier();
    base = parsePointerPrefix(base);
    base = parseArraySuffix(base);
    return base;
  }

  bool literalIntValue(const Expr& expr, long long& out) const {
    return std::visit(
        Overloaded{
            [&out](const IntLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const UIntLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const LongLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const ULongLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const LongLongLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const ULongLongLiteralExpr& l) {
              out = static_cast<long long>(l.value);
              return true;
            },
            [&out](const BoolExpr& b) {
              out = b.value ? 1 : 0;
              return true;
            },
            [&out](const NumberExpr& n) {
              out = static_cast<long long>(n.value);
              return true;
            },
            [](const auto&) { return false; },
        },
        expr.node);
  }

  bool evalConst(const Expr& expr, long long& out) const {
    if (literalIntValue(expr, out)) return true;
    if (const auto* v = std::get_if<VariableExpr>(&expr.node)) {
      auto it = enumConsts_.find(v->name);
      if (it != enumConsts_.end()) {
        out = it->second;
        return true;
      }
      return false;
    }
    if (const auto* g = std::get_if<GroupingExpr>(&expr.node)) {
      return evalConst(*g->expr, out);
    }
    if (const auto* c = std::get_if<CastExpr>(&expr.node)) {
      if (!c->operand) return false;
      return evalConst(*c->operand, out);
    }
    if (const auto* u = std::get_if<UnaryExpr>(&expr.node)) {
      long long v = 0;
      if (!evalConst(*u->operand, v)) return false;
      switch (u->op) {
        case UnaryOp::NEGATE: out = -v; return true;
        case UnaryOp::BITWISE_NOT: out = ~v; return true;
        case UnaryOp::NOT: out = !v; return true;
        default: return false;
      }
    }
    if (const auto* b = std::get_if<BinaryExpr>(&expr.node)) {
      long long l = 0;
      long long r = 0;
      if (!evalConst(*b->left, l) || !evalConst(*b->right, r)) return false;
      switch (b->op) {
        case BinaryOp::ADD: out = l + r; return true;
        case BinaryOp::SUBTRACT: out = l - r; return true;
        case BinaryOp::MULTIPLY: out = l * r; return true;
        case BinaryOp::DIVIDE:
          if (r == 0) return false;
          out = l / r;
          return true;
        case BinaryOp::MODULO:
          if (r == 0) return false;
          out = l % r;
          return true;
        case BinaryOp::BITWISE_AND: out = l & r; return true;
        case BinaryOp::BITWISE_OR: out = l | r; return true;
        case BinaryOp::BITWISE_XOR: out = l ^ r; return true;
        case BinaryOp::SHIFT_LEFT: out = l << r; return true;
        case BinaryOp::SHIFT_RIGHT: out = l >> r; return true;
        case BinaryOp::LESS: out = l < r; return true;
        case BinaryOp::LESS_EQUAL: out = l <= r; return true;
        case BinaryOp::GREATER: out = l > r; return true;
        case BinaryOp::GREATER_EQUAL: out = l >= r; return true;
        case BinaryOp::EQUAL: out = l == r; return true;
        case BinaryOp::NOT_EQUAL: out = l != r; return true;
        default: return false;
      }
    }
    return false;
  }

  void parseTypedef() {
    advance();  // typedef
    const CType base = parseTypeSpecifier();
    while (true) {
      CType t = parsePointerPrefix(base);
      if (peek().type != TokenType::IDENTIFIER) {
        errorAt(peek(), "expected typedef name");
        synchronizeStatement();
        return;
      }
      const Token name = advance();
      t = parseArraySuffix(t);
      typedefs_[name.lexeme] = t;
      if (!match(TokenType::COMMA)) break;
    }
    consume(TokenType::SEMICOLON, "expected ';' after typedef");
  }

  std::vector<std::string> parseParams(std::vector<CType>& paramTypes) {
    std::vector<std::string> params;
    consume(TokenType::LEFT_PAREN, "expected '('");
    if (match(TokenType::RIGHT_PAREN)) return params;

    if (checkIdent("void") && peek(1).type == TokenType::RIGHT_PAREN) {
      advance();
      advance();
      return params;
    }

    while (true) {
      if (!isTypeStart()) {
        errorAt(peek(), "expected parameter type");
        break;
      }
      const CType base = parseTypeSpecifier();
      CType pt = parsePointerPrefix(base);
      std::string pname;
      if (peek().type == TokenType::IDENTIFIER) {
        pname = advance().lexeme;
      } else {
        pname = "__arg" + std::to_string(params.size());
      }
      pt = parseArraySuffix(pt);
      if (pt.kind == CTypeKind::Array) {
        // 数组形参退化为指向首元素的指针
        CType elem = pt.element ? *pt.element : makeCType(CTypeKind::Int);
        pt = makePointerType(elem);
      }
      paramTypes.push_back(pt);
      params.push_back(pname);
      if (match(TokenType::COMMA)) {
        if (check(TokenType::RIGHT_PAREN)) break;
        continue;
      }
      break;
    }
    consume(TokenType::RIGHT_PAREN, "expected ')' after parameters");
    return params;
  }

  void parseGlobalDeclarators(Program* program, const CType& base,
                              CType firstType, const Token& firstName) {
    bool first = true;
    while (true) {
      CType type;
      Token name = firstName;
      if (first) {
        type = firstType;
        first = false;
      } else {
        type = parsePointerPrefix(base);
        if (peek().type != TokenType::IDENTIFIER) {
          errorAt(peek(), "expected variable name");
          break;
        }
        name = advance();
      }
      type = parseArraySuffix(type);
      ExprPtr init;
      if (match(TokenType::EQUAL)) {
        init = parseInitializer();
      }
      LetStmt let;
      let.name = name.lexeme;
      let.initializer = std::move(init);
      let.declType = type;
      let.line = name.line;
      let.col = name.col;
      program->statements.push_back(makeStmt(std::move(let)));
      if (!match(TokenType::COMMA)) break;
    }
    consume(TokenType::SEMICOLON, "expected ';' after global declaration");
  }

  ExprPtr parseInitializer() {
    if (match(TokenType::LEFT_BRACE)) {
      const Token lb = tokens_[current_ - 1];
      InitListExpr list;
      list.line = lb.line;
      list.col = lb.col;
      if (!check(TokenType::RIGHT_BRACE)) {
        while (true) {
          list.elements.push_back(parseInitializer());
          if (!match(TokenType::COMMA)) break;
          if (check(TokenType::RIGHT_BRACE)) break;
        }
      }
      consume(TokenType::RIGHT_BRACE, "expected '}' after initializer list");
      return makeExpr(std::move(list));
    }
    return parseAssignment();
  }

  std::vector<StmtPtr> parseBlockContents() {
    consume(TokenType::LEFT_BRACE, "expected '{'");
    std::vector<StmtPtr> body;
    while (!check(TokenType::RIGHT_BRACE) && !isAtEnd()) {
      if (match(TokenType::SEMICOLON)) continue;
      body.push_back(parseStatement());
    }
    consume(TokenType::RIGHT_BRACE, "expected '}' after block");
    return body;
  }

  StmtPtr wrapBlock(StmtPtr stmt) {
    if (std::holds_alternative<BlockStmt>(stmt->node)) return stmt;
    BlockStmt block;
    block.statements.push_back(std::move(stmt));
    return makeStmt(std::move(block));
  }

  StmtPtr wrapElseBlock(StmtPtr stmt) {
    if (std::holds_alternative<BlockStmt>(stmt->node) ||
        std::holds_alternative<IfStmt>(stmt->node)) {
      return stmt;
    }
    return wrapBlock(std::move(stmt));
  }

  template <typename T, CTypeKind K>
  ExprPtr makeTypedLiteral(T value, int line, int col) {
    TypedLiteralExpr<T, K> n;
    n.value = value;
    n.line = line;
    n.col = col;
    ExprPtr e = makeExpr(std::move(n));
    e->ctype.kind = K;
    return e;
  }

  ExprPtr makeIntLiteral(int64_t v, int line, int col) {
    return makeTypedLiteral<int32_t, CTypeKind::Int>(static_cast<int32_t>(v),
                                                     line, col);
  }

  ExprPtr makeULongLongLiteral(uint64_t v, int line, int col) {
    return makeTypedLiteral<uint64_t, CTypeKind::ULongLong>(v, line, col);
  }

  ExprPtr makeIntegerLiteral(CTypeKind kind, uint64_t raw, int line, int col) {
    switch (kind) {
      case CTypeKind::Int:
        return makeTypedLiteral<int32_t, CTypeKind::Int>(
            static_cast<int32_t>(raw), line, col);
      case CTypeKind::UInt:
        return makeTypedLiteral<uint32_t, CTypeKind::UInt>(
            static_cast<uint32_t>(raw), line, col);
      case CTypeKind::Long:
        return makeTypedLiteral<int32_t, CTypeKind::Long>(
            static_cast<int32_t>(raw), line, col);
      case CTypeKind::ULong:
        return makeTypedLiteral<uint32_t, CTypeKind::ULong>(
            static_cast<uint32_t>(raw), line, col);
      case CTypeKind::LongLong:
        return makeTypedLiteral<int64_t, CTypeKind::LongLong>(
            static_cast<int64_t>(raw), line, col);
      case CTypeKind::ULongLong:
        return makeTypedLiteral<uint64_t, CTypeKind::ULongLong>(raw, line, col);
      default:
        return makeIntLiteral(static_cast<int64_t>(raw), line, col);
    }
  }

  ExprPtr makeBool(bool v, int line, int col) {
    BoolExpr b;
    b.value = v;
    b.line = line;
    b.col = col;
    return makeExpr(std::move(b));
  }

  ExprPtr makeVariable(const std::string& name, int line, int col) {
    VariableExpr v;
    v.name = name;
    v.line = line;
    v.col = col;
    return makeExpr(std::move(v));
  }

  StmtPtr parseVariableDecl(bool consumeSemicolon) {
    if (!isTypeStart()) {
      errorAt(peek(), "expected type");
      synchronizeStatement();
      return makeStmt(BlockStmt{});
    }
    const Token start = peek();
    const CType base = parseTypeSpecifier();
    std::vector<StmtPtr> decls;
    while (true) {
      CType declType = parsePointerPrefix(base);
      if (peek().type != TokenType::IDENTIFIER) {
        errorAt(peek(), "expected variable name");
        break;
      }
      const Token name = advance();
      declType = parseArraySuffix(declType);
      ExprPtr init;
      if (match(TokenType::EQUAL)) {
        init = parseInitializer();
      }
      LetStmt let;
      let.name = name.lexeme;
      let.initializer = std::move(init);
      let.declType = declType;
      let.line = start.line;
      let.col = start.col;
      decls.push_back(makeStmt(std::move(let)));
      if (!match(TokenType::COMMA)) break;
    }
    if (consumeSemicolon) {
      consume(TokenType::SEMICOLON, "expected ';' after declaration");
    }
    if (decls.size() == 1) return std::move(decls[0]);
    BlockStmt block;
    for (auto& d : decls) block.statements.push_back(std::move(d));
    return makeStmt(std::move(block));
  }

  StmtPtr parseStatement() {
    if (check(TokenType::LEFT_BRACE)) {
      BlockStmt block;
      block.statements = parseBlockContents();
      return makeStmt(std::move(block));
    }

    if (match(TokenType::IF)) {
      const Token kw = tokens_[current_ - 1];
      consume(TokenType::LEFT_PAREN, "expected '(' after if");
      ExprPtr cond = parseExpression();
      consume(TokenType::RIGHT_PAREN, "expected ')' after if condition");
      StmtPtr thenBranch = wrapBlock(parseStatement());
      StmtPtr elseBranch;
      if (match(TokenType::ELSE)) {
        elseBranch = wrapElseBlock(parseStatement());
      }
      IfStmt s;
      s.condition = std::move(cond);
      s.thenBranch = std::move(thenBranch);
      s.elseBranch = std::move(elseBranch);
      s.line = kw.line;
      s.col = kw.col;
      return makeStmt(std::move(s));
    }

    if (match(TokenType::WHILE)) {
      const Token kw = tokens_[current_ - 1];
      consume(TokenType::LEFT_PAREN, "expected '(' after while");
      ExprPtr cond = parseExpression();
      consume(TokenType::RIGHT_PAREN, "expected ')' after while condition");
      StmtPtr body = wrapBlock(parseStatement());
      WhileStmt s;
      s.condition = std::move(cond);
      s.body = std::move(body);
      s.line = kw.line;
      s.col = kw.col;
      return makeStmt(std::move(s));
    }

    if (checkIdent("for") && peek(1).type == TokenType::LEFT_PAREN) {
      return parseForStatement();
    }

    if (match(TokenType::RETURN)) {
      const Token kw = tokens_[current_ - 1];
      ExprPtr value;
      if (match(TokenType::SEMICOLON)) {
        NilExpr nil;
        nil.line = kw.line;
        nil.col = kw.col;
        value = makeExpr(std::move(nil));
      } else {
        value = parseExpression();
        consume(TokenType::SEMICOLON, "expected ';' after return");
      }
      ReturnStmt s;
      s.value = std::move(value);
      s.line = kw.line;
      s.col = kw.col;
      return makeStmt(std::move(s));
    }

    if (isTypeStart()) {
      return parseVariableDecl(true);
    }

    if (checkIdent("printf") && peek(1).type == TokenType::LEFT_PAREN) {
      return parsePrintfStatement();
    }

    const Token start = peek();
    ExprPtr expr = parseExpression();
    consume(TokenType::SEMICOLON, "expected ';' after expression");
    ExprStmt s;
    s.expr = std::move(expr);
    s.line = start.line;
    s.col = start.col;
    return makeStmt(std::move(s));
  }

  StmtPtr parseForStatement() {
    const Token kw = advance();  // for
    consume(TokenType::LEFT_PAREN, "expected '(' after for");

    std::vector<StmtPtr> outerStatements;

    // init
    if (match(TokenType::SEMICOLON)) {
      // empty init
    } else if (isTypeStart()) {
      outerStatements.push_back(parseVariableDecl(false));
      consume(TokenType::SEMICOLON, "expected ';' after for init");
    } else {
      const Token start = peek();
      ExprPtr initExpr = parseExpression();
      ExprStmt initStmt;
      initStmt.expr = std::move(initExpr);
      initStmt.line = start.line;
      initStmt.col = start.col;
      outerStatements.push_back(makeStmt(std::move(initStmt)));
      consume(TokenType::SEMICOLON, "expected ';' after for init");
    }

    // condition
    ExprPtr cond;
    if (match(TokenType::SEMICOLON)) {
      cond = makeBool(true, kw.line, kw.col);
    } else {
      cond = parseExpression();
      consume(TokenType::SEMICOLON, "expected ';' after for condition");
    }

    // increment
    ExprPtr incr;
    if (!check(TokenType::RIGHT_PAREN)) {
      incr = parseExpression();
    }
    consume(TokenType::RIGHT_PAREN, "expected ')' after for");

    StmtPtr body = wrapBlock(parseStatement());
    if (incr) {
      auto* block = std::get_if<BlockStmt>(&body->node);
      if (block) {
        ExprStmt incrStmt;
        incrStmt.expr = std::move(incr);
        incrStmt.line = kw.line;
        incrStmt.col = kw.col;
        block->statements.push_back(makeStmt(std::move(incrStmt)));
      }
    }

    WhileStmt loop;
    loop.condition = std::move(cond);
    loop.body = std::move(body);
    loop.line = kw.line;
    loop.col = kw.col;

    if (outerStatements.empty()) {
      return makeStmt(std::move(loop));
    }
    BlockStmt outer;
    for (auto& s : outerStatements) outer.statements.push_back(std::move(s));
    outer.statements.push_back(makeStmt(std::move(loop)));
    return makeStmt(std::move(outer));
  }

  StmtPtr parsePrintfStatement() {
    const Token name = advance();  // printf
    consume(TokenType::LEFT_PAREN, "expected '(' after printf");
    PrintfStmt stmt;
    stmt.line = name.line;
    stmt.col = name.col;
    if (check(TokenType::RIGHT_PAREN)) {
      errorAt(peek(), "printf 需要格式串参数");
      consume(TokenType::RIGHT_PAREN, "expected ')'");
      consume(TokenType::SEMICOLON, "expected ';' after printf");
      return makeStmt(std::move(stmt));
    }
    stmt.format = parseExpression();
    while (match(TokenType::COMMA)) {
      stmt.arguments.push_back(parseExpression());
    }
    consume(TokenType::RIGHT_PAREN, "expected ')' after printf arguments");
    consume(TokenType::SEMICOLON, "expected ';' after printf");
    return makeStmt(std::move(stmt));
  }

  // ---------- 表达式 ----------

  ExprPtr parseExpression() { return parseAssignment(); }

  static bool compoundTokenToOp(TokenType t, BinaryOp& op) {
    switch (t) {
      case TokenType::PLUS_EQUAL: op = BinaryOp::ADD; return true;
      case TokenType::MINUS_EQUAL: op = BinaryOp::SUBTRACT; return true;
      case TokenType::STAR_EQUAL: op = BinaryOp::MULTIPLY; return true;
      case TokenType::SLASH_EQUAL: op = BinaryOp::DIVIDE; return true;
      case TokenType::PERCENT_EQUAL: op = BinaryOp::MODULO; return true;
      case TokenType::AMPERSAND_EQUAL: op = BinaryOp::BITWISE_AND; return true;
      case TokenType::PIPE_EQUAL: op = BinaryOp::BITWISE_OR; return true;
      case TokenType::CARET_EQUAL: op = BinaryOp::BITWISE_XOR; return true;
      case TokenType::LESS_LESS_EQUAL: op = BinaryOp::SHIFT_LEFT; return true;
      case TokenType::GREATER_GREATER_EQUAL: op = BinaryOp::SHIFT_RIGHT; return true;
      default: return false;
    }
  }

  ExprPtr parseAssignment() {
    ExprPtr expr = parseConditional();

    if (match(TokenType::EQUAL)) {
      const Token eq = tokens_[current_ - 1];
      ExprPtr value = parseAssignment();
      AssignExpr assign;
      assign.target = std::move(expr);
      assign.value = std::move(value);
      assign.line = eq.line;
      assign.col = eq.col;
      return makeExpr(std::move(assign));
    }

    BinaryOp op;
    if (compoundTokenToOp(peek().type, op)) {
      const Token opTok = advance();
      ExprPtr rhs = parseAssignment();
      AssignExpr assign;
      assign.target = std::move(expr);
      assign.value = std::move(rhs);
      assign.isCompound = true;
      assign.compoundOp = op;
      assign.line = opTok.line;
      assign.col = opTok.col;
      return makeExpr(std::move(assign));
    }

    return expr;
  }

  ExprPtr parseConditional() {
    ExprPtr expr = parseLogicOr();
    if (match(TokenType::QUESTION)) {
      const Token q = tokens_[current_ - 1];
      ExprPtr thenExpr = parseExpression();
      consume(TokenType::COLON, "expected ':' in conditional expression");
      ExprPtr elseExpr = parseConditional();
      ConditionalExpr c;
      c.condition = std::move(expr);
      c.thenBranch = std::move(thenExpr);
      c.elseBranch = std::move(elseExpr);
      c.line = q.line;
      c.col = q.col;
      return makeExpr(std::move(c));
    }
    return expr;
  }

  ExprPtr makeBinary(ExprPtr left, BinaryOp op, const Token& opTok, ExprPtr right) {
    BinaryExpr b;
    b.left = std::move(left);
    b.op = op;
    b.right = std::move(right);
    b.line = opTok.line;
    b.col = opTok.col;
    return makeExpr(std::move(b));
  }

  ExprPtr parseLogicOr() {
    ExprPtr expr = parseLogicAnd();
    while (match(TokenType::OR_OR)) {
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), BinaryOp::OR, op, parseLogicAnd());
    }
    return expr;
  }

  ExprPtr parseLogicAnd() {
    ExprPtr expr = parseBitwiseOr();
    while (match(TokenType::AND_AND)) {
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), BinaryOp::AND, op, parseBitwiseOr());
    }
    return expr;
  }

  ExprPtr parseBitwiseOr() {
    ExprPtr expr = parseBitwiseXor();
    while (match(TokenType::PIPE)) {
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), BinaryOp::BITWISE_OR, op,
                        parseBitwiseXor());
    }
    return expr;
  }

  ExprPtr parseBitwiseXor() {
    ExprPtr expr = parseBitwiseAnd();
    while (match(TokenType::CARET)) {
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), BinaryOp::BITWISE_XOR, op,
                        parseBitwiseAnd());
    }
    return expr;
  }

  ExprPtr parseBitwiseAnd() {
    ExprPtr expr = parseEquality();
    while (match(TokenType::AMPERSAND)) {
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), BinaryOp::BITWISE_AND, op,
                        parseEquality());
    }
    return expr;
  }

  ExprPtr parseEquality() {
    ExprPtr expr = parseComparison();
    while (true) {
      if (match(TokenType::EQUAL_EQUAL)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::EQUAL, op, parseComparison());
      } else if (match(TokenType::BANG_EQUAL)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::NOT_EQUAL, op,
                          parseComparison());
      } else {
        break;
      }
    }
    return expr;
  }

  ExprPtr parseComparison() {
    ExprPtr expr = parseShift();
    while (true) {
      BinaryOp bop;
      if (match(TokenType::LESS)) bop = BinaryOp::LESS;
      else if (match(TokenType::LESS_EQUAL)) bop = BinaryOp::LESS_EQUAL;
      else if (match(TokenType::GREATER)) bop = BinaryOp::GREATER;
      else if (match(TokenType::GREATER_EQUAL)) bop = BinaryOp::GREATER_EQUAL;
      else break;
      const Token op = tokens_[current_ - 1];
      expr = makeBinary(std::move(expr), bop, op, parseShift());
    }
    return expr;
  }

  ExprPtr parseShift() {
    ExprPtr expr = parseTerm();
    while (true) {
      if (match(TokenType::LESS_LESS)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::SHIFT_LEFT, op, parseTerm());
      } else if (match(TokenType::GREATER_GREATER)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::SHIFT_RIGHT, op, parseTerm());
      } else {
        break;
      }
    }
    return expr;
  }

  ExprPtr parseTerm() {
    ExprPtr expr = parseFactor();
    while (true) {
      if (match(TokenType::PLUS)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::ADD, op, parseFactor());
      } else if (match(TokenType::MINUS)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::SUBTRACT, op, parseFactor());
      } else {
        break;
      }
    }
    return expr;
  }

  ExprPtr parseFactor() {
    ExprPtr expr = parseUnary();
    while (true) {
      if (match(TokenType::STAR)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::MULTIPLY, op, parseUnary());
      } else if (match(TokenType::SLASH)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::DIVIDE, op, parseUnary());
      } else if (match(TokenType::PERCENT)) {
        const Token op = tokens_[current_ - 1];
        expr = makeBinary(std::move(expr), BinaryOp::MODULO, op, parseUnary());
      } else {
        break;
      }
    }
    return expr;
  }

  ExprPtr parseUnary() {
    // sizeof(type) 或 sizeof expr
    if (checkIdent("sizeof")) {
      const Token kw = advance();
      if (check(TokenType::LEFT_PAREN) && isTypeStart(1)) {
        advance();  // '('
        const CType t = parseTypeName();
        consume(TokenType::RIGHT_PAREN, "expected ')' after sizeof(type)");
        if (t.kind == CTypeKind::Struct && t.record && !t.record->complete) {
          errorAt(kw, "sizeof 不能用于不完整结构体类型");
        }
        return makeULongLongLiteral(static_cast<uint64_t>(cSizeOf(t)), kw.line,
                                    kw.col);
      }
      SizeofExpr s;
      s.operand = parseUnary();
      s.line = kw.line;
      s.col = kw.col;
      return makeExpr(std::move(s));
    }
    // C 风格显式类型转换：(type)expr
    if (check(TokenType::LEFT_PAREN) && isTypeStart(1)) {
      const Token lp = advance();
      const CType target = parseTypeName();
      consume(TokenType::RIGHT_PAREN, "expected ')' after cast type");
      CastExpr cast;
      cast.operand = parseUnary();
      cast.target = target;
      cast.line = lp.line;
      cast.col = lp.col;
      ExprPtr e = makeExpr(std::move(cast));
      e->ctype = target;
      return e;
    }
    if (match(TokenType::BANG)) {
      const Token op = tokens_[current_ - 1];
      UnaryExpr u;
      u.op = UnaryOp::NOT;
      u.operand = parseUnary();
      u.line = op.line;
      u.col = op.col;
      return makeExpr(std::move(u));
    }
    if (match(TokenType::MINUS)) {
      const Token op = tokens_[current_ - 1];
      UnaryExpr u;
      u.op = UnaryOp::NEGATE;
      u.operand = parseUnary();
      u.line = op.line;
      u.col = op.col;
      return makeExpr(std::move(u));
    }
    if (match(TokenType::TILDE)) {
      const Token op = tokens_[current_ - 1];
      UnaryExpr u;
      u.op = UnaryOp::BITWISE_NOT;
      u.operand = parseUnary();
      u.line = op.line;
      u.col = op.col;
      return makeExpr(std::move(u));
    }
    if (match(TokenType::PLUS)) {
      return parseUnary();
    }
    if (match(TokenType::AMPERSAND)) {
      const Token op = tokens_[current_ - 1];
      UnaryExpr u;
      u.op = UnaryOp::ADDRESS_OF;
      u.operand = parseUnary();
      u.line = op.line;
      u.col = op.col;
      return makeExpr(std::move(u));
    }
    if (match(TokenType::STAR)) {
      const Token op = tokens_[current_ - 1];
      UnaryExpr u;
      u.op = UnaryOp::DEREF;
      u.operand = parseUnary();
      u.line = op.line;
      u.col = op.col;
      return makeExpr(std::move(u));
    }
    if (check(TokenType::PLUS_PLUS) || check(TokenType::MINUS_MINUS)) {
      const Token op = advance();
      ExprPtr operand = parseUnary();
      IncDecExpr d;
      d.target = std::move(operand);
      d.isIncrement = op.type == TokenType::PLUS_PLUS;
      d.isPrefix = true;
      d.line = op.line;
      d.col = op.col;
      return makeExpr(std::move(d));
    }
    return parsePostfix();
  }

  ExprPtr parsePostfix() {
    ExprPtr expr = parsePrimary();
    while (true) {
      if (match(TokenType::LEFT_BRACKET)) {
        const Token lb = tokens_[current_ - 1];
        ExprPtr index = parseExpression();
        consume(TokenType::RIGHT_BRACKET, "expected ']' after subscript");
        IndexExpr idx;
        idx.base = std::move(expr);
        idx.index = std::move(index);
        idx.line = lb.line;
        idx.col = lb.col;
        expr = makeExpr(std::move(idx));
      } else if (match(TokenType::DOT)) {
        const Token dot = tokens_[current_ - 1];
        const Token member = consume(TokenType::IDENTIFIER, "expected member name");
        MemberExpr m;
        m.object = std::move(expr);
        m.arrow = false;
        m.member = member.lexeme;
        m.line = dot.line;
        m.col = dot.col;
        expr = makeExpr(std::move(m));
      } else if (match(TokenType::ARROW)) {
        const Token arrow = tokens_[current_ - 1];
        const Token member = consume(TokenType::IDENTIFIER, "expected member name");
        MemberExpr m;
        m.object = std::move(expr);
        m.arrow = true;
        m.member = member.lexeme;
        m.line = arrow.line;
        m.col = arrow.col;
        expr = makeExpr(std::move(m));
      } else if (check(TokenType::PLUS_PLUS) || check(TokenType::MINUS_MINUS)) {
        const Token op = advance();
        IncDecExpr d;
        d.target = std::move(expr);
        d.isIncrement = op.type == TokenType::PLUS_PLUS;
        d.isPrefix = false;
        d.line = op.line;
        d.col = op.col;
        expr = makeExpr(std::move(d));
      } else {
        break;
      }
    }
    return expr;
  }

  ExprPtr parsePrimary() {
    if (match(TokenType::NUMBER)) {
      const Token tok = tokens_[current_ - 1];
      double v = 0.0;
      if (const auto* d = std::get_if<double>(&tok.literal)) v = *d;
      std::string suffix;
      while (peek().type == TokenType::IDENTIFIER) {
        const std::string& lex = peek().lexeme;
        bool allSuffix = !lex.empty();
        for (char c : lex) {
          if (c != 'u' && c != 'U' && c != 'l' && c != 'L' && c != 'f' &&
              c != 'F') {
            allSuffix = false;
            break;
          }
        }
        if (!allSuffix) break;
        suffix += advance().lexeme;
      }
      const std::string& lex = tok.lexeme;
      const bool isHex = lex.size() > 1 && lex[0] == '0' &&
                         (lex[1] == 'x' || lex[1] == 'X');
      const bool isFloatText =
          !isHex && (lex.find('.') != std::string::npos ||
                     lex.find('e') != std::string::npos ||
                     lex.find('E') != std::string::npos);
      bool hasU = false;
      bool hasF = false;
      int lCount = 0;
      for (char c : suffix) {
        if (c == 'u' || c == 'U') hasU = true;
        else if (c == 'f' || c == 'F') hasF = true;
        else if (c == 'l' || c == 'L') ++lCount;
      }
      if (hasF) {
        return makeTypedLiteral<float, CTypeKind::Float>(
            static_cast<float>(v), tok.line, tok.col);
      }
      if (isFloatText) {
        if (lCount > 0) {
          return makeTypedLiteral<long double, CTypeKind::LongDouble>(
              static_cast<long double>(v), tok.line, tok.col);
        }
        return makeTypedLiteral<double, CTypeKind::Double>(v, tok.line,
                                                           tok.col);
      }
      uint64_t magnitude = 0;
      bool overflow = false;
      parseIntegerMagnitude(lex, isHex, magnitude, overflow);
      if (overflow) {
        errorAt(tok, "整数字面量超出 64 位无符号范围");
      }
      bool invalidSignedDecimal = false;
      const CTypeKind kind = chooseIntegerLiteralKind(
          magnitude, isHex, hasU, lCount, invalidSignedDecimal);
      if (invalidSignedDecimal) {
        errorAt(tok, "十进制整数字面量超出 long long 可表示范围");
      }
      return makeIntegerLiteral(kind, magnitude, tok.line, tok.col);
    }
    if (match(TokenType::CHAR_LITERAL)) {
      const Token tok = tokens_[current_ - 1];
      double v = 0.0;
      if (const auto* d = std::get_if<double>(&tok.literal)) v = *d;
      return makeIntLiteral(static_cast<int64_t>(v), tok.line, tok.col);
    }
    if (match(TokenType::STRING)) {
      const Token tok = tokens_[current_ - 1];
      StringExpr s;
      if (const auto* lit = std::get_if<std::string>(&tok.literal)) {
        s.value = *lit;
      }
      s.line = tok.line;
      s.col = tok.col;
      ExprPtr e = makeExpr(std::move(s));
      e->ctype = makePointerType(makeCType(CTypeKind::Char));
      return e;
    }
    if (match(TokenType::TRUE)) {
      const Token tok = tokens_[current_ - 1];
      ExprPtr e = makeBool(true, tok.line, tok.col);
      e->ctype.kind = CTypeKind::Bool;
      return e;
    }
    if (match(TokenType::FALSE)) {
      const Token tok = tokens_[current_ - 1];
      ExprPtr e = makeBool(false, tok.line, tok.col);
      e->ctype.kind = CTypeKind::Bool;
      return e;
    }
    if (match(TokenType::LEFT_PAREN)) {
      ExprPtr inner = parseExpression();
      consume(TokenType::RIGHT_PAREN, "expected ')' after expression");
      GroupingExpr g;
      g.expr = std::move(inner);
      return makeExpr(std::move(g));
    }
    if (match(TokenType::IDENTIFIER)) {
      const Token name = tokens_[current_ - 1];
      auto enumIt = enumConsts_.find(name.lexeme);
      if (enumIt != enumConsts_.end() && peek().type != TokenType::LEFT_PAREN) {
        return makeIntLiteral(enumIt->second, name.line, name.col);
      }
      if (match(TokenType::LEFT_PAREN)) {
        CallExpr call;
        call.name = name.lexeme;
        call.line = name.line;
        call.col = name.col;
        if (!check(TokenType::RIGHT_PAREN)) {
          do {
            call.arguments.push_back(parseExpression());
          } while (match(TokenType::COMMA));
        }
        consume(TokenType::RIGHT_PAREN, "expected ')' after arguments");
        return makeExpr(std::move(call));
      }
      return makeVariable(name.lexeme, name.line, name.col);
    }

    const Token bad = peek();
    errorAt(bad, "expected expression");
    advance();
    return makeIntLiteral(0, bad.line, bad.col);
  }
};

std::unique_ptr<Program> parseC(const std::vector<Token>& tokens,
                                DiagnosticSink& diags) {
  CParser parser(tokens, diags);
  return parser.parseProgram();
}

}  // namespace mini
