#include "mini_passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemoryLocation.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/Alignment.h"
#include "llvm/Transforms/Utils/LoopUtils.h"

#include <cstdint>
#include <functional>

using namespace llvm;

namespace mini {
namespace {

constexpr unsigned kVectorWidth = 4;

bool isVectorizableScalarType(Type *Ty) {
  return Ty && (Ty->isIntegerTy() || Ty->isFloatingPointTy());
}

bool isVectorizablePureOpcode(unsigned Op) {
  switch (Op) {
    case Instruction::Add:
    case Instruction::Sub:
    case Instruction::Mul:
    case Instruction::UDiv:
    case Instruction::SDiv:
    case Instruction::URem:
    case Instruction::SRem:
    case Instruction::Shl:
    case Instruction::LShr:
    case Instruction::AShr:
    case Instruction::And:
    case Instruction::Or:
    case Instruction::Xor:
    case Instruction::FAdd:
    case Instruction::FSub:
    case Instruction::FMul:
    case Instruction::FDiv:
    case Instruction::FRem:
    case Instruction::FNeg:
    case Instruction::ICmp:
    case Instruction::FCmp:
    case Instruction::Select:
    case Instruction::Trunc:
    case Instruction::ZExt:
    case Instruction::SExt:
    case Instruction::FPToUI:
    case Instruction::FPToSI:
    case Instruction::UIToFP:
    case Instruction::SIToFP:
    case Instruction::FPTrunc:
    case Instruction::FPExt:
      return true;
    default:
      return false;
  }
}

bool isLoopInvariantValue(Value *V, BasicBlock *Header) {
  auto *I = dyn_cast<Instruction>(V);
  return !I || I->getParent() != Header;
}

// 仿射下标：a * i + b（当前只接受 a = 1，b 为有限范围常量）
struct Affine {
  int64_t Coeff = 0;
  int64_t Offset = 0;
};

bool analyzeAffineIndex(Value *V, Value *IV, Affine &Out) {
  if (V == IV) {
    Out = {1, 0};
    return true;
  }
  if (auto *C = dyn_cast<ConstantInt>(V)) {
    if (C->getBitWidth() > 64 || !C->getValue().isSignedIntN(32))
      return false;
    Out = {0, C->getSExtValue()};
    return true;
  }
  auto *BO = dyn_cast<BinaryOperator>(V);
  if (!BO) return false;
  if (BO->getOpcode() != Instruction::Add &&
      BO->getOpcode() != Instruction::Sub)
    return false;

  Affine L;
  Affine R;
  if (!analyzeAffineIndex(BO->getOperand(0), IV, L)) return false;
  if (!analyzeAffineIndex(BO->getOperand(1), IV, R)) return false;

  if (BO->getOpcode() == Instruction::Add) {
    Out.Coeff = L.Coeff + R.Coeff;
    Out.Offset = L.Offset + R.Offset;
  } else {
    Out.Coeff = L.Coeff - R.Coeff;
    Out.Offset = L.Offset - R.Offset;
  }
  if (Out.Coeff < -1 || Out.Coeff > 1) return false;
  if (Out.Offset < -(1LL << 30) || Out.Offset > (1LL << 30)) return false;
  return true;
}

// 分析 GEP：允许 [N x T] 数组的首维常量 0 下标，最后一个下标为 i + offset
bool analyzeGepAddress(Value *PtrOp, PHINode *IV, Value *&Base,
                       int64_t &Offset, Type *&ElemTy) {
  auto *GEP = dyn_cast<GetElementPtrInst>(PtrOp);
  if (!GEP) return false;
  if (IV->getParent() != GEP->getParent()) return false;

  const unsigned N = GEP->getNumIndices();
  if (N == 0) return false;
  for (unsigned i = 0; i + 1 < N; ++i) {
    auto *C = dyn_cast<ConstantInt>(GEP->getOperand(i + 1));
    if (!C || !C->isZero()) return false;
  }

  Value *Index = GEP->getOperand(N);
  Affine A;
  if (!analyzeAffineIndex(Index, IV, A)) return false;
  if (A.Coeff != 1) return false;

  Offset = A.Offset;
  Base = GEP->getPointerOperand();
  ElemTy = GEP->getResultElementType();
  return true;
}

struct Access {
  Instruction *Inst = nullptr;
  bool IsStore = false;
  Value *Base = nullptr;
  int64_t Offset = 0;
  Type *ElemTy = nullptr;
  Align Alignment = Align(1);
};

struct Candidate {
  BasicBlock *Header = nullptr;
  BasicBlock *Preheader = nullptr;
  BasicBlock *Exit = nullptr;
  PHINode *Induction = nullptr;
  Value *Init = nullptr;
  Value *Bound = nullptr;
  Instruction *INext = nullptr;
  bool Inclusive = false;
  IntegerType *IVTy = nullptr;
  DenseMap<Instruction *, Access> AccessMap;
  SmallPtrSet<Instruction *, 8> AddressInsts;
  SmallVector<Instruction *, 16> BodyOps;
};

// 从访存指针出发标记地址计算链（GEP 与整数 Add/Sub），保证它们只用于寻址
bool markAddressChain(Value *V, BasicBlock *Header, Instruction *INext,
                      SmallPtrSetImpl<Instruction *> &AddressInsts) {
  auto *I = dyn_cast<Instruction>(V);
  if (!I || I->getParent() != Header) return true;
  if (I == INext || isa<PHINode>(I)) return true;
  if (!AddressInsts.insert(I).second) return true;

  if (isa<GetElementPtrInst>(I)) {
    for (Value *Op : I->operands()) {
      if (!markAddressChain(Op, Header, INext, AddressInsts)) return false;
    }
    return true;
  }
  auto *BO = dyn_cast<BinaryOperator>(I);
  if (!BO) return false;
  if (BO->getOpcode() != Instruction::Add &&
      BO->getOpcode() != Instruction::Sub)
    return false;
  for (Value *Op : BO->operands()) {
    if (!markAddressChain(Op, Header, INext, AddressInsts)) return false;
  }
  return true;
}

// 验证一个单块循环能否向量化；不修改 CFG
bool analyzeCandidate(Loop &L, BasicBlock *Preheader, AAResults &AA,
                      Candidate &Out) {
  if (L.getBlocks().size() != 1) return false;
  BasicBlock *H = L.getHeader();
  if (H != L.getLoopLatch()) return false;

  PHINode *Ind = nullptr;
  for (PHINode &Phi : H->phis()) {
    if (Ind) return false;  // 只支持单个归纳变量 phi
    Ind = &Phi;
  }
  if (!Ind) return false;

  auto *IVTy = dyn_cast<IntegerType>(Ind->getType());
  if (!IVTy || IVTy->getIntegerBitWidth() < 8) return false;

  auto *Term = dyn_cast<CondBrInst>(H->getTerminator());
  if (!Term) return false;
  BasicBlock *S0 = Term->getSuccessor(0);
  BasicBlock *S1 = Term->getSuccessor(1);
  if (S0 == H && S1 == H) return false;
  const bool ContinueOnTrue = (S0 == H);
  BasicBlock *Exit = ContinueOnTrue ? S1 : S0;
  if (!Exit || Exit == H) return false;
  if (!Exit->empty() && isa<PHINode>(Exit->front())) return false;

  // 归纳变量 phi：[init, preheader], [i.next, header]
  if (Ind->getNumIncomingValues() != 2) return false;
  Value *Init = nullptr;
  Value *Back = nullptr;
  for (unsigned i = 0; i < 2; ++i) {
    BasicBlock *Pred = Ind->getIncomingBlock(i);
    Value *V = Ind->getIncomingValue(i);
    if (Pred == Preheader) {
      Init = V;
    } else if (Pred == H) {
      Back = V;
    } else {
      return false;
    }
  }
  if (!Init || !Back) return false;
  if (!isLoopInvariantValue(Init, H)) return false;
  if (Init->getType() != IVTy) return false;

  // 归纳变量每轮步长 +1
  auto *NextBO = dyn_cast<BinaryOperator>(Back);
  if (!NextBO || NextBO->getParent() != H ||
      NextBO->getOpcode() != Instruction::Add)
    return false;
  Value *NA = NextBO->getOperand(0);
  Value *NB = NextBO->getOperand(1);
  const bool StepOne =
      (NA == Ind && isa<ConstantInt>(NB) && cast<ConstantInt>(NB)->isOne()) ||
      (NB == Ind && isa<ConstantInt>(NA) && cast<ConstantInt>(NA)->isOne());
  if (!StepOne || NextBO->getType() != IVTy) return false;
  Instruction *INext = NextBO;

  // 条件：icmp slt/sle(i.next, bound)（或等价的取反/交换操作数）
  auto *Cmp = dyn_cast<ICmpInst>(Term->getCondition());
  if (!Cmp) return false;
  Instruction *CondInst = Cmp;
  ICmpInst::Predicate Pred = Cmp->getPredicate();
  if (!ContinueOnTrue) Pred = CmpInst::getInversePredicate(Pred);
  Value *CmpL = Cmp->getOperand(0);
  Value *CmpR = Cmp->getOperand(1);
  Value *Bound = nullptr;
  if (CmpL == INext && isLoopInvariantValue(CmpR, H)) {
    Bound = CmpR;
  } else if (CmpR == INext && isLoopInvariantValue(CmpL, H)) {
    Pred = CmpInst::getSwappedPredicate(Pred);
    Bound = CmpL;
  } else {
    return false;
  }
  if (!Bound || Bound->getType() != IVTy) return false;
  bool Inclusive = false;
  if (Pred == ICmpInst::ICMP_SLT) {
    Inclusive = false;
  } else if (Pred == ICmpInst::ICMP_SLE) {
    Inclusive = true;
  } else {
    return false;
  }

  // 循环内定义的值不能被循环外使用（比如 exit 的 phi / 后续计算）
  for (Instruction &I : *H) {
    for (User *U : I.users()) {
      auto *UI = dyn_cast<Instruction>(U);
      if (!UI || UI->getParent() != H) return false;
    }
  }

  Candidate C;
  C.Header = H;
  C.Preheader = Preheader;
  C.Exit = Exit;
  C.Induction = Ind;
  C.Init = Init;
  C.Bound = Bound;
  C.INext = INext;
  C.Inclusive = Inclusive;
  C.IVTy = IVTy;

  // 收集访存与仿射地址
  for (Instruction &I : *H) {
    if (auto *LI = dyn_cast<LoadInst>(&I)) {
      if (!LI->isSimple()) return false;
      if (!isVectorizableScalarType(LI->getType())) return false;
      auto *GEP = dyn_cast<GetElementPtrInst>(LI->getPointerOperand());
      if (!GEP || GEP->getParent() != H) return false;

      Access Acc;
      Acc.Inst = &I;
      Acc.IsStore = false;
      Type *GepElem = nullptr;
      if (!analyzeGepAddress(GEP, Ind, Acc.Base, Acc.Offset, GepElem))
        return false;
      if (GepElem != LI->getType()) return false;
      if (!isLoopInvariantValue(Acc.Base, H)) return false;
      if (!Acc.Base->getType()->isPointerTy()) return false;
      Acc.ElemTy = LI->getType();
      Acc.Alignment = LI->getAlign();
      C.AccessMap[&I] = Acc;
      if (!markAddressChain(GEP, H, INext, C.AddressInsts)) return false;
    } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
      if (!SI->isSimple()) return false;
      Value *StoredVal = SI->getValueOperand();
      if (!isVectorizableScalarType(StoredVal->getType())) return false;
      auto *GEP = dyn_cast<GetElementPtrInst>(SI->getPointerOperand());
      if (!GEP || GEP->getParent() != H) return false;

      Access Acc;
      Acc.Inst = &I;
      Acc.IsStore = true;
      Type *GepElem = nullptr;
      if (!analyzeGepAddress(GEP, Ind, Acc.Base, Acc.Offset, GepElem))
        return false;
      if (GepElem != StoredVal->getType()) return false;
      if (!isLoopInvariantValue(Acc.Base, H)) return false;
      if (!Acc.Base->getType()->isPointerTy()) return false;
      Acc.ElemTy = StoredVal->getType();
      Acc.Alignment = SI->getAlign();
      C.AccessMap[&I] = Acc;
      if (!markAddressChain(GEP, H, INext, C.AddressInsts)) return false;
    }
  }

