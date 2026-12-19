#include "mini_passes.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/Transforms/Utils/Local.h"

using namespace llvm;

namespace mini {

PreservedAnalyses MiniDCEPass::run(Function &F,
                                   FunctionAnalysisManager &) {
  if (F.isDeclaration()) return PreservedAnalyses::all();

  // WeakTrackingVH：指令被删除后句柄自动置空，避免工作集里的悬空指针
  SmallVector<WeakTrackingVH, 32> Worklist;
  for (BasicBlock &BB : F) {
    for (Instruction &I : BB) Worklist.push_back(&I);
  }

  unsigned Count = 0;
  while (!Worklist.empty()) {
    Value *V = Worklist.pop_back_val();
    Instruction *I = dyn_cast_or_null<Instruction>(V);
    if (!I || !I->getParent()) continue;
    if (!isInstructionTriviallyDead(I)) continue;

    SmallVector<Instruction *, 4> Operands;
    for (Value *Op : I->operands()) {
      if (auto *OpInst = dyn_cast<Instruction>(Op)) Operands.push_back(OpInst);
    }

    I->eraseFromParent();
    ++Count;

    // 删除一条指令后，其操作数的使用者可能归零，放入工作集继续检查
    for (Instruction *OpInst : Operands) Worklist.push_back(OpInst);
  }

  if (Stats) Stats->dceRemoved += Count;
  if (Count == 0) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
