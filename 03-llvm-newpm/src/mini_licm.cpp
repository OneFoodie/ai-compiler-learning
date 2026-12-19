#include "mini_passes.h"
#include "pass_utils.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemoryLocation.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/LoopUtils.h"

#include <vector>

using namespace llvm;

namespace mini {
namespace {

// 操作数是否全部在循环外定义（或在之前的轮次中已被移到 preheader）
bool operandsInvariant(const Instruction &I, const Loop &L) {
  for (const Use &U : I.operands()) {
    if (auto *OpInst = dyn_cast<Instruction>(U.get())) {
      if (L.contains(OpInst->getParent())) return false;
    }
  }
  return true;
}

bool isHoistablePure(const Instruction &I, const DominatorTree &DT) {
  if (!isPureOpcode(I.getOpcode())) return false;
  if (I.isTerminator() || I.mayReadOrWriteMemory() || isa<PHINode>(&I))
    return false;
  // 外提到 preheader 可能让指令在“零次迭代”的路径上执行，必须可安全推测执行
  // （例如 sdiv 除数未知时不会外提）
  return isSafeToSpeculativelyExecute(&I, nullptr, nullptr, &DT);
}

// load 外提：指针循环不变、最终底层对象是明确存在的 alloca/global（支持数组 GEP），
// load 可安全推测执行，且循环内没有任何指令可能修改该位置（用 AAResults 的 ModRef 查询判断）。
bool canHoistLoad(const LoadInst &LI, const Loop &L, AAResults &AA,
                  const DominatorTree &DT) {
  if (!LI.isSimple()) return false;  // volatile / atomic 不处理

  const Value *Ptr = LI.getPointerOperand();
  if (auto *PtrInst = dyn_cast<Instruction>(Ptr)) {
    if (L.contains(PtrInst->getParent())) return false;
  }
  // 允许 GEP 到数组/结构体成员：沿 GEP/指针转换找底层对象
  const Value *Base = getUnderlyingObject(Ptr);
  if (!isa<AllocaInst>(Base) && !isa<GlobalVariable>(Base)) return false;
  if (!isSafeToSpeculativelyExecute(&LI, nullptr, nullptr, &DT)) return false;

  const MemoryLocation Loc = MemoryLocation::get(&LI);
  for (BasicBlock *BB : L.blocks()) {
    for (Instruction &I : *BB) {
      if (&I == &LI) continue;
      if (!I.mayWriteToMemory() && !isa<CallBase>(&I)) continue;
      if (isModSet(AA.getModRefInfo(&I, Loc))) return false;
    }
  }
  return true;
}

bool hoistLoop(Loop &L, DominatorTree &DT, LoopInfo &LI, AAResults &AA,
               unsigned &Count) {
  BasicBlock *Preheader = L.getLoopPreheader();
  if (!Preheader) {
    // 与 mini_opt 的自动 preheader 对应：多外前驱 / 条件入口统一插入专用前导块
    Preheader = InsertPreheaderForLoop(&L, &DT, &LI, nullptr, false);
    if (!Preheader) return false;
  }

  bool Changed = false;
  bool LocalChanged = true;
  while (LocalChanged) {
    LocalChanged = false;
    for (BasicBlock *BB : L.blocks()) {
      for (auto BI = BB->begin(), BE = BB->end(); BI != BE;) {
        Instruction &I = *BI++;
        if (!L.contains(BB)) continue;

        bool Hoist = false;
        if (isHoistablePure(I, DT)) {
          Hoist = operandsInvariant(I, L);
        } else if (auto *Load = dyn_cast<LoadInst>(&I)) {
          Hoist = canHoistLoad(*Load, L, AA, DT);
        }
        if (!Hoist) continue;

        I.moveBefore(Preheader->getTerminator()->getIterator());
        LocalChanged = true;
        Changed = true;
        ++Count;
      }
    }
  }
  return Changed;
}

}  // namespace

PreservedAnalyses MiniLICMPass::run(Function &F, FunctionAnalysisManager &AM) {
  if (F.isDeclaration()) return PreservedAnalyses::all();

  DominatorTree &DT = AM.getResult<DominatorTreeAnalysis>(F);
  LoopInfo &LI = AM.getResult<LoopAnalysis>(F);
  AAResults &AA = AM.getResult<AAManager>(F);

  SmallVector<Loop *, 4> Loops = LI.getLoopsInPreorder();
  unsigned Count = 0;
  bool Changed = false;
  // 反序遍历：先处理内层循环，再处理外层（嵌套不变量可逐层外提）
  for (auto It = Loops.rbegin(); It != Loops.rend(); ++It)
    Changed |= hoistLoop(**It, DT, LI, AA, Count);

  if (Stats) Stats->licmHoisted += Count;
  if (!Changed) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