  // 地址计算指令只能用于寻址，不能作为普通值参与计算或存储
  for (Instruction *AI : C.AddressInsts) {
    for (User *U : AI->users()) {
      auto *UI = dyn_cast<Instruction>(U);
      if (!UI || UI->getParent() != H) return false;
      if (C.AddressInsts.contains(UI)) continue;
      if (auto *LI = dyn_cast<LoadInst>(UI)) {
        if (LI->getPointerOperand() != AI) return false;
        continue;
      }
      if (auto *SI = dyn_cast<StoreInst>(UI)) {
        if (SI->getPointerOperand() != AI) return false;
        continue;
      }
      return false;
    }
  }

  // 按程序顺序验证所有可向量化指令，并记录 BodyOps（保持访存相对顺序）
  SmallPtrSet<Instruction *, 16> Ready;
  Instruction *TermInst = H->getTerminator();
  for (Instruction &I : *H) {
    if (isa<PHINode>(&I) || &I == TermInst || &I == INext || &I == CondInst)
      continue;
    if (C.AddressInsts.contains(&I)) continue;

    if (isa<LoadInst>(&I)) {
      if (!C.AccessMap.count(&I)) return false;
      Ready.insert(&I);
      C.BodyOps.push_back(&I);
      continue;
    }
    if (isa<StoreInst>(&I)) {
      if (!C.AccessMap.count(&I)) return false;
      Value *Val = cast<StoreInst>(&I)->getValueOperand();
      if (!isVectorizableScalarType(Val->getType())) return false;
      if (Val->getType() != C.AccessMap[&I].ElemTy) return false;
      if (auto *VI = dyn_cast<Instruction>(Val)) {
        if (VI->getParent() == H && !Ready.count(VI)) return false;
      }
      C.BodyOps.push_back(&I);
      continue;
    }
    if (isa<GetElementPtrInst>(&I)) return false;
    if (!isVectorizablePureOpcode(I.getOpcode())) return false;
    if (!isVectorizableScalarType(I.getType())) return false;

    for (Value *Op : I.operands()) {
      if (!isVectorizableScalarType(Op->getType())) return false;
      if (auto *OI = dyn_cast<Instruction>(Op)) {
        if (OI->getParent() == H && !Ready.count(OI)) return false;
      }
    }
    Ready.insert(&I);
    C.BodyOps.push_back(&I);
  }

