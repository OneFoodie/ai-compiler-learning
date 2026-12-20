#include <cstdint>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

#include "mini/c_parser.h"
#include "mini/c_typecheck.h"
#include "mini/compiler.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/resolver.h"
#include "mini/vm.h"
#include "test_framework.h"

namespace {

struct CRunResult {
  int exitCode = 0;
  std::string out;
  std::string err;
  int warningCount = 0;
  int errorCount = 0;
};

CRunResult runCSource(const std::string& source) {
  CRunResult result;
  mini::DiagnosticSink diags;
  const std::string preprocessed = mini::preprocessCSource(source);
  const auto tokens = mini::tokenize(preprocessed, diags);
  std::unique_ptr<mini::Program> program;
  if (!diags.hasErrors()) {
    program = mini::parseC(tokens, diags);
  }
  if (program && !diags.hasErrors()) {
    mini::typecheckC(*program, diags);
    if (!diags.hasErrors()) {
      mini::resolve(*program, diags);
      if (!diags.hasErrors()) {
        const mini::Module module = mini::compile(*program);
        std::ostringstream captured;
        std::streambuf* oldBuffer = std::cout.rdbuf(captured.rdbuf());
        const mini::InterpretResult vmResult = mini::run(module, diags);
        std::cout.rdbuf(oldBuffer);
        result.out = captured.str();
        result.exitCode = (vmResult == mini::InterpretResult::OK) ? 0 : 2;
      } else {
        result.exitCode = 1;
      }
    } else {
      result.exitCode = 1;
    }
  } else {
    result.exitCode = 1;
  }
  std::ostringstream errStream;
  diags.printTo(errStream);
  result.err = errStream.str();
  for (const auto& d : diags.diagnostics()) {
    if (d.isWarning) {
      ++result.warningCount;
    } else {
      ++result.errorCount;
    }
  }
  return result;
}

}  // namespace

TEST(c_typed_literal_nodes) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize(
      mini::preprocessCSource(
          "int main() {\n"
          "  int a = 1;\n"
          "  unsigned int b = 1U;\n"
          "  long c = 1L;\n"
          "  unsigned long d = 1UL;\n"
          "  long long e = 2147483648;\n"
          "  unsigned long long f = 0xFFFFFFFFFFFFFFFFULL;\n"
          "  float g = 1.5f;\n"
          "  double h = 1.5;\n"
          "  long double i = 1.5L;\n"
          "  return 0;\n"
          "}\n"),
      diags);
  const auto program = mini::parseC(tokens, diags);
  CHECK_TRUE(program != nullptr);
  CHECK_FALSE(diags.hasErrors());
  if (!program) return;

  const mini::FunctionDecl* mainFn = nullptr;
  for (const auto& fn : program->functions) {
    if (fn.name == "main") mainFn = &fn;
  }
  CHECK_TRUE(mainFn != nullptr);
  if (mainFn == nullptr) return;

  std::vector<const mini::LetStmt*> lets;
  for (const auto& stmt : mainFn->body) {
    if (const auto* let = std::get_if<mini::LetStmt>(&stmt->node)) {
      lets.push_back(let);
    }
  }
  CHECK_EQ(lets.size(), static_cast<std::size_t>(9));
  if (lets.size() < 9) return;

  CHECK_TRUE(std::holds_alternative<mini::IntLiteralExpr>(
      lets[0]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::UIntLiteralExpr>(
      lets[1]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::LongLiteralExpr>(
      lets[2]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::ULongLiteralExpr>(
      lets[3]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::LongLongLiteralExpr>(
      lets[4]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::ULongLongLiteralExpr>(
      lets[5]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::FloatLiteralExpr>(
      lets[6]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::DoubleLiteralExpr>(
      lets[7]->initializer->node));
  CHECK_TRUE(std::holds_alternative<mini::LongDoubleLiteralExpr>(
      lets[8]->initializer->node));
  CHECK_FALSE(std::holds_alternative<mini::NumberExpr>(
      lets[0]->initializer->node));

  CHECK_EQ(std::get<mini::LongLongLiteralExpr>(lets[4]->initializer->node)
               .value,
           static_cast<int64_t>(INT64_C(2147483648)));
  CHECK_EQ(std::get<mini::ULongLongLiteralExpr>(lets[5]->initializer->node)
               .value,
           UINT64_C(18446744073709551615));
  CHECK_EQ(std::get<mini::FloatLiteralExpr>(lets[6]->initializer->node).value,
           1.5f);
}

TEST(c_typed_literal_runtime) {
  const auto r = runCSource(
      "int main() {\n"
      "  long long a = 2147483648;\n"
      "  unsigned int b = 0xFFFFFFFF;\n"
      "  printf(\"%lld %u\\n\", a, b);\n"
      "  return 0;\n"
      "}\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.errorCount, 0);
  CHECK_EQ(r.warningCount, 0);
  CHECK_EQ(r.out, std::string("2147483648 4294967295\n"));
}

TEST(c_widening_conversion_no_warning) {
  const auto r = runCSource(
      "int main() {\n"
      "  char c = 1;\n"
      "  int i = c;\n"
      "  long long ll = i;\n"
      "  unsigned int u = 1U;\n"
      "  long long ul = u;\n"
      "  double d = i;\n"
      "  float f = 1.0f;\n"
      "  double d2 = f;\n"
      "  printf(\"%d %lld %lld %.1f\\n\", i, ll, ul, d2);\n"
      "  return 0;\n"
      "}\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.errorCount, 0);
  CHECK_EQ(r.warningCount, 0);
  CHECK_EQ(r.out, std::string("1 1 1 1.0\n"));
}

TEST(c_narrowing_conversion_warning) {
  const auto r = runCSource(
      "int main() {\n"
      "  long long big = 2147483648;\n"
      "  int small = big;\n"
      "  long long widen = small;\n"
      "  double d = small;\n"
      "  float f = d;\n"
      "  char c = small;\n"
      "  unsigned char uc = 255;\n"
      "  long long explicitCast = (int)big;\n"
      "  printf(\"%lld %d %lld %d\\n\", big, small, widen, c);\n"
      "  return 0;\n"
      "}\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.errorCount, 0);
  CHECK_EQ(r.warningCount, 3);
  CHECK_TRUE(r.err.find("隐式窄化转换") != std::string::npos);
  CHECK_TRUE(r.err.find("long long") != std::string::npos);
  CHECK_TRUE(r.err.find("double") != std::string::npos);
  CHECK_EQ(r.out, std::string("2147483648 -2147483648 -2147483648 0\n"));
}

TEST(c_explicit_cast_no_narrowing_warning) {
  const auto r = runCSource(
      "int main() {\n"
      "  long long big = 2147483648;\n"
      "  int small = (int)big;\n"
      "  float f = (float)1.5;\n"
      "  printf(\"%d %.1f\\n\", small, (double)f);\n"
      "  return 0;\n"
      "}\n");
  CHECK_EQ(r.exitCode, 0);
  CHECK_EQ(r.warningCount, 0);
  CHECK_EQ(r.out, std::string("-2147483648 1.5\n"));
}
