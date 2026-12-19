#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "llvm_emitter.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"

int main(int argc, char** argv) {
  std::string path;
  std::string outPath;
  if (argc == 2) {
    path = argv[1];
  } else if (argc == 4 && std::string(argv[2]) == "-o") {
    path = argv[1];
    outPath = argv[3];
  } else {
    std::cerr << "usage: mini-llvm <source-file> [-o <output.ll>]\n";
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

  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  const auto program = mini::parse(tokens, diags);
  if (!program || diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  mini::resolve(*program, diags);
  if (diags.hasErrors()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  const std::string ir = mini::emitLlvmIr(*program, diags);
  if (diags.hasErrors() || ir.empty()) {
    diags.printTo(std::cerr, path);
    return 1;
  }

  if (outPath.empty()) {
    std::cout << ir;
    return 0;
  }
  std::ofstream out(outPath, std::ios::binary);
  if (!out) {
    std::cerr << "无法写入文件: " << outPath << "\n";
    return 1;
  }
  out << ir;
  return 0;
}
