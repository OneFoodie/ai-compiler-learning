#include "mini_passes.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/Alignment.h"

#include <functional>

using namespace llvm;

namespace mini {
namespace {

constexpr uint64_t kMaxFullUnrollTripCount = 16;

bool isSupportedScalarType(Type *Ty) {
  return Ty && (Ty->isIntegerTy() || Ty->isFloatingPointTy() ||
                Ty->isPointerTy());
}

struct Candidate {
  BasicBlock *Header = nullptr;
  BasicBlock *Exit = nullptr;
  PHINode *Ind = nullptr;
  Instruction *INext = nullptr;
  IntegerType *Ty = nullptr;
  APInt InitVal;
  uint64_t TripCount = 0;
  SmallVector<Instruction *, 16> BodyOps;
};

bool analyzeLoop(Loop &L, Function &F, Candidate &Out) {
  if (L.getBlocks().size() != 1) return false;
  BasicBlock *H = L.getHeader();
  if (H != L.getLoopLatch()) return false;
  if (H == &F.getEntryBlock()) return false;

  PHINode *Ind = nullptr;
  for (PHINode &Phi : H->phis()) {
    if (Ind) return false;
    Ind = &Phi;
  }
  if (!Ind) return false;
  if (!Ind->getType()->isIntegerTy()) return false;
  auto *Ty = cast<IntegerType>(Ind->getType());
  if (Ty->getIntegerBitWidth() < 8 || Ty->getIntegerBitWidth() > 64) return false;

  auto *Term = dyn_cast<CondBrInst>(H->getTerminator());
  if (!Term) return false;
  BasicBlock *S0 = Term->getSuccessor(0);
  BasicBlock *S1 = Term->getSuccessor(1);
  if (S0 == H && S1 == H) return false;
  bool ContinueOnTrue = (S0 == H);
  BasicBlock *Exit = ContinueOnTrue ? S1 : S0;
  if (!Exit || Exit == H) return false;
  if (!Exit->empty() && isa<PHINode>(Exit->front())) return false;

  Value *Init = nullptr;
  Value *Back = nullptr;
  unsigned OutsideCount = 0;
  for (unsigned i = 0; i < Ind->getNumIncomingValues(); ++i) {
    BasicBlock *Pred = Ind->getIncomingBlock(i);
    Value *V = Ind->getIncomingValue(i);
    if (Pred == H) {
      Back = V;
    } else {
      ++OutsideCount;
      Init = V;
    }
  }
  if (!Back || !Init || OutsideCount != 1) return false;
  auto *InitC = dyn_cast<ConstantInt>(Init);
  if (!InitC || InitC->getType() != Ty) return false;

  auto *NextBO = dyn_cast<BinaryOperator>(Back);
  if (!NextBO || NextBO->getParent() != H ||
      NextBO->getOpcode() != Instruction::Add || NextBO->getType() != Ty)
    return false;
  Value *NA = NextBO->getOperand(0);
  Value *NB = NextBO->getOperand(1);
  bool StepOne =
      (NA == Ind && isa<ConstantInt>(NB) && cast<ConstantInt>(NB)->isOne()) ||
      (NB == Ind && isa<ConstantInt>(NA) && cast<ConstantInt>(NA)->isOne());
  if (!StepOne) return false;
  Instruction *INext = NextBO;

  auto *Cmp = dyn_cast<ICmpInst>(Term->getCondition());
  if (!Cmp) return false;
  Instruction *CondInst = Cmp;
  ICmpInst::Predicate Pred = Cmp->getPredicate();
  if (!ContinueOnTrue) Pred = CmpInst::getInversePredicate(Pred);
  Value *Lop = Cmp->getOperand(0);
  Value *Rop = Cmp->getOperand(1);
  ConstantInt *Bound = nullptr;
  if (Lop == INext && isa<ConstantInt>(Rop)) {
    Bound = cast<ConstantInt>(Rop);
  } else if (Rop == INext && isa<ConstantInt>(Lop)) {
    Pred = CmpInst::getSwappedPredicate(Pred);
    Bound = cast<ConstantInt>(Lop);
  } else {
    return false;
  }
  if (!Bound || Bound->getType() != Ty) return false;
  bool Inclusive = false;
  if (Pred == ICmpInst::ICMP_SLT) {
    Inclusive = false;
  } else if (Pred == ICmpInst::ICMP_SLE) {
    Inclusive = true;
  } else {
    return false;
  }

  // 计算常数 trip count：T = max(1, limit - init)，保持 do-while 语义
  APInt Limit = Bound->getValue();
  if (Inclusive) Limit = Limit + 1;
  APInt Diff = Limit - InitC->getValue();
  uint64_t Trip = 0;
  if (Diff.isNegative() || Diff.isZero()) {
    Trip = 1;
  } else {
    if (Diff.ugt(APInt(Ty->getIntegerBitWidth(), kMaxFullUnrollTripCount)))
      return false;
    Trip = Diff.getZExtValue();
  }
  if (Trip == 0) return false;

  // 循环内定义的值不能被循环外使用
  for (Instruction &I : *H) {
    for (User *U : I.users()) {
      auto *UI = dyn_cast<Instruction>(U);
      if (!UI || UI->getParent() != H) return false;
    }
  }

  Candidate C;
  C.Header = H;
  C.Exit = Exit;
  C.Ind = Ind;
  C.INext = INext;
  C.Ty = Ty;
  C.InitVal = InitC->getValue();
  C.TripCount = Trip;

  SmallPtrSet<Instruction *, 16> Ready;
  for (Instruction &I : *H) {
    if (isa<PHINode>(&I) || &I == H->getTerminator() || &I == INext ||
        &I == CondInst)
      continue;

    bool Ok = false;
    if (isa<BinaryOperator>(&I)) {
      Ok = isSupportedScalarType(I.getType());
    } else if (I.getOpcode() == Instruction::FNeg ||
               isa<ICmpInst>(&I) || isa<FCmpInst>(&I) ||
               isa<SelectInst>(&I)) {
      Ok = true;
    } else if (Instruction::isCast(I.getOpcode())) {
      Ok = true;
    } else if (auto *LI = dyn_cast<LoadInst>(&I)) {
      Ok = LI->isSimple() && isSupportedScalarType(LI->getType());
    } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
      Ok = SI->isSimple() &&
           isSupportedScalarType(SI->getValueOperand()->getType());
    } else if (isa<GetElementPtrInst>(&I)) {
      Ok = true;
    }
    if (!Ok) return false;

    for (Value *Op : I.operands()) {
      if (auto *OI = dyn_cast<Instruction>(Op)) {
        if (OI->getParent() == H && OI != Ind && OI != INext &&
            !Ready.contains(OI))
          return false;
      }
    }
    Ready.insert(&I);
    C.BodyOps.push_back(&I);
  }

