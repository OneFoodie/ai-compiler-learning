#include "mini/lexer.h"

#include <cstddef>

namespace mini {

namespace {

bool isDigit(char c) { return c >= '0' && c <= '9'; }

bool isHexDigit(char c) {
  return isDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexDigitValue(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return c - 'A' + 10;
}

bool isAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isAlphaNumeric(char c) { return isAlpha(c) || isDigit(c); }

class Lexer {
 public:
  Lexer(const std::string& source, DiagnosticSink& diags)
      : source_(source), diags_(diags) {}

  std::vector<Token> scanTokens() {
    while (!isAtEnd()) {
      start_ = current_;
      startLine_ = line_;
      startCol_ = col_;
      scanToken();
    }
    Token eof;
    eof.type = TokenType::END_OF_FILE;
    eof.line = line_;
    eof.col = col_;
    tokens_.push_back(std::move(eof));
    return std::move(tokens_);
  }

 private:
  char advance() {
    const char c = source_[current_++];
    if (c == '\n') {
      ++line_;
      col_ = 1;
    } else {
      ++col_;
    }
    return c;
  }

  bool isAtEnd() const { return current_ >= source_.size(); }

  char peek() const { return isAtEnd() ? '\0' : source_[current_]; }

  char peekNext() const {
    return (current_ + 1 >= source_.size()) ? '\0' : source_[current_ + 1];
  }

  bool match(char expected) {
    if (isAtEnd() || source_[current_] != expected) return false;
    advance();
    return true;
  }

  void scanToken() {
    const char c = advance();
    switch (c) {
      case ' ':
      case '\r':
      case '\t':
      case '\n':
        break;
      case '(': addToken(TokenType::LEFT_PAREN); break;
      case ')': addToken(TokenType::RIGHT_PAREN); break;
      case '{': addToken(TokenType::LEFT_BRACE); break;
      case '}': addToken(TokenType::RIGHT_BRACE); break;
      case '[': addToken(TokenType::LEFT_BRACKET); break;
      case ']': addToken(TokenType::RIGHT_BRACKET); break;
      case '.': addToken(TokenType::DOT); break;
      case ',': addToken(TokenType::COMMA); break;
      case ';': addToken(TokenType::SEMICOLON); break;
      case '+':
        if (match('+')) addToken(TokenType::PLUS_PLUS);
        else if (match('=')) addToken(TokenType::PLUS_EQUAL);
        else addToken(TokenType::PLUS);
        break;
      case '-':
        if (match('-')) addToken(TokenType::MINUS_MINUS);
        else if (match('=')) addToken(TokenType::MINUS_EQUAL);
        else if (match('>')) addToken(TokenType::ARROW);
        else addToken(TokenType::MINUS);
        break;
      case '*':
        addToken(match('=') ? TokenType::STAR_EQUAL : TokenType::STAR);
        break;
      case '%':
        addToken(match('=') ? TokenType::PERCENT_EQUAL : TokenType::PERCENT);
        break;
      case '?': addToken(TokenType::QUESTION); break;
      case ':': addToken(TokenType::COLON); break;
      case '^':
        addToken(match('=') ? TokenType::CARET_EQUAL : TokenType::CARET);
        break;
      case '~': addToken(TokenType::TILDE); break;
      case '/':
        if (match('/')) {
          while (!isAtEnd() && peek() != '\n') advance();
        } else if (match('=')) {
          addToken(TokenType::SLASH_EQUAL);
        } else {
          addToken(TokenType::SLASH);
        }
        break;
      case '=':
        addToken(match('=') ? TokenType::EQUAL_EQUAL : TokenType::EQUAL);
        break;
      case '!':
        addToken(match('=') ? TokenType::BANG_EQUAL : TokenType::BANG);
        break;
      case '<':
        if (match('<')) {
          addToken(match('=') ? TokenType::LESS_LESS_EQUAL : TokenType::LESS_LESS);
        } else {
          addToken(match('=') ? TokenType::LESS_EQUAL : TokenType::LESS);
        }
        break;
      case '>':
        if (match('>')) {
          addToken(match('=') ? TokenType::GREATER_GREATER_EQUAL
                              : TokenType::GREATER_GREATER);
        } else {
          addToken(match('=') ? TokenType::GREATER_EQUAL : TokenType::GREATER);
        }
        break;
      case '&':
        if (match('&')) addToken(TokenType::AND_AND);
        else if (match('=')) addToken(TokenType::AMPERSAND_EQUAL);
        else addToken(TokenType::AMPERSAND);
        break;
      case '|':
        if (match('|')) addToken(TokenType::OR_OR);
        else if (match('=')) addToken(TokenType::PIPE_EQUAL);
        else addToken(TokenType::PIPE);
        break;
      case '"':
        string();
        break;
      case '\'':
        character();
        break;
      default:
        if (isDigit(c)) {
          number();
        } else if (isAlpha(c)) {
          identifier();
        } else {
          diags_.error(startLine_, startCol_,
                       std::string("非法字符 '") + c + "'");
        }
        break;
    }
  }

  void number() {
    // 十六进制整数字面量：0x / 0X 后跟至少一位十六进制数字
    if (source_[start_] == '0' && (peek() == 'x' || peek() == 'X')) {
      advance();  // 消耗 x / X
      if (!isHexDigit(peek())) {
        diags_.error(startLine_, startCol_, "十六进制字面量缺少数字");
        addToken(TokenType::NUMBER, 0.0);
        return;
      }
      double value = 0.0;
      while (isHexDigit(peek())) {
        value = value * 16.0 + static_cast<double>(hexDigitValue(advance()));
      }
      addToken(TokenType::NUMBER, value);
      return;
    }

    while (isDigit(peek())) advance();
    if (peek() == '.') {
      if (isDigit(peekNext())) {
        advance();  // 小数点
        while (isDigit(peek())) advance();
      } else {
        const int dotLine = line_;
        const int dotCol = col_;
        advance();  // 消耗错误的小数点，避免后续重复报错
        diags_.error(dotLine, dotCol, "数字字面量的小数点后缺少数字");
      }
    }
    const std::string text = source_.substr(start_, current_ - start_);
    addToken(TokenType::NUMBER, std::stod(text));
  }

  void identifier() {
    while (isAlphaNumeric(peek())) advance();
    const std::string text = source_.substr(start_, current_ - start_);
    TokenType type = TokenType::IDENTIFIER;
    if (text == "let") {
      type = TokenType::LET;
    } else if (text == "fn") {
      type = TokenType::FN;
    } else if (text == "if") {
      type = TokenType::IF;
    } else if (text == "else") {
      type = TokenType::ELSE;
    } else if (text == "while") {
      type = TokenType::WHILE;
    } else if (text == "return") {
      type = TokenType::RETURN;
    } else if (text == "print") {
      type = TokenType::PRINT;
    } else if (text == "true") {
      type = TokenType::TRUE;
    } else if (text == "false") {
      type = TokenType::FALSE;
    } else if (text == "nil") {
      type = TokenType::NIL;
    }
    addToken(type);
  }

  void character() {
    int value = 0;
    int count = 0;
    while (!isAtEnd() && peek() != '\'' && peek() != '\n') {
      char ch = advance();
      if (ch == '\\') {
        if (isAtEnd() || peek() == '\n') break;
        const int escLine = line_;
        const int escCol = col_;
        const char esc = advance();
        switch (esc) {
          case 'n': ch = '\n'; break;
          case 't': ch = '\t'; break;
          case 'r': ch = '\r'; break;
          case '0': ch = '\0'; break;
          case '\\': ch = '\\'; break;
          case '\'': ch = '\''; break;
          case '"': ch = '"'; break;
          default:
            diags_.error(escLine, escCol,
                         std::string("未知字符转义 '\\") + esc + "'");
            ch = esc;
            break;
        }
      }
      value = static_cast<unsigned char>(ch);
      ++count;
    }
    if (peek() == '\'') {
      advance();
      if (count != 1) {
        diags_.error(startLine_, startCol_, "字符字面量必须只包含一个字符");
      }
      addToken(TokenType::CHAR_LITERAL, static_cast<double>(value));
    } else {
      diags_.error(startLine_, startCol_, "未闭合的字符字面量");
      addToken(TokenType::CHAR_LITERAL, static_cast<double>(value));
    }
  }

  void string() {
    std::string value;
    while (!isAtEnd() && peek() != '"' && peek() != '\n') {
      char ch = advance();
      if (ch != '\\') {
        value.push_back(ch);
        continue;
      }
      if (isAtEnd() || peek() == '\n') break;  // 未闭合，交给下方统一报错
      const int escLine = line_;
      const int escCol = col_;
      const char esc = advance();
      switch (esc) {
        case 'n': value.push_back('\n'); break;
        case 't': value.push_back('\t'); break;
        case '"': value.push_back('"'); break;
        case '\\': value.push_back('\\'); break;
        default:
          diags_.error(escLine, escCol,
                       std::string("未知转义字符 '\\") + esc + "'");
          break;
      }
    }
    if (peek() == '"') {
      advance();
      addToken(TokenType::STRING, std::move(value));
    } else {
      diags_.error(startLine_, startCol_, "未闭合字符串");
    }
  }

  void addToken(TokenType type) { addToken(type, Literal{}); }

  void addToken(TokenType type, Literal literal) {
    Token token;
    token.type = type;
    token.lexeme = source_.substr(start_, current_ - start_);
    token.line = startLine_;
    token.col = startCol_;
    token.literal = std::move(literal);
    tokens_.push_back(std::move(token));
  }

  const std::string& source_;
  DiagnosticSink& diags_;
  std::vector<Token> tokens_;
  std::size_t current_ = 0;
  std::size_t start_ = 0;
  int line_ = 1;
  int col_ = 1;
  int startLine_ = 1;
  int startCol_ = 1;
};

}  // namespace

std::vector<Token> tokenize(const std::string& source, DiagnosticSink& diags) {
  Lexer lexer(source, diags);
  return lexer.scanTokens();
}

}  // namespace mini
