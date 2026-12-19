#pragma once

#include <string>
#include <variant>

namespace mini {

enum class TokenType {
  LEFT_PAREN,
  RIGHT_PAREN,
  LEFT_BRACE,
  RIGHT_BRACE,
  COMMA,
  SEMICOLON,
  PLUS,
  MINUS,
  STAR,
  SLASH,
  PERCENT,
  EQUAL,
  EQUAL_EQUAL,
  BANG,
  BANG_EQUAL,
  LESS,
  LESS_EQUAL,
  LESS_LESS,
  GREATER,
  GREATER_EQUAL,
  GREATER_GREATER,
  AMPERSAND,
  AND_AND,
  PIPE,
  OR_OR,
  CARET,
  TILDE,
  QUESTION,
  COLON,
  IDENTIFIER,
  NUMBER,
  STRING,
  LET,
  FN,
  IF,
  ELSE,
  WHILE,
  RETURN,
  PRINT,
  TRUE,
  FALSE,
  NIL,
  END_OF_FILE
};

using Literal = std::variant<std::monostate, double, std::string>;

struct Token {
  TokenType type = TokenType::END_OF_FILE;
  std::string lexeme;
  int line = 1;
  int col = 1;
  Literal literal{};
};

const char* tokenTypeName(TokenType type);

}  // namespace mini
