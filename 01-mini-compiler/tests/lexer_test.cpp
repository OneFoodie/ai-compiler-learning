#include <string>
#include <variant>
#include <vector>

#include "mini/lexer.h"
#include "test_framework.h"

namespace {

bool hasMessageContaining(const mini::DiagnosticSink& diags,
                          const std::string& needle) {
  for (const auto& d : diags.diagnostics()) {
    if (d.message.find(needle) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

TEST(lexer_keywords_and_identifiers) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize("let iffy = 1; print iffy;", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(9));
  CHECK_TRUE(tokens[0].type == mini::TokenType::LET);
  CHECK_TRUE(tokens[1].type == mini::TokenType::IDENTIFIER);
  CHECK_EQ(tokens[1].lexeme, std::string("iffy"));
  CHECK_TRUE(tokens[2].type == mini::TokenType::EQUAL);
  CHECK_TRUE(tokens[3].type == mini::TokenType::NUMBER);
  CHECK_TRUE(tokens[4].type == mini::TokenType::SEMICOLON);
  CHECK_TRUE(tokens[5].type == mini::TokenType::PRINT);
  CHECK_TRUE(tokens[6].type == mini::TokenType::IDENTIFIER);
  CHECK_TRUE(tokens[7].type == mini::TokenType::SEMICOLON);
  CHECK_TRUE(tokens[8].type == mini::TokenType::END_OF_FILE);
}

TEST(lexer_numbers_and_strings) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize("42 3.5 \"hi\\n\"", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(4));

  CHECK_TRUE(tokens[0].type == mini::TokenType::NUMBER);
  CHECK_EQ(std::get<double>(tokens[0].literal), 42.0);
  CHECK_TRUE(tokens[1].type == mini::TokenType::NUMBER);
  CHECK_EQ(std::get<double>(tokens[1].literal), 3.5);

  CHECK_TRUE(tokens[2].type == mini::TokenType::STRING);
  CHECK_EQ(std::get<std::string>(tokens[2].literal), std::string("hi\n"));
}

TEST(lexer_hex_numbers) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize("0x16 0Xff 0x0", diags);
  CHECK_FALSE(diags.hasErrors());
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(4));

  CHECK_TRUE(tokens[0].type == mini::TokenType::NUMBER);
  CHECK_EQ(tokens[0].lexeme, std::string("0x16"));
  CHECK_EQ(std::get<double>(tokens[0].literal), 22.0);

  CHECK_TRUE(tokens[1].type == mini::TokenType::NUMBER);
  CHECK_EQ(tokens[1].lexeme, std::string("0Xff"));
  CHECK_EQ(std::get<double>(tokens[1].literal), 255.0);

  CHECK_TRUE(tokens[2].type == mini::TokenType::NUMBER);
  CHECK_EQ(std::get<double>(tokens[2].literal), 0.0);

  CHECK_TRUE(tokens[3].type == mini::TokenType::END_OF_FILE);
}

TEST(lexer_hex_number_requires_digits) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize("0x", diags);
  CHECK_TRUE(diags.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags, "十六进制字面量缺少数字"));
  CHECK_EQ(diags.diagnostics()[0].line, 1);
  CHECK_EQ(diags.diagnostics()[0].col, 1);
  // 仍产出一个 NUMBER(0) 以便后续阶段继续报错检查
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(2));
  CHECK_TRUE(tokens[0].type == mini::TokenType::NUMBER);
}

TEST(lexer_operators_longest_match) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize(
      "<= < << == = != ! >= > >> && || & | ^ ~ % ? : + - * / ( ) { } , ;",
      diags);
  CHECK_FALSE(diags.hasErrors());

  const std::vector<mini::TokenType> expected = {
      mini::TokenType::LESS_EQUAL,      mini::TokenType::LESS,
      mini::TokenType::LESS_LESS,       mini::TokenType::EQUAL_EQUAL,
      mini::TokenType::EQUAL,           mini::TokenType::BANG_EQUAL,
      mini::TokenType::BANG,            mini::TokenType::GREATER_EQUAL,
      mini::TokenType::GREATER,         mini::TokenType::GREATER_GREATER,
      mini::TokenType::AND_AND,         mini::TokenType::OR_OR,
      mini::TokenType::AMPERSAND,       mini::TokenType::PIPE,
      mini::TokenType::CARET,           mini::TokenType::TILDE,
      mini::TokenType::PERCENT,         mini::TokenType::QUESTION,
      mini::TokenType::COLON,           mini::TokenType::PLUS,
      mini::TokenType::MINUS,           mini::TokenType::STAR,
      mini::TokenType::SLASH,           mini::TokenType::LEFT_PAREN,
      mini::TokenType::RIGHT_PAREN,     mini::TokenType::LEFT_BRACE,
      mini::TokenType::RIGHT_BRACE,     mini::TokenType::COMMA,
      mini::TokenType::SEMICOLON,
  };
  CHECK_EQ(tokens.size(), expected.size() + 1);
  for (std::size_t i = 0; i < expected.size(); ++i) {
    if (tokens[i].type != expected[i]) {
      ++mini::test::failureCount();
      std::cerr << "  token[" << i << "] expected " << mini::tokenTypeName(expected[i])
                << ", got " << mini::tokenTypeName(tokens[i].type) << "\n";
    }
  }
}

TEST(lexer_comments_and_positions) {
  mini::DiagnosticSink diags;
  const auto tokens =
      mini::tokenize("let x = 1; // comment\nprint x;", diags);
  CHECK_FALSE(diags.hasErrors());
  // let, x, =, 1, ;, print, x, ;, EOF
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(9));
  CHECK_EQ(tokens[3].line, 1);
  CHECK_EQ(tokens[3].col, 9);
  CHECK_TRUE(tokens[5].type == mini::TokenType::PRINT);
  CHECK_EQ(tokens[5].line, 2);
  CHECK_EQ(tokens[5].col, 1);
}

TEST(lexer_errors_recover_and_report_position) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize("@ 1", diags);
  CHECK_TRUE(diags.hasErrors());
  CHECK_EQ(diags.diagnostics().size(), static_cast<std::size_t>(1));
  CHECK_EQ(diags.diagnostics()[0].line, 1);
  CHECK_EQ(diags.diagnostics()[0].col, 1);
  CHECK_TRUE(hasMessageContaining(diags, "非法字符"));
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(2));
  CHECK_TRUE(tokens[0].type == mini::TokenType::NUMBER);
  CHECK_EQ(std::get<double>(tokens[0].literal), 1.0);
}

TEST(lexer_unterminated_string_and_bad_escape) {
  mini::DiagnosticSink diags1;
  mini::tokenize("\"abc", diags1);
  CHECK_TRUE(diags1.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags1, "未闭合字符串"));

  mini::DiagnosticSink diags2;
  const auto tokens = mini::tokenize("\"a\\x\"", diags2);
  CHECK_TRUE(diags2.hasErrors());
  CHECK_TRUE(hasMessageContaining(diags2, "未知转义字符"));
  CHECK_EQ(tokens.size(), static_cast<std::size_t>(2));
  CHECK_TRUE(tokens[0].type == mini::TokenType::STRING);
}
