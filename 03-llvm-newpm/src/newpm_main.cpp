#include "mini_passes.h"

#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/IRReader/IRReader.h"
#include "llvm/Support/Error.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

namespace {

const char *kDefaultPipeline =
    "mini-global-to-ssa,function(mini-mem2reg),mini-inline,"
    "function(mini-sccp,mini-gvn,mini-licm,mini-lsr,mini-fold,mini-dce,"
    "mini-adce,mini-unroll,mini-loop-vectorize)";

void printUsage(const char *Prog) {
  llvm::errs()
      << "用法: " << Prog << " <input.ll> [-o out.ll] [--passes=<pipeline>] [--stats]\n"
      << "  默认 pipeline: " << kDefaultPipeline << "\n"
      << "  自定义 pass: mini-inline(module) / mini-mem2reg / mini-sccp / mini-gvn / mini-licm /\n"
      << "               mini-lsr / mini-fold / mini-dce / mini-adce / mini-unroll / mini-loop-vectorize\n"
      << "  也可混用 LLVM 内置 pass，例如 --passes=\"function(instcombine,mini-gvn)\"\n";
}

}  // namespace

int main(int argc, char **argv) {
  std::string InputFile;
  std::string OutputFile;
  std::string Pipeline = kDefaultPipeline;
  bool ShowStats = false;

  for (int i = 1; i < argc; ++i) {
    llvm::StringRef Arg(argv[i]);
    if (Arg == "-h" || Arg == "--help") {
      printUsage(argv[0]);
      return 0;
    } else if (Arg == "--stats") {
      ShowStats = true;
    } else if (Arg == "-o") {
      if (i + 1 >= argc) {
        llvm::errs() << "-o 需要一个输出路径\n";
        return 1;
      }
      OutputFile = argv[++i];
    } else if (Arg.starts_with("--passes=")) {
      Pipeline = Arg.substr(9).str();
    } else if (Arg == "--passes" || Arg == "-passes") {
      if (i + 1 >= argc) {
        llvm::errs() << "--passes 需要一个 pipeline 字符串\n";
        return 1;
      }
      Pipeline = argv[++i];
    } else if (Arg.starts_with("-")) {
      llvm::errs() << "未知参数: " << Arg << "\n";
      printUsage(argv[0]);
      return 1;
    } else if (InputFile.empty()) {
      InputFile = Arg.str();
    } else {
      llvm::errs() << "多余的位置参数: " << Arg << "\n";
      return 1;
    }
  }

  if (InputFile.empty()) {
    printUsage(argv[0]);
    return 1;
  }

  llvm::LLVMContext Context;
  llvm::SMDiagnostic Err;
  std::unique_ptr<llvm::Module> M = llvm::parseIRFile(InputFile, Err, Context);
  if (!M) {
    Err.print(argv[0], llvm::errs());
    return 1;
  }

  mini::PassStats Stats;
  if (llvm::Error E = mini::runMiniPipeline(*M, Pipeline, &Stats)) {
    llvm::errs() << "pipeline 解析/运行失败: " << llvm::toString(std::move(E)) << "\n";
    return 1;
  }

  std::string VerifyMsg;
  llvm::raw_string_ostream VerifyOS(VerifyMsg);
  if (llvm::verifyModule(*M, &VerifyOS)) {
    VerifyOS.flush();
    llvm::errs() << "优化后模块验证失败:\n" << VerifyMsg;
    return 1;
  }

  if (OutputFile.empty()) {
    M->print(llvm::outs(), nullptr);
  } else {
    std::error_code EC;
    llvm::raw_fd_ostream OS(OutputFile, EC, llvm::sys::fs::OF_None);
    if (EC) {
      llvm::errs() << "无法写入 " << OutputFile << ": " << EC.message() << "\n";
      return 1;
    }
    M->print(OS, nullptr);
  }

  if (ShowStats) {
    llvm::errs() << "mini-newpm stats: gvn=" << Stats.gvnRedundant
                 << " licm=" << Stats.licmHoisted
                 << " folded=" << Stats.folded
                 << " dce=" << Stats.dceRemoved
                 << " sccp=" << Stats.sccpConsts
                 << " sccpBranches=" << Stats.sccpBranches
                 << " adce=" << Stats.adceRemoved
                 << " adceBranches=" << Stats.adceBranches
                 << " vecLoops=" << Stats.vectorizedLoops
                 << " vecInsts=" << Stats.vectorizedInsts
                 << " mem2reg=" << Stats.mem2regPromoted
                 << " mem2regPhis=" << Stats.mem2regPhis
                 << " inlined=" << Stats.inlinedCalls
                 << " lsr=" << Stats.lsrReduced
                 << " unrollLoops=" << Stats.unrolledLoops
                 << " unrollIters=" << Stats.unrolledIterations
                 << " globals=" << Stats.globalsPromoted << "\n";
  }
  return 0;
}
