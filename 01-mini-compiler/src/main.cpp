#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "mini/compiler.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "mini/vm.h"

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: mini <source-file>\n";
    return 1;
  }
  const std::string path = argv[1];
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

  const mini::Module module = mini::compile(*program);
  const mini::InterpretResult result = mini::run(module, diags);
  if (result != mini::InterpretResult::OK) {
    diags.printTo(std::cerr, path);
    return 2;
  }
  return 0;
}