  // 依赖距离向量（1 维）：对同基址访存计算迭代距离 |offA - offB|
  SmallVector<const Access *, 8> Accesses;
  for (Instruction *I : C.BodyOps) {
    auto It = C.AccessMap.find(I);
    if (It != C.AccessMap.end()) Accesses.push_back(&It->second);
  }
  for (std::size_t i = 0; i < Accesses.size(); ++i) {
    for (std::size_t j = i + 1; j < Accesses.size(); ++j) {
      const Access &A = *Accesses[i];
      const Access &B = *Accesses[j];
      if (!A.IsStore && !B.IsStore) continue;

      Value *BaseA = A.Base->stripPointerCasts();
      Value *BaseB = B.Base->stripPointerCasts();
      if (BaseA == BaseB) {
        if (A.ElemTy != B.ElemTy) return false;
        const int64_t Diff = A.Offset - B.Offset;
        const uint64_t Dist = Diff < 0 ? static_cast<uint64_t>(-Diff)
                                       : static_cast<uint64_t>(Diff);
        // 0 < distance < 向量宽度：同一向量组内存在跨迭代依赖，禁止向量化
        if (Dist > 0 && Dist < kVectorWidth) return false;
      } else {
        MemoryLocation LocA =
            A.IsStore ? MemoryLocation::get(cast<StoreInst>(A.Inst))
                      : MemoryLocation::get(cast<LoadInst>(A.Inst));
        MemoryLocation LocB =
            B.IsStore ? MemoryLocation::get(cast<StoreInst>(B.Inst))
                      : MemoryLocation::get(cast<LoadInst>(B.Inst));
        if (AA.alias(LocA, LocB) != AliasResult::NoAlias) return false;
      }
    }
  }

