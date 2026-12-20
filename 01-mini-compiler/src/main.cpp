#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "mini/c_parser.h"
#include "mini/c_typecheck.h"
#include "mini/compiler.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "mini/vm.h"
#include "mini/x64_codegen.h"

int main(int argc, char** argv) {
  bool emitX64 = false;
  bool forceC = false;
  std::string path;
  std::string outputPath;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--x64") {
      emitX64 = true;
    } else if (arg == "--c") {
      forceC = true;
    } else if (arg == "-o" && i + 1 < argc) {
      outputPath = argv[++i];
    } else if (!arg.empty() && arg[0] == '-') {
      std::cerr << "unknown option: " << arg << "\n";
      return 1;
    } else if (path.empty()) {
      path = arg;
    } else {
      std::cerr << "unexpected argument: " << arg << "\n";
      return 1;
    }
  }
  if (path.empty()) {
    std::cerr << "usage: mini <source-file> [--c] | mini --x64 <source-file> [-o out.s]\n";
    return 1;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    std::cerr << "无法打开文件: " << path << "\n";
    return 1;
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();
  const std::string source = buffer.str();

  mini::DiagnosticSink diags;
  const bool isC = forceC || mini::looksLikeCSource(source);
  const std::string lexSource =
      isC ? mini::preprocessCSource(source) : source;

  const auto tokens = mini::tokenize(lexSource, diags);
  if (diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  const auto program =
      isC ? mini::parseC(tokens, diags) : mini::parse(tokens, diags);
  if (!program || diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  if (isC) {
    mini::typecheckC(*program, diags);
    if (diags.hasErrors()) {
      diags.printTo(std::cerr, path);
      return 1;
    }
    if (diags.hasWarnings()) {
      diags.printWarningsTo(std::cerr, path);
      diags.clearWarnings();
    }
  }

  mini::resolve(*program, diags);
  if (diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  if (emitX64 && isC) {
    const std::string asmText = mini::generateX64NativeAssembly(*program);
    if (outputPath.empty()) {
      std::cout << asmText;
    } else {
      std::ofstream out(outputPath, std::ios::binary);
      if (!out) {
        std::cerr << "cannot write output: " << outputPath << "\n";
        return 1;
      }
      out << asmText;
    }
    return 0;
  }
  const mini::Module module = mini::compile(*program);
  if (emitX64) {
    const std::string asmText = mini::generateX64Assembly(module);
    if (outputPath.empty()) {
      std::cout << asmText;
    } else {
      std::ofstream out(outputPath, std::ios::binary);
      if (!out) {
        std::cerr << "cannot write output: " << outputPath << "\n";
        return 1;
      }
      out << asmText;
    }
    return 0;
  }
  const mini::InterpretResult result = mini::run(module, diags);
  if (result != mini::InterpretResult::OK) {
    diags.printTo(std::cerr, path);
    return 2;
  }
  return 0;
}
