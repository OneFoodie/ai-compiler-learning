#include "mini_passes.h"
#include "mem2reg_utils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"

using namespace llvm;

namespace mini {
namespace {

// 只提升“行为像 main 内局部变量”的全局：标量/浮点、所有使用都在 main 内、
// 都是直接的简单 load/store（无取地址/无 GEP/无跨函数共享）。
bool isPromotableGlobal(GlobalVariable *GV, Function *&UserFn) {
  if (!GV || GV->isDeclaration() || GV->isConstant()) return false;
  Type *Ty = GV->getValueType();
  if (!(Ty->isIntegerTy() || Ty->isFloatingPointTy() || Ty->isPointerTy()))
    return false;
  if (!GV->hasInitializer()) return false;

  Function *F = nullptr;
  for (User *U : GV->users()) {
    auto *I = dyn_cast<Instruction>(U);
    if (!I) return false;
    Function *IF = I->getFunction();
    if (!IF) return false;
    if (!F) {
      F = IF;
    } else if (F != IF) {
      return false;  // 跨函数共享，保守不提升
    }
    if (auto *LI = dyn_cast<LoadInst>(I)) {
      if (LI->getPointerOperand() != GV || !LI->isSimple() ||
          LI->getType() != Ty)
        return false;
    } else if (auto *SI = dyn_cast<StoreInst>(I)) {
      if (SI->getPointerOperand() != GV || !SI->isSimple() ||
          SI->getValueOperand()->getType() != Ty)
        return false;
    } else {
      return false;
    }
  }
  if (!F || F->getName() != "main") return false;  // main 只执行一次，保证初始化语义等价
  UserFn = F;
  return true;
}

}  // namespace

PreservedAnalyses MiniGlobalToSSAPass::run(Module &M, ModuleAnalysisManager &) {
  DenseMap<Function *, SmallVector<GlobalVariable *, 4>> PerFunction;
  for (GlobalVariable &GV : M.globals()) {
    Function *F = nullptr;
    if (isPromotableGlobal(&GV, F)) PerFunction[F].push_back(&GV);
  }
  if (PerFunction.empty()) return PreservedAnalyses::all();

  unsigned GlobalCount = 0;
  unsigned Promoted = 0;
  unsigned Phis = 0;

  for (auto &KV : PerFunction) {
    Function *F = KV.first;
    BasicBlock &Entry = F->getEntryBlock();
    IRBuilder<> EntryB(&*Entry.getFirstInsertionPt());

    for (GlobalVariable *GV : KV.second) {
      Type *Ty = GV->getValueType();
      AllocaInst *AI = EntryB.CreateAlloca(Ty, nullptr, GV->getName() + ".local");
      // 用全局初始值初始化 alloca，保证未显式 store 前的 load 语义不变
      if (Constant *Init = GV->getInitializer()) EntryB.CreateStore(Init, AI);

      SmallVector<Use *, 8> Uses;
      for (Use &U : GV->uses()) Uses.push_back(&U);
      for (Use *U : Uses) {
        auto *I = cast<Instruction>(U->getUser());
        if (auto *LI = dyn_cast<LoadInst>(I)) {
          LI->setOperand(0, AI);
        } else if (auto *SI = dyn_cast<StoreInst>(I)) {
          SI->setOperand(1, AI);
        }
      }
      ++GlobalCount;
    }

    DominatorTree DT;
    DT.recalculate(*F);
    promoteAllocasInFunction(*F, DT, Promoted, Phis);
  }

  if (Stats) {
    Stats->globalsPromoted += GlobalCount;
    Stats->mem2regPromoted += Promoted;
    Stats->mem2regPhis += Phis;
  }
  return PreservedAnalyses::none();
}

}  // namespace mini
