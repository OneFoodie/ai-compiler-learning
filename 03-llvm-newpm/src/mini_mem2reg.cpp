#include "mini_passes.h"
#include "mem2reg_utils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <utility>

using namespace llvm;

namespace mini {
namespace {

bool isPromotableAllocaType(Type *Ty) {
  return Ty && (Ty->isIntegerTy() || Ty->isFloatingPointTy() || Ty->isPointerTy());
}

bool isPromotableAlloca(AllocaInst *AI, DominatorTree &DT) {
  if (!AI->isStaticAlloca()) return false;
  if (AI->getParent() != &AI->getFunction()->getEntryBlock()) return false;
  Type *Ty = AI->getAllocatedType();
  if (!isPromotableAllocaType(Ty)) return false;

  for (User *U : AI->users()) {
    auto *Inst = dyn_cast<Instruction>(U);
    if (!Inst) return false;
    if (!DT.getNode(Inst->getParent())) return false;
    if (auto *LI = dyn_cast<LoadInst>(Inst)) {
      if (LI->getPointerOperand() != AI || !LI->isSimple() ||
          LI->getType() != Ty)
        return false;
    } else if (auto *SI = dyn_cast<StoreInst>(Inst)) {
      if (SI->getPointerOperand() != AI || !SI->isSimple() ||
          SI->getValueOperand()->getType() != Ty)
        return false;
    } else {
      return false;  // 取地址、GEP、传参等逃逸用法不提升
    }
  }
  return true;
}

// 支配边界 DF(X)：存在边 P->Y，X 支配 P 但 X 不严格支配 Y
using DFMap = DenseMap<BasicBlock *, SmallVector<BasicBlock *, 4>>;

void computeDominanceFrontier(Function &F, DominatorTree &DT, DFMap &DF) {
  for (BasicBlock &B : F) {
    DomTreeNode *Node = DT.getNode(&B);
    if (!Node) continue;

    SmallVector<BasicBlock *, 4> Preds;
    for (BasicBlock *P : predecessors(&B)) {
      if (!DT.getNode(P)) continue;
      if (std::find(Preds.begin(), Preds.end(), P) == Preds.end())
        Preds.push_back(P);
    }
    if (Preds.size() < 2) continue;

    BasicBlock *IDom = Node->getIDom() ? Node->getIDom()->getBlock() : nullptr;
    for (BasicBlock *P : Preds) {
      BasicBlock *Runner = P;
      while (Runner && Runner != IDom) {
        auto &Frontier = DF[Runner];
        if (std::find(Frontier.begin(), Frontier.end(), &B) == Frontier.end())
          Frontier.push_back(&B);
        DomTreeNode *RunnerNode = DT.getNode(Runner);
        if (!RunnerNode || !RunnerNode->getIDom()) break;
        Runner = RunnerNode->getIDom()->getBlock();
      }
    }
  }
}

// SROA 轻量版：把元素数较少、只用常量下标 GEP 访问字段的数组/结构体 alloca
// 拆成若干标量 alloca，随后即可走普通 mem2reg 提升
bool scalarizeAggregateAlloca(AllocaInst *AI, DominatorTree &DT) {
  Type *Ty = AI->getAllocatedType();
  const bool IsArray = isa<ArrayType>(Ty);
  const bool IsStruct = isa<StructType>(Ty);
  if (!IsArray && !IsStruct) return false;

  unsigned Count = 0;
  Type *ElemTy = nullptr;
  if (IsArray) {
    auto *AT = cast<ArrayType>(Ty);
    Count = AT->getNumElements();
    ElemTy = AT->getElementType();
    if (Count == 0 || Count > 16 || !isPromotableAllocaType(ElemTy)) return false;
  } else {
    auto *ST = cast<StructType>(Ty);
    if (ST->isOpaque() || ST->getNumElements() == 0 ||
        ST->getNumElements() > 16)
      return false;
    Count = ST->getNumElements();
    for (Type *FT : ST->elements()) {
      if (!isPromotableAllocaType(FT)) return false;
    }
  }

  SmallVector<std::pair<GetElementPtrInst *, unsigned>, 8> Geps;
  SmallVector<unsigned, 8> UsedIndices;
  for (User *U : AI->users()) {
    auto *GEP = dyn_cast<GetElementPtrInst>(U);
    if (!GEP || GEP->getPointerOperand() != AI || !DT.getNode(GEP->getParent()))
      return false;
    if (GEP->getNumIndices() != 2) return false;
    auto *Idx0 = dyn_cast<ConstantInt>(GEP->getOperand(1));
    auto *Idx1 = dyn_cast<ConstantInt>(GEP->getOperand(2));
    if (!Idx0 || !Idx0->isZero() || !Idx1) return false;
    if (Idx1->getBitWidth() > 64) return false;
    const uint64_t RawIdx = Idx1->getZExtValue();
    if (RawIdx >= Count) return false;
    const unsigned Index = static_cast<unsigned>(RawIdx);
    Type *FieldTy = IsArray ? ElemTy : cast<StructType>(Ty)->getElementType(Index);
    if (GEP->getResultElementType() != FieldTy) return false;

    for (User *GU : GEP->users()) {
      auto *GI = dyn_cast<Instruction>(GU);
      if (!GI) return false;
      if (auto *LI = dyn_cast<LoadInst>(GI)) {
        if (LI->getPointerOperand() != GEP || !LI->isSimple() ||
            LI->getType() != FieldTy)
          return false;
      } else if (auto *SI = dyn_cast<StoreInst>(GI)) {
        if (SI->getPointerOperand() != GEP || !SI->isSimple() ||
            SI->getValueOperand()->getType() != FieldTy)
          return false;
      } else {
        return false;
      }
    }
    Geps.push_back({GEP, Index});
    if (std::find(UsedIndices.begin(), UsedIndices.end(), Index) ==
        UsedIndices.end())
      UsedIndices.push_back(Index);
  }
  if (Geps.empty()) return false;

  IRBuilder<> B(AI);
  DenseMap<unsigned, AllocaInst *> FieldAllocas;
  for (unsigned Index : UsedIndices) {
    Type *FieldTy = IsArray ? ElemTy : cast<StructType>(Ty)->getElementType(Index);
    AllocaInst *NA = B.CreateAlloca(
        FieldTy, nullptr, AI->getName() + ".s" + std::to_string(Index));
    FieldAllocas[Index] = NA;
  }

  for (auto &P : Geps) {
    GetElementPtrInst *GEP = P.first;
    AllocaInst *NA = FieldAllocas[P.second];
    SmallVector<Use *, 4> Uses;
    for (Use &U : GEP->uses()) Uses.push_back(&U);
    for (Use *U : Uses) {
      auto *GI = cast<Instruction>(U->getUser());
      if (auto *LI = dyn_cast<LoadInst>(GI)) {
        LI->setOperand(0, NA);
      } else if (auto *SI = dyn_cast<StoreInst>(GI)) {
        SI->setOperand(1, NA);
      }
    }
    if (GEP->use_empty()) GEP->eraseFromParent();
  }
  if (AI->use_empty()) AI->eraseFromParent();
  return true;
}

}  // namespace

bool promoteAllocasInFunction(Function &F, DominatorTree &DT, unsigned &Promoted,
                              unsigned &PhiCount) {
  if (F.isDeclaration() || F.empty()) return false;

  bool Scalarized = false;
  SmallVector<AllocaInst *, 8> AggregateAllocas;
  for (Instruction &I : F.getEntryBlock()) {
    if (auto *AI = dyn_cast<AllocaInst>(&I)) {
      if (!AI->isStaticAlloca()) continue;
      Type *Ty = AI->getAllocatedType();
      if (isa<ArrayType>(Ty) || isa<StructType>(Ty))
        AggregateAllocas.push_back(AI);
    }
  }
  for (AllocaInst *AI : AggregateAllocas) {
    if (AI->getParent() && scalarizeAggregateAlloca(AI, DT)) Scalarized = true;
  }

  SmallVector<AllocaInst *, 8> Allocas;
  for (Instruction &I : F.getEntryBlock()) {
    if (auto *AI = dyn_cast<AllocaInst>(&I)) {
      if (isPromotableAlloca(AI, DT)) Allocas.push_back(AI);
    }
  }
  if (Allocas.empty()) return Scalarized;

  SmallPtrSet<AllocaInst *, 8> PromotedSet(Allocas.begin(), Allocas.end());
  DFMap DF;
  computeDominanceFrontier(F, DT, DF);

  // 1. 在迭代支配边界插入 phi
  DenseMap<PHINode *, AllocaInst *> PhiVar;
  DenseMap<BasicBlock *, SmallVector<PHINode *, 4>> BlockPhis;
  for (AllocaInst *AI : Allocas) {
    Type *Ty = AI->getAllocatedType();
    SmallVector<BasicBlock *, 8> Worklist;
    SmallPtrSet<BasicBlock *, 8> HasPhiAt;

    for (User *U : AI->users()) {
      if (auto *SI = dyn_cast<StoreInst>(U)) {
        BasicBlock *BB = SI->getParent();
        if (std::find(Worklist.begin(), Worklist.end(), BB) == Worklist.end())
          Worklist.push_back(BB);
      }
    }

    for (std::size_t i = 0; i < Worklist.size(); ++i) {
      BasicBlock *X = Worklist[i];
      auto It = DF.find(X);
      if (It == DF.end()) continue;
      for (BasicBlock *Y : It->second) {
        if (!HasPhiAt.insert(Y).second) continue;
        unsigned PredCount = 0;
        for (BasicBlock *P : predecessors(Y)) {
          if (DT.getNode(P)) ++PredCount;
        }
        auto *Phi = PHINode::Create(Ty, PredCount, AI->getName() + ".m2r");
        Phi->insertBefore(*Y, Y->begin());
        PhiVar[Phi] = AI;
        BlockPhis[Y].push_back(Phi);
        ++PhiCount;
        Worklist.push_back(Y);
      }
    }
  }

  // 2. 沿支配树 DFS 重命名，为每个变量维护当前值栈
  DenseMap<AllocaInst *, SmallVector<Value *, 8>> Stacks;
  SmallVector<Instruction *, 32> DeadLoadStores;

  auto topValue = [&](AllocaInst *AI) -> Value * {
    auto &Stack = Stacks[AI];
    if (!Stack.empty()) return Stack.back();
    return UndefValue::get(AI->getAllocatedType());
  };

  std::function<void(BasicBlock *)> renameBlock = [&](BasicBlock *BB) {
    DenseMap<AllocaInst *, std::size_t> SavedSizes;
    for (AllocaInst *AI : Allocas) SavedSizes[AI] = Stacks[AI].size();

    for (PHINode *Phi : BlockPhis[BB]) {
      Stacks[PhiVar[Phi]].push_back(Phi);
    }

    for (Instruction &I : *BB) {
      if (auto *LI = dyn_cast<LoadInst>(&I)) {
        auto *AI = dyn_cast<AllocaInst>(LI->getPointerOperand());
        if (AI && PromotedSet.contains(AI)) {
          LI->replaceAllUsesWith(topValue(AI));
          DeadLoadStores.push_back(LI);
          continue;
        }
      }
      if (auto *SI = dyn_cast<StoreInst>(&I)) {
        auto *AI = dyn_cast<AllocaInst>(SI->getPointerOperand());
        if (AI && PromotedSet.contains(AI)) {
          Stacks[AI].push_back(SI->getValueOperand());
          DeadLoadStores.push_back(SI);
          continue;
        }
      }
    }

    // 为后继块的新 phi 补上当前前驱入值
    for (BasicBlock *Succ : successors(BB)) {
      for (PHINode &Phi : Succ->phis()) {
        auto It = PhiVar.find(&Phi);
        if (It == PhiVar.end()) continue;
        Phi.addIncoming(topValue(It->second), BB);
      }
    }

    if (DomTreeNode *Node = DT.getNode(BB)) {
      for (DomTreeNode *Child : Node->children())
        renameBlock(Child->getBlock());
    }

    for (AllocaInst *AI : Allocas) Stacks[AI].resize(SavedSizes[AI]);
  };

  renameBlock(&F.getEntryBlock());

  // 不可达前驱不会在 DFS 中被访问，补齐 undef 入边
  for (auto &KV : PhiVar) {
    PHINode *Phi = KV.first;
    AllocaInst *AI = KV.second;
    BasicBlock *BB = Phi->getParent();
    SmallVector<BasicBlock *, 4> Preds;
    for (BasicBlock *P : predecessors(BB)) Preds.push_back(P);
    for (BasicBlock *P : Preds) {
      bool Found = false;
      for (unsigned i = 0; i < Phi->getNumIncomingValues(); ++i) {
        if (Phi->getIncomingBlock(i) == P) {
          Found = true;
          break;
        }
      }
      if (!Found) Phi->addIncoming(UndefValue::get(AI->getAllocatedType()), P);
    }
  }

  // 3. 删除原 load/store 与 alloca
  for (Instruction *I : DeadLoadStores) {
    if (I->getParent()) I->eraseFromParent();
  }
  for (AllocaInst *AI : Allocas) {
    if (AI->use_empty()) AI->eraseFromParent();
  }
  Promoted += static_cast<unsigned>(Allocas.size());
  return true;
}

PreservedAnalyses MiniMem2RegPass::run(Function &F,
                                       FunctionAnalysisManager &AM) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  DominatorTree &DT = AM.getResult<DominatorTreeAnalysis>(F);
  unsigned Promoted = 0;
  unsigned Phis = 0;
  const bool Changed = promoteAllocasInFunction(F, DT, Promoted, Phis);

  if (Stats) {
    Stats->mem2regPromoted += Promoted;
    Stats->mem2regPhis += Phis;
  }
  if (!Changed) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
