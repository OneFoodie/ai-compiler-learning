#include "mini_passes.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/LoopUtils.h"

#include <utility>

using namespace llvm;

namespace mini {
namespace {

struct Induction {
  PHINode *Phi = nullptr;
  IntegerType *Ty = nullptr;
  Value *Init = nullptr;
  APInt Step;
  BasicBlock *Latch = nullptr;
  BasicBlock *Header = nullptr;
};

struct Plan {
  std::size_t IndIndex = 0;
  Instruction *Expr = nullptr;
  APInt Factor;
};

bool parseInduction(Loop &L, PHINode &Phi, Induction &Out) {
  if (!Phi.getType()->isIntegerTy()) return false;
  auto *Ty = cast<IntegerType>(Phi.getType());
  if (Ty->getIntegerBitWidth() > 64) return false;

  BasicBlock *Latch = L.getLoopLatch();
  if (!Latch) return false;

  Value *Back = nullptr;
  Value *Init = nullptr;
  unsigned OutsideCount = 0;
  for (unsigned i = 0; i < Phi.getNumIncomingValues(); ++i) {
    BasicBlock *Pred = Phi.getIncomingBlock(i);
    Value *V = Phi.getIncomingValue(i);
    if (Pred == Latch) {
      if (Back) return false;
      Back = V;
    } else if (!L.contains(Pred)) {
      ++OutsideCount;
      Init = V;
    } else {
      return false;
    }
  }
  if (!Back || !Init || OutsideCount != 1) return false;
  if (Init->getType() != Ty || Back->getType() != Ty) return false;

  auto *BackI = dyn_cast<Instruction>(Back);
  if (!BackI || !L.contains(BackI->getParent())) return false;
  auto *BO = dyn_cast<BinaryOperator>(BackI);
  if (!BO) return false;
  if (BO->getOpcode() != Instruction::Add &&
      BO->getOpcode() != Instruction::Sub)
    return false;

  Value *Lop = BO->getOperand(0);
  Value *Rop = BO->getOperand(1);
  APInt Step;
  if (BO->getOpcode() == Instruction::Add) {
    if (Lop == &Phi && isa<ConstantInt>(Rop)) {
      Step = cast<ConstantInt>(Rop)->getValue();
    } else if (Rop == &Phi && isa<ConstantInt>(Lop)) {
      Step = cast<ConstantInt>(Lop)->getValue();
    } else {
      return false;
    }
  } else {
    if (Lop != &Phi || !isa<ConstantInt>(Rop)) return false;
    Step = -cast<ConstantInt>(Rop)->getValue();
  }
  if (Step.isZero()) return false;

  Out.Phi = &Phi;
  Out.Ty = Ty;
  Out.Init = Init;
  Out.Step = Step;
  Out.Latch = Latch;
  Out.Header = L.getHeader();
  return true;
}

bool transformLoop(Loop &L, DominatorTree &DT, LoopInfo &LI, unsigned &Reduced) {
  BasicBlock *H = L.getHeader();
  if (H->phis().empty()) return false;

  SmallVector<Induction, 4> Inductions;
  DenseMap<PHINode *, std::size_t> IndIndex;
  for (PHINode &Phi : H->phis()) {
    Induction Ind;
    if (!parseInduction(L, Phi, Ind)) continue;
    IndIndex[&Phi] = Inductions.size();
    Inductions.push_back(Ind);
  }
  if (Inductions.empty()) return false;

  SmallVector<Plan, 8> Plans;
  for (BasicBlock *BB : L.blocks()) {
    for (Instruction &I : *BB) {
      unsigned Op = I.getOpcode();
      if (Op != Instruction::Mul && Op != Instruction::Shl) continue;
      if (!I.getType()->isIntegerTy() ||
          I.getType()->getIntegerBitWidth() > 64)
        continue;

      auto *BO = cast<BinaryOperator>(&I);
      Value *Lop = BO->getOperand(0);
      Value *Rop = BO->getOperand(1);
      PHINode *IndPhi = nullptr;
      APInt Factor;

      if (Op == Instruction::Mul) {
        if (auto *P = dyn_cast<PHINode>(Lop)) {
          if (isa<ConstantInt>(Rop)) {
            IndPhi = P;
            Factor = cast<ConstantInt>(Rop)->getValue();
          }
        } else if (auto *P = dyn_cast<PHINode>(Rop)) {
          if (isa<ConstantInt>(Lop)) {
            IndPhi = P;
            Factor = cast<ConstantInt>(Lop)->getValue();
          }
        }
      } else {
        ConstantInt *Shift = nullptr;
        if (auto *P = dyn_cast<PHINode>(Lop)) {
          if (isa<ConstantInt>(Rop)) {
            IndPhi = P;
            Shift = cast<ConstantInt>(Rop);
          }
        } else if (auto *P = dyn_cast<PHINode>(Rop)) {
          if (isa<ConstantInt>(Lop)) {
            IndPhi = P;
            Shift = cast<ConstantInt>(Lop);
          }
        }
        if (!Shift) continue;
        uint64_t ShiftAmt = Shift->getZExtValue();
        if (ShiftAmt >= I.getType()->getIntegerBitWidth()) continue;
        Factor = APInt(I.getType()->getIntegerBitWidth(), 1)
                     .shl(static_cast<unsigned>(ShiftAmt));
      }

      if (!IndPhi) continue;
      auto It = IndIndex.find(IndPhi);
      if (It == IndIndex.end()) continue;
      const Induction &Ind = Inductions[It->second];
      if (I.getType() != Ind.Ty || Factor.getBitWidth() != Ind.Ty->getIntegerBitWidth())
        continue;
      if (Factor.isZero()) continue;

      // 派生 phi 会插在 header 顶部，要求所有使用者被 header 支配
      bool UsesOk = true;
      for (User *U : I.users()) {
        auto *UI = dyn_cast<Instruction>(U);
        if (!UI || !DT.dominates(H, UI->getParent())) {
          UsesOk = false;
          break;
        }
      }
      if (!UsesOk) continue;

      Plans.push_back({It->second, &I, Factor});
    }
  }
  if (Plans.empty()) return false;

  BasicBlock *Pre = L.getLoopPreheader();
  if (!Pre) {
    Pre = InsertPreheaderForLoop(&L, &DT, &LI, nullptr, false);
    if (!Pre) return false;
  }

  unsigned LocalReduced = 0;
  for (Plan &P : Plans) {
    if (!P.Expr->getParent()) continue;
    Induction &Ind = Inductions[P.IndIndex];
    IntegerType *Ty = Ind.Ty;

    // init * K 放到 preheader（常量折叠器会自动折叠常量）
    IRBuilder<> PreB(Pre->getTerminator());
    Value *KConst = ConstantInt::get(Ty, P.Factor);
    Value *DerivedInit = PreB.CreateMul(Ind.Init, KConst);

    // 派生归纳变量 phi：init*K, 每次 + K*step
    auto *Derived = PHINode::Create(Ty, 2, "lsr." + Ind.Phi->getName());
    Derived->insertBefore(*H, H->begin());

    APInt Delta = P.Factor * Ind.Step;
    IRBuilder<> LatchB(Ind.Latch->getTerminator());
    Value *DerivedNext = LatchB.CreateAdd(Derived, ConstantInt::get(Ty, Delta));
    Derived->addIncoming(DerivedInit, Pre);
    Derived->addIncoming(DerivedNext, Ind.Latch);

    P.Expr->replaceAllUsesWith(Derived);
    P.Expr->eraseFromParent();
    ++LocalReduced;
  }

  Reduced += LocalReduced;
  return LocalReduced != 0;
}

}  // namespace

PreservedAnalyses MiniLSRPass::run(Function &F, FunctionAnalysisManager &AM) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  DominatorTree &DT = AM.getResult<DominatorTreeAnalysis>(F);
  LoopInfo &LI = AM.getResult<LoopAnalysis>(F);

  SmallVector<Loop *, 4> Loops = LI.getLoopsInPreorder();
  unsigned Reduced = 0;
  for (Loop *L : Loops) {
    if (transformLoop(*L, DT, LI, Reduced)) continue;
  }

  if (Stats) Stats->lsrReduced += Reduced;
  if (Reduced == 0) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