  Out = std::move(C);
  return true;
}

Value *vectorOperand(IRBuilder<> &B, Value *V,
                     DenseMap<Value *, Value *> &VecMap, BasicBlock *Header) {
  auto It = VecMap.find(V);
  if (It != VecMap.end()) return It->second;
  if (auto *I = dyn_cast<Instruction>(V)) {
    if (I->getParent() == Header) return nullptr;
  }
  return B.CreateVectorSplat(kVectorWidth, V);
}

Value *emitPureOp(IRBuilder<> &B, Instruction *I,
                  const std::function<Value *(Value *)> &GetOp,
                  Type *DestTy) {
  const unsigned Op = I->getOpcode();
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
  if (isa<SelectInst>(I)) {
    Value *Cond = GetOp(I->getOperand(0));
    Value *T = GetOp(I->getOperand(1));
    Value *F = GetOp(I->getOperand(2));
    if (!Cond || !T || !F) return nullptr;
    return B.CreateSelect(Cond, T, F);
  }
  if (Instruction::isCast(Op)) {
    Value *V = GetOp(I->getOperand(0));
    if (!V) return nullptr;
    return B.CreateCast(static_cast<Instruction::CastOps>(Op), V, DestTy);
  }
  return nullptr;
}

Value *makeLanePtr(IRBuilder<> &B, const Access &Acc, Value *LaneIV,
                   IntegerType *IVTy) {
  Value *Idx = LaneIV;
  if (Acc.Offset != 0) {
    Constant *OffC =
        ConstantInt::get(IVTy, static_cast<uint64_t>(Acc.Offset), true);
    Idx = B.CreateAdd(LaneIV, OffC);
  }
  SmallVector<Value *, 1> IdxList;
  IdxList.push_back(Idx);
  return B.CreateGEP(Acc.ElemTy, Acc.Base, IdxList);
}

bool transformLoop(Candidate &C, Function &F) {
  BasicBlock *H = C.Header;
  BasicBlock *Pre = C.Preheader;
  LLVMContext &Ctx = F.getContext();
  IntegerType *IVTy = C.IVTy;

  BasicBlock *VecPre = BasicBlock::Create(Ctx, "vec.pre", &F, H);
  BasicBlock *VecLoop = BasicBlock::Create(Ctx, "vec.loop", &F, H);
  BasicBlock *RemLoop = BasicBlock::Create(Ctx, "rem.loop", &F, H);
  BasicBlock *RemBody = BasicBlock::Create(Ctx, "rem.body", &F, H);

  ConstantInt *OneConst = ConstantInt::get(IVTy, 1);
  ConstantInt *WidthConst = ConstantInt::get(IVTy, kVectorWidth);

  // 1. vec.pre：计算精确 trip count T = max(1, (bound [+1]) - init)，
  //    与原 do-while 语义一致（即使 init >= bound 也会执行一次）
  IRBuilder<> PreB(VecPre);
  Value *Limit = C.Bound;
  if (C.Inclusive) Limit = PreB.CreateAdd(C.Bound, OneConst);
  Value *Diff = PreB.CreateSub(Limit, C.Init);
  Value *NeedOne = PreB.CreateICmpSLT(Diff, OneConst);
  Value *T = PreB.CreateSelect(NeedOne, OneConst, Diff);
  Value *CanVec = PreB.CreateICmpSGE(T, WidthConst);
  PreB.CreateCondBr(CanVec, VecLoop, RemLoop);

  // 2. vec.loop：每次处理 W 个连续迭代（跨迭代 SIMD）
  IRBuilder<> VB(VecLoop);
  PHINode *VecIV = VB.CreatePHI(IVTy, 2, "vec.i");
  DenseMap<Value *, Value *> VecMap;

  for (Instruction *I : C.BodyOps) {
    auto ItA = C.AccessMap.find(I);
    if (ItA != C.AccessMap.end()) {
      const Access &Acc = ItA->second;
      Value *Ptr = makeLanePtr(VB, Acc, VecIV, IVTy);
      VectorType *VTy = VectorType::get(Acc.ElemTy, kVectorWidth, false);
      MaybeAlign MA(Acc.Alignment);
      if (!Acc.IsStore) {
        LoadInst *VL = VB.CreateAlignedLoad(VTy, Ptr, MA);
        VecMap[I] = VL;
      } else {
        Value *StoredVal = cast<StoreInst>(I)->getValueOperand();
        Value *VecVal = vectorOperand(VB, StoredVal, VecMap, H);
        if (!VecVal) return false;
        VB.CreateAlignedStore(VecVal, Ptr, MA);
      }
    } else {
      VectorType *VTy = VectorType::get(I->getType(), kVectorWidth, false);
      Value *V = emitPureOp(
          VB, I,
          [&](Value *Op) { return vectorOperand(VB, Op, VecMap, H); }, VTy);
      if (!V) return false;
      VecMap[I] = V;
    }
  }

  Value *VecIVNext = VB.CreateAdd(VecIV, WidthConst);
  Value *RelNext = VB.CreateSub(VecIVNext, C.Init);
  Value *NextPlusW = VB.CreateAdd(RelNext, WidthConst);
  Value *MoreGroups = VB.CreateICmpSLE(NextPlusW, T);
  VB.CreateCondBr(MoreGroups, VecLoop, RemLoop);
  VecIV->addIncoming(C.Init, VecPre);
  VecIV->addIncoming(VecIVNext, VecLoop);

  // 3. rem.loop：标量余数循环（同时处理 trip count < W 的情况）
  IRBuilder<> RB(RemLoop);
  PHINode *RemIV = RB.CreatePHI(IVTy, 2, "rem.i");
  Value *RemRel = RB.CreateSub(RemIV, C.Init);
  Value *RemCond = RB.CreateICmpSLT(RemRel, T);
  RB.CreateCondBr(RemCond, RemBody, C.Exit);
  RemIV->addIncoming(C.Init, VecPre);
  RemIV->addIncoming(VecIVNext, VecLoop);

  // 4. rem.body：按原顺序重建标量体
  IRBuilder<> RBB(RemBody);
  DenseMap<Value *, Value *> RemMap;
  RemMap[C.Induction] = RemIV;

  auto GetScalar = [&](Value *Op) -> Value * {
    if (auto *I = dyn_cast<Instruction>(Op)) {
      if (I->getParent() == H) {
        auto It = RemMap.find(I);
        return It != RemMap.end() ? It->second : nullptr;
      }
    }
    return Op;
  };

  for (Instruction *I : C.BodyOps) {
    auto ItA = C.AccessMap.find(I);
    if (ItA != C.AccessMap.end()) {
      const Access &Acc = ItA->second;
      Value *Ptr = makeLanePtr(RBB, Acc, RemIV, IVTy);
      MaybeAlign MA(Acc.Alignment);
      if (!Acc.IsStore) {
        LoadInst *L = RBB.CreateAlignedLoad(Acc.ElemTy, Ptr, MA);
        RemMap[I] = L;
      } else {
        Value *Val = GetScalar(cast<StoreInst>(I)->getValueOperand());
        if (!Val) return false;
        RBB.CreateAlignedStore(Val, Ptr, MA);
      }
    } else {
      Value *V = emitPureOp(RBB, I, GetScalar, I->getType());
      if (!V) return false;
      RemMap[I] = V;
    }
  }
  Value *RemIVNext = RBB.CreateAdd(RemIV, OneConst);
  RBB.CreateBr(RemLoop);
  RemIV->addIncoming(RemIVNext, RemBody);

  // 5. 把 preheader 的入边改到 vec.pre，并删除原循环块
  Instruction *PreTerm = Pre->getTerminator();
  for (unsigned i = 0; i < PreTerm->getNumSuccessors(); ++i) {
    if (PreTerm->getSuccessor(i) == H) PreTerm->setSuccessor(i, VecPre);
  }
  H->dropAllReferences();
  H->eraseFromParent();
  return true;
}

}  // namespace

