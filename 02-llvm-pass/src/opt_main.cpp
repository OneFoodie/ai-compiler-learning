#include <fstream>
#include <iostream>
#include <sstream>
#include <string>

#include "ir_optimizer.h"

int main(int argc, char** argv) {
  std::string inPath;
  std::string outPath;
  bool liveness = false;
  bool loopAccess = false;
  bool stats = false;

  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "--liveness") {
      liveness = true;
    } else if (arg == "--loop-access") {
      loopAccess = true;
    } else if (arg == "--stats") {
      stats = true;
    } else if (arg == "-o" && i + 1 < argc) {
      outPath = argv[++i];
    } else if (!arg.empty() && arg[0] == '-') {
      std::cerr << "usage: mini_opt <input.ll> [-o <output.ll>] [--liveness] [--loop-access] [--stats]\n";
      return 1;
    } else if (inPath.empty()) {
      inPath = arg;
    } else {
      std::cerr << "usage: mini_opt <input.ll> [-o <output.ll>] [--liveness] [--loop-access] [--stats]\n";
      return 1;
    }
  }
  if (inPath.empty()) {
    std::cerr << "usage: mini_opt <input.ll> [-o <output.ll>] [--liveness] [--loop-access] [--stats]\n";
    return 1;
  }

  std::ifstream in(inPath, std::ios::binary);
  if (!in) {
    std::cerr << "无法打开文件: " << inPath << "\n";
    return 1;
  }
  std::ostringstream buffer;
  buffer << in.rdbuf();

  mini::OptimizeOptions options;
  options.analyzeLiveness = liveness;
  options.analyzeLoopAccess = loopAccess;
  const mini::OptimizeResult result = mini::optimizeLlvmIr(buffer.str(), options);
  if (result.ir.empty()) {
    std::cerr << "IR 解析失败（输入需为 mini_llvm 生成的 LLVM IR）\n";
    return 1;
  }

  if (stats) {
    std::cerr << "mini_opt: promoted=" << result.promoted
              << " inlined=" << result.inlinedCalls
              << " unrolled=" << result.unrolledLoops << "/"
              << result.unrolledIterations
              << " gvn=" << result.gvnRedundant
              << " licm=" << result.licmHoisted
              << " lsr=" << result.lsrReduced
              << " folded=" << result.folded
              << " removed=" << result.removed << "\n";
  }
  if (liveness) {
    std::cerr << result.liveness;
  }
  if (loopAccess) {
    std::cerr << result.loopAccess;
  }

  if (outPath.empty()) {
    std::cout << result.ir;
    return 0;
  }
  std::ofstream out(outPath, std::ios::binary);
  if (!out) {
    std::cerr << "无法写入文件: " << outPath << "\n";
    return 1;
  }
  out << result.ir;
  return 0;
}
