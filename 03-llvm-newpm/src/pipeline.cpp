#include "mini_passes.h"

#include "llvm/Analysis/CGSCCPassManager.h"
#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/IR/Module.h"
#include "llvm/Passes/PassBuilder.h"

using namespace llvm;

namespace mini {

Error runMiniPipeline(Module &M, StringRef Pipeline, PassStats *Stats) {
  PassBuilder PB(M.getContext());

  // 像真正的插件一样把自定义 pass 注册到 New Pass Manager 的解析器
  PB.registerPipelineParsingCallback(
      [Stats](StringRef Name, FunctionPassManager &FPM,
              ArrayRef<PassBuilder::PipelineElement>) {
        if (Name == "mini-gvn") {
          FPM.addPass(MiniGVNPass(Stats));
          return true;
        }
        if (Name == "mini-licm") {
          FPM.addPass(MiniLICMPass(Stats));
          return true;
        }
        if (Name == "mini-fold") {
          FPM.addPass(MiniConstFoldPass(Stats));
          return true;
        }
        if (Name == "mini-dce") {
          FPM.addPass(MiniDCEPass(Stats));
          return true;
        }
        if (Name == "mini-sccp") {
          FPM.addPass(MiniSCCPPass(Stats));
          return true;
        }
        if (Name == "mini-adce") {
          FPM.addPass(MiniADCEPass(Stats));
          return true;
        }
        if (Name == "mini-loop-vectorize") {
          FPM.addPass(MiniLoopVectorizePass(Stats));
          return true;
        }
        if (Name == "mini-mem2reg") {
          FPM.addPass(MiniMem2RegPass(Stats));
          return true;
        }
        if (Name == "mini-lsr") {
          FPM.addPass(MiniLSRPass(Stats));
          return true;
        }
        if (Name == "mini-unroll") {
          FPM.addPass(MiniUnrollPass(Stats));
          return true;
        }
        return false;
      });

  // 内联是跨函数的 ModulePass，注册到模块级 pipeline 解析回调
  PB.registerPipelineParsingCallback(
      [Stats](StringRef Name, ModulePassManager &MPM,
              ArrayRef<PassBuilder::PipelineElement>) {
        if (Name == "mini-inline") {
          MPM.addPass(MiniInlinePass(Stats));
          return true;
        }
        if (Name == "mini-global-to-ssa") {
          MPM.addPass(MiniGlobalToSSAPass(Stats));
          return true;
        }
        return false;
      });

  LoopAnalysisManager LAM;
  FunctionAnalysisManager FAM;
  CGSCCAnalysisManager CGAM;
  ModuleAnalysisManager MAM;

  PB.registerModuleAnalyses(MAM);
  PB.registerCGSCCAnalyses(CGAM);
  PB.registerFunctionAnalyses(FAM);
  PB.registerLoopAnalyses(LAM);
  PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

  ModulePassManager MPM;
  if (Error E = PB.parsePassPipeline(MPM, Pipeline)) return E;

  MPM.run(M, MAM);
  return Error::success();
}

}  // namespace mini
