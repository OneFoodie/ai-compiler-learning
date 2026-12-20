#pragma once

#include <string>
#include <variant>

namespace mini {

enum class TokenType {
  LEFT_PAREN,
  RIGHT_PAREN,
  LEFT_BRACE,
  RIGHT_BRACE,
  LEFT_BRACKET,
  RIGHT_BRACKET,
  DOT,
  ARROW,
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
  CHAR_LITERAL,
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
  PLUS_PLUS,
  MINUS_MINUS,
  PLUS_EQUAL,
  MINUS_EQUAL,
  STAR_EQUAL,
  SLASH_EQUAL,
  PERCENT_EQUAL,
  AMPERSAND_EQUAL,
  PIPE_EQUAL,
  CARET_EQUAL,
  LESS_LESS_EQUAL,
  GREATER_GREATER_EQUAL,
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