PreservedAnalyses MiniLoopVectorizePass::run(Function &F,
                                             FunctionAnalysisManager &AM) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  DominatorTree &DT = AM.getResult<DominatorTreeAnalysis>(F);
  LoopInfo &LI = AM.getResult<LoopAnalysis>(F);
  AAResults &AA = AM.getResult<AAManager>(F);

  SmallVector<Loop *, 4> Loops = LI.getLoopsInPreorder();
  std::vector<Candidate> Candidates;

  for (Loop *L : Loops) {
    if (L->getBlocks().size() != 1) continue;
    BasicBlock *H = L->getHeader();
    if (H != L->getLoopLatch()) continue;

    BasicBlock *Pre = L->getLoopPreheader();
    if (!Pre) {
      Pre = InsertPreheaderForLoop(L, &DT, &LI, nullptr, false);
      if (!Pre) continue;
    }

    Candidate C;
    if (!analyzeCandidate(*L, Pre, AA, C)) continue;
    Candidates.push_back(std::move(C));
  }

  unsigned LoopCount = 0;
  unsigned InstCount = 0;
  for (Candidate &C : Candidates) {
    if (!transformLoop(C, F)) continue;
    ++LoopCount;
    InstCount += static_cast<unsigned>(C.BodyOps.size());
  }

  if (Stats) {
    Stats->vectorizedLoops += LoopCount;
    Stats->vectorizedInsts += InstCount;
  }
  if (LoopCount == 0) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