  Out = std::move(C);
  return true;
}

Value *emitCloned(IRBuilder<> &B, Instruction *I,
                  const std::function<Value *(Value *)> &GetOp) {
  unsigned Op = I->getOpcode();
  if (auto *BO = dyn_cast<BinaryOperator>(I)) {
    Value *L = GetOp(BO->getOperand(0));
    Value *R = GetOp(BO->getOperand(1));
    if (!L || !R) return nullptr;
    return B.CreateBinOp(static_cast<Instruction::BinaryOps>(Op), L, R);
  }
  if (Op == Instruction::FNeg) {
    Value *V = GetOp(I->getOperand(0));
    if (!V) return nullptr;
    return B.CreateFNeg(V);
  }
  if (auto *Cmp = dyn_cast<ICmpInst>(I)) {
    Value *L = GetOp(Cmp->getOperand(0));
    Value *R = GetOp(Cmp->getOperand(1));
    if (!L || !R) return nullptr;
    return B.CreateICmp(Cmp->getPredicate(), L, R);
  }
  if (auto *Cmp = dyn_cast<FCmpInst>(I)) {
    Value *L = GetOp(Cmp->getOperand(0));
    Value *R = GetOp(Cmp->getOperand(1));
    if (!L || !R) return nullptr;
    return B.CreateFCmp(Cmp->getPredicate(), L, R);
  }
  if (auto *Sel = dyn_cast<SelectInst>(I)) {
    Value *C = GetOp(Sel->getCondition());
    Value *T = GetOp(Sel->getTrueValue());
    Value *F = GetOp(Sel->getFalseValue());
    if (!C || !T || !F) return nullptr;
    return B.CreateSelect(C, T, F);
  }
  if (Instruction::isCast(Op)) {
    Value *V = GetOp(I->getOperand(0));
    if (!V) return nullptr;
    return B.CreateCast(static_cast<Instruction::CastOps>(Op), V, I->getType());
  }
  if (auto *LI = dyn_cast<LoadInst>(I)) {
    Value *Ptr = GetOp(LI->getPointerOperand());
    if (!Ptr) return nullptr;
    return B.CreateAlignedLoad(LI->getType(), Ptr, MaybeAlign(LI->getAlign()));
  }
  if (auto *SI = dyn_cast<StoreInst>(I)) {
    Value *Val = GetOp(SI->getValueOperand());
    Value *Ptr = GetOp(SI->getPointerOperand());
    if (!Val || !Ptr) return nullptr;
    B.CreateAlignedStore(Val, Ptr, MaybeAlign(SI->getAlign()));
    return nullptr;
  }
  if (auto *GEP = dyn_cast<GetElementPtrInst>(I)) {
    SmallVector<Value *, 4> Idx;
    for (unsigned i = 1; i < GEP->getNumOperands(); ++i) {
      Value *OpV = GetOp(GEP->getOperand(i));
      if (!OpV) return nullptr;
      Idx.push_back(OpV);
    }
    Value *Base = GetOp(GEP->getPointerOperand());
    if (!Base) return nullptr;
    return GEP->isInBounds()
               ? B.CreateInBoundsGEP(GEP->getSourceElementType(), Base, Idx)
               : B.CreateGEP(GEP->getSourceElementType(), Base, Idx);
  }
  return nullptr;
}

bool transformLoop(Candidate &C, Function &F) {
  BasicBlock *H = C.Header;
  LLVMContext &Ctx = F.getContext();
  BasicBlock *NewBB =
      BasicBlock::Create(Ctx, H->getName() + ".unrolled", &F, H);
  IRBuilder<> B(NewBB);

  SmallVector<BasicBlock *, 4> OutsidePreds;
  for (BasicBlock *P : predecessors(H)) {
    if (P != H) OutsidePreds.push_back(P);
  }

  for (uint64_t k = 0; k < C.TripCount; ++k) {
    DenseMap<Value *, Value *> IterMap;
    const APInt BaseVal = C.InitVal + APInt(C.Ty->getIntegerBitWidth(), k);
    const APInt NextVal = C.InitVal + APInt(C.Ty->getIntegerBitWidth(), k + 1);
    Value *BaseConst = ConstantInt::get(C.Ty, BaseVal);
    Value *NextConst = ConstantInt::get(C.Ty, NextVal);

    auto GetOp = [&](Value *Op) -> Value * {
      if (Op == C.Ind) return BaseConst;
      if (Op == C.INext) return NextConst;
      if (auto *OI = dyn_cast<Instruction>(Op)) {
        if (OI->getParent() == H) {
          auto It = IterMap.find(OI);
          return It != IterMap.end() ? It->second : nullptr;
        }
      }
      return Op;
    };

    for (Instruction *I : C.BodyOps) {
      auto It = IterMap.find(I);
      if (It != IterMap.end()) continue;
      Value *V = emitCloned(B, I, GetOp);
      if (isa<StoreInst>(I)) continue;
      if (!V) return false;
      IterMap[I] = V;
    }
  }

  B.CreateBr(C.Exit);

  for (BasicBlock *P : OutsidePreds) {
    Instruction *T = P->getTerminator();
    for (unsigned i = 0; i < T->getNumSuccessors(); ++i) {
      if (T->getSuccessor(i) == H) T->setSuccessor(i, NewBB);
    }
  }

  H->dropAllReferences();
  H->eraseFromParent();
  return true;
}

}  // namespace

PreservedAnalyses MiniUnrollPass::run(Function &F,
                                      FunctionAnalysisManager &AM) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  LoopInfo &LI = AM.getResult<LoopAnalysis>(F);
  SmallVector<Loop *, 4> Loops = LI.getLoopsInPreorder();

  unsigned LoopCount = 0;
  unsigned IterCount = 0;
  for (Loop *L : Loops) {
    Candidate C;
    if (!analyzeLoop(*L, F, C)) continue;
    if (!transformLoop(C, F)) continue;
    ++LoopCount;
    IterCount += static_cast<unsigned>(C.TripCount);
  }

  if (Stats) {
    Stats->unrolledLoops += LoopCount;
    Stats->unrolledIterations += IterCount;
  }
  if (LoopCount == 0) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
