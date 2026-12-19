#include "mini_passes.h"
#include "pass_utils.h"

#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"

using namespace llvm;

namespace mini {

PreservedAnalyses MiniConstFoldPass::run(Function &F,
                                         FunctionAnalysisManager &) {
  if (F.isDeclaration()) return PreservedAnalyses::all();

  const DataLayout &DL = F.getParent()->getDataLayout();
  unsigned Count = 0;

  for (BasicBlock &BB : F) {
    for (auto BI = BB.begin(), BE = BB.end(); BI != BE;) {
      Instruction &I = *BI++;
      if (!isPureOpcode(I.getOpcode())) continue;
      if (I.isTerminator() || I.mayReadOrWriteMemory() || isa<PHINode>(&I))
        continue;

      Constant *C = ConstantFoldInstruction(&I, DL);
      if (!C || C->getType() != I.getType()) continue;
      // 保守：不把可能由 UB 折叠出的 poison/undef 写回
      if (isa<UndefValue>(C) || isa<PoisonValue>(C)) continue;

      I.replaceAllUsesWith(C);
      I.eraseFromParent();
      ++Count;
    }
  }

  if (Stats) Stats->folded += Count;
  if (Count == 0) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
