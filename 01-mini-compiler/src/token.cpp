#include "mini/token.h"

namespace mini {

const char* tokenTypeName(TokenType type) {
  switch (type) {
    case TokenType::LEFT_PAREN: return "LEFT_PAREN";
    case TokenType::RIGHT_PAREN: return "RIGHT_PAREN";
    case TokenType::LEFT_BRACE: return "LEFT_BRACE";
    case TokenType::RIGHT_BRACE: return "RIGHT_BRACE";
    case TokenType::LEFT_BRACKET: return "LEFT_BRACKET";
    case TokenType::RIGHT_BRACKET: return "RIGHT_BRACKET";
    case TokenType::DOT: return "DOT";
    case TokenType::ARROW: return "ARROW";
    case TokenType::COMMA: return "COMMA";
    case TokenType::SEMICOLON: return "SEMICOLON";
    case TokenType::PLUS: return "PLUS";
    case TokenType::MINUS: return "MINUS";
    case TokenType::STAR: return "STAR";
    case TokenType::SLASH: return "SLASH";
    case TokenType::PERCENT: return "PERCENT";
    case TokenType::EQUAL: return "EQUAL";
    case TokenType::EQUAL_EQUAL: return "EQUAL_EQUAL";
    case TokenType::BANG: return "BANG";
    case TokenType::BANG_EQUAL: return "BANG_EQUAL";
    case TokenType::LESS: return "LESS";
    case TokenType::LESS_EQUAL: return "LESS_EQUAL";
    case TokenType::LESS_LESS: return "LESS_LESS";
    case TokenType::GREATER: return "GREATER";
    case TokenType::GREATER_EQUAL: return "GREATER_EQUAL";
    case TokenType::GREATER_GREATER: return "GREATER_GREATER";
    case TokenType::AMPERSAND: return "AMPERSAND";
    case TokenType::AND_AND: return "AND_AND";
    case TokenType::PIPE: return "PIPE";
    case TokenType::OR_OR: return "OR_OR";
    case TokenType::CARET: return "CARET";
    case TokenType::TILDE: return "TILDE";
    case TokenType::QUESTION: return "QUESTION";
    case TokenType::COLON: return "COLON";
    case TokenType::IDENTIFIER: return "IDENTIFIER";
    case TokenType::NUMBER: return "NUMBER";
    case TokenType::STRING: return "STRING";
    case TokenType::CHAR_LITERAL: return "CHAR_LITERAL";
    case TokenType::LET: return "LET";
    case TokenType::FN: return "FN";
    case TokenType::IF: return "IF";
    case TokenType::ELSE: return "ELSE";
    case TokenType::WHILE: return "WHILE";
    case TokenType::RETURN: return "RETURN";
    case TokenType::PRINT: return "PRINT";
    case TokenType::TRUE: return "TRUE";
    case TokenType::FALSE: return "FALSE";
    case TokenType::NIL: return "NIL";
    case TokenType::PLUS_PLUS: return "PLUS_PLUS";
    case TokenType::MINUS_MINUS: return "MINUS_MINUS";
    case TokenType::PLUS_EQUAL: return "PLUS_EQUAL";
    case TokenType::MINUS_EQUAL: return "MINUS_EQUAL";
    case TokenType::STAR_EQUAL: return "STAR_EQUAL";
    case TokenType::SLASH_EQUAL: return "SLASH_EQUAL";
    case TokenType::PERCENT_EQUAL: return "PERCENT_EQUAL";
    case TokenType::AMPERSAND_EQUAL: return "AMPERSAND_EQUAL";
    case TokenType::PIPE_EQUAL: return "PIPE_EQUAL";
    case TokenType::CARET_EQUAL: return "CARET_EQUAL";
    case TokenType::LESS_LESS_EQUAL: return "LESS_LESS_EQUAL";
    case TokenType::GREATER_GREATER_EQUAL: return "GREATER_GREATER_EQUAL";
    case TokenType::END_OF_FILE: return "END_OF_FILE";
    default: return "UNKNOWN";
  }
}

}  // namespace mini
