#include <cstddef>
#include <string>

#include "mini/compiler.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "test_framework.h"

namespace {

bool compileSource(const std::string& source, mini::Module& out,
                   mini::DiagnosticSink& diags) {
  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) return false;
  const auto program = mini::parse(tokens, diags);
  if (!program || diags.hasErrors()) return false;
  mini::resolve(*program, diags);
  if (diags.hasErrors()) return false;
  out = mini::compile(*program);
  return true;
}

bool allJumpsInBounds(const mini::Chunk& chunk) {
  const int size = static_cast<int>(chunk.code.size());
  for (const auto& inst : chunk.code) {
    if (inst.op == mini::OpCode::JUMP ||
        inst.op == mini::OpCode::JUMP_IF_FALSE) {
      // 目标为指令下标，允许等于 size（跳到代码末尾结束 main）
      if (inst.a < 0 || inst.a > size) return false;
    }
  }
  return true;
}

}  // namespace

TEST(compiler_let_and_print) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource("let x = 1; print x;", module, diags));

  const auto& code = module.main.code;
  CHECK_EQ(code.size(), static_cast<std::size_t>(5));
  CHECK_TRUE(code[0].op == mini::OpCode::CONSTANT);
  CHECK_TRUE(code[1].op == mini::OpCode::SET_GLOBAL);
  CHECK_EQ(code[1].a, 0);
  CHECK_TRUE(code[2].op == mini::OpCode::POP);
  CHECK_TRUE(code[3].op == mini::OpCode::GET_GLOBAL);
  CHECK_EQ(code[3].a, 0);
  CHECK_TRUE(code[4].op == mini::OpCode::PRINT);

  const std::string text = mini::disassemble(module);
  CHECK_TRUE(text.find("SET_GLOBAL") != std::string::npos);
  CHECK_TRUE(text.find("; x") != std::string::npos);
}

TEST(compiler_arithmetic_precedence) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource("let x = 1 + 2 * 3;", module, diags));

  const auto& code = module.main.code;
  CHECK_EQ(code.size(), static_cast<std::size_t>(7));
  CHECK_TRUE(code[3].op == mini::OpCode::MULTIPLY);
  CHECK_TRUE(code[4].op == mini::OpCode::ADD);
  CHECK_TRUE(code[5].op == mini::OpCode::SET_GLOBAL);
  CHECK_TRUE(code[6].op == mini::OpCode::POP);
}

TEST(compiler_local_slots) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource("{ let a = 1; let b = 2; a = b; print a; }",
                           module, diags));

  const auto& code = module.main.code;
  CHECK_EQ(code.size(), static_cast<std::size_t>(11));
  CHECK_TRUE(code[1].op == mini::OpCode::SET_LOCAL);
  CHECK_EQ(code[1].a, 0);
  CHECK_TRUE(code[4].op == mini::OpCode::SET_LOCAL);
  CHECK_EQ(code[4].a, 1);
  CHECK_TRUE(code[6].op == mini::OpCode::GET_LOCAL);
  CHECK_EQ(code[6].a, 1);
  CHECK_TRUE(code[7].op == mini::OpCode::SET_LOCAL);
  CHECK_EQ(code[7].a, 0);
  CHECK_TRUE(code[9].op == mini::OpCode::GET_LOCAL);
  CHECK_EQ(code[9].a, 0);
  CHECK_TRUE(code[10].op == mini::OpCode::PRINT);
}

TEST(compiler_conditional_expression_jumps) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource("let x = 0; print true ? (x = 2) : 0;",
                           module, diags));
  bool hasConditionalJump = false;
  bool hasJump = false;
  for (const auto& inst : module.main.code) {
    if (inst.op == mini::OpCode::JUMP_IF_FALSE) hasConditionalJump = true;
    if (inst.op == mini::OpCode::JUMP) hasJump = true;
  }
  CHECK_TRUE(hasConditionalJump);
  CHECK_TRUE(hasJump);
  CHECK_TRUE(allJumpsInBounds(module.main));
}

TEST(compiler_disassembly_golden_let_and_print) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource("let x = 1;\nprint x;\n", module, diags));

  const std::string expected =
      "== main ==\n"
      "0000 CONSTANT 0 ; 1 @ 1:9\n"
      "0001 SET_GLOBAL 0 ; x @ 1:5\n"
      "0002 POP @ 1:5\n"
      "0003 GET_GLOBAL 0 ; x @ 2:7\n"
      "0004 PRINT @ 2:1\n";
  CHECK_EQ(mini::disassemble(module), expected);
}

TEST(compiler_disassembly_golden_function) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource(
      "fn add(a, b) {\n"
      "  return a + b;\n"
      "}\n"
      "print add(1, 2);\n",
      module, diags));

  const std::string expected =
      "== main ==\n"
      "0000 CONSTANT 0 ; 1 @ 4:11\n"
      "0001 CONSTANT 1 ; 2 @ 4:14\n"
      "0002 CALL 0 2 ; add @ 4:7\n"
      "0003 PRINT @ 4:1\n"
      "== fn add ==\n"
      "0000 GET_LOCAL 0 @ 2:10\n"
      "0001 GET_LOCAL 1 @ 2:14\n"
      "0002 ADD @ 2:12\n"
      "0003 RETURN @ 2:3\n"
      "0004 NIL @ 1:4\n"
      "0005 RETURN @ 1:4\n";
  CHECK_EQ(mini::disassemble(module), expected);
}

TEST(compiler_control_flow_jumps_in_bounds) {
  mini::DiagnosticSink diags;
  mini::Module module;
  CHECK_TRUE(compileSource(
      "let i = 0;\n"
      "while (i < 3) {\n"
      "  if (i == 1) { i = i + 1; } else { i = i + 2; }\n"
      "}\n",
      module, diags));
  CHECK_TRUE(allJumpsInBounds(module.main));
}

TEST(compiler_logical_operators_use_short_circuit_jumps) {
  mini::DiagnosticSink diags;
  mini::Module andModule;
  CHECK_TRUE(compileSource("print false && true;", andModule, diags));
  bool hasConditionalJump = false;
  bool hasJump = false;
  for (const auto& inst : andModule.main.code) {
    if (inst.op == mini::OpCode::JUMP_IF_FALSE) hasConditionalJump = true;
    if (inst.op == mini::OpCode::JUMP) hasJump = true;
  }
  CHECK_TRUE(hasConditionalJump);
  CHECK_TRUE(hasJump);
  CHECK_TRUE(allJumpsInBounds(andModule.main));

  mini::Module orModule;
  CHECK_TRUE(compileSource("print true || false;", orModule, diags));
  bool hasConditionalJumpOr = false;
  bool hasJumpOr = false;
  for (const auto& inst : orModule.main.code) {
    if (inst.op == mini::OpCode::JUMP_IF_FALSE) hasConditionalJumpOr = true;
    if (inst.op == mini::OpCode::JUMP) hasJumpOr = true;
  }
  CHECK_TRUE(hasConditionalJumpOr);
  CHECK_TRUE(hasJumpOr);
  CHECK_TRUE(allJumpsInBounds(orModule.main));
}
