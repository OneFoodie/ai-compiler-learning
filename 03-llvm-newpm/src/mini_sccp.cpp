#include "mini_passes.h"
#include "pass_utils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Local.h"

using namespace llvm;

namespace mini {
namespace {

// SCCP 格：Top（尚未确定，乐观初始值）、Const（已知常量）、Bottom（非常量/不可知）
enum class LatticeKind { Top, Const, Bottom };

struct LatticeVal {
  LatticeKind Kind = LatticeKind::Top;
  Constant *Const = nullptr;

  static LatticeVal top() { return {}; }
  static LatticeVal constant(Constant *C) {
    LatticeVal V;
    V.Kind = LatticeKind::Const;
    V.Const = C;
    return V;
  }
  static LatticeVal bottom() {
    LatticeVal V;
    V.Kind = LatticeKind::Bottom;
    return V;
  }

  bool isTop() const { return Kind == LatticeKind::Top; }
  bool isConst() const { return Kind == LatticeKind::Const; }
  bool isBottom() const { return Kind == LatticeKind::Bottom; }
  bool operator==(const LatticeVal &O) const {
    return Kind == O.Kind && Const == O.Const;
  }
};

// 交运算：Top 是单位元；Bottom 吸收一切；两个不同常量取 Bottom
LatticeVal meet(LatticeVal A, LatticeVal B) {
  if (A.isTop()) return B;
  if (B.isTop()) return A;
  if (A.isBottom() || B.isBottom()) return LatticeVal::bottom();
  return A.Const == B.Const ? A : LatticeVal::bottom();
}

// Wegman-Zadeck 稀疏条件常量传播：
// 只沿当前已证明可行的 CFG 边传播；phi 只汇合可行前驱的入值。
class SparseCCP {
 public:
  explicit SparseCCP(Function &F)
      : F(F), DL(F.getParent()->getDataLayout()) {}

  bool run(unsigned &ConstantCount, unsigned &BranchCount) {
    if (F.empty()) return false;

    BasicBlock &Entry = F.getEntryBlock();
    Executable.insert(&Entry);
    for (Instruction &I : Entry) enqueue(&I);

    while (!Worklist.empty()) {
      Instruction *I = Worklist.pop_back_val();
      InWorklist.erase(I);
      processInstruction(I);
    }

    return rewrite(ConstantCount, BranchCount);
  }

 private:
  void enqueue(Instruction *I) {
    if (InWorklist.insert(I).second) Worklist.push_back(I);
  }

  LatticeVal valueOf(Value *V) {
    if (auto *C = dyn_cast<Constant>(V)) {
      if (isa<UndefValue>(C) || isa<PoisonValue>(C))
        return LatticeVal::bottom();
      return LatticeVal::constant(C);
    }
    if (auto *I = dyn_cast<Instruction>(V)) {
      auto It = Lattice.find(I);
      if (It == Lattice.end()) return LatticeVal::top();
      return It->second;
    }
    // 函数参数等运行时值
    return LatticeVal::bottom();
  }

  bool isEdgeFeasible(BasicBlock *Pred, BasicBlock *Succ) {
    auto It = FeasiblePreds.find(Succ);
    return It != FeasiblePreds.end() && It->second.contains(Pred);
  }

  void markEdge(BasicBlock *From, BasicBlock *To) {
    if (!FeasiblePreds[To].insert(From).second) return;
    if (Executable.insert(To).second) {
      for (Instruction &I : *To) enqueue(&I);
    } else {
      // 已有块的 phi 收到新的可行前驱入边，需要重新汇合
      for (PHINode &Phi : To->phis()) enqueue(&Phi);
    }
  }

  LatticeVal evaluate(Instruction *I) {
    if (auto *Phi = dyn_cast<PHINode>(I)) {
      LatticeVal Result = LatticeVal::top();
      BasicBlock *BB = Phi->getParent();
      bool AnyFeasible = false;
      for (unsigned i = 0; i < Phi->getNumIncomingValues(); ++i) {
        BasicBlock *Pred = Phi->getIncomingBlock(i);
        if (!isEdgeFeasible(Pred, BB)) continue;
        AnyFeasible = true;
        Result = meet(Result, valueOf(Phi->getIncomingValue(i)));
        if (Result.isBottom()) break;
      }
      return AnyFeasible ? Result : LatticeVal::top();
    }

    if (auto *Sel = dyn_cast<SelectInst>(I)) {
      LatticeVal Cond = valueOf(Sel->getCondition());
      if (Cond.isTop()) return LatticeVal::top();
      if (Cond.isConst()) {
        auto *CI = dyn_cast<ConstantInt>(Cond.Const);
        if (!CI) return LatticeVal::bottom();
        return valueOf(CI->isZero() ? Sel->getFalseValue()
                                    : Sel->getTrueValue());
      }
      // 条件未知时，两个分支值相同仍可推出结果
      return meet(valueOf(Sel->getTrueValue()), valueOf(Sel->getFalseValue()));
    }

    if (auto *LI = dyn_cast<LoadInst>(I)) {
      // 只读全局（constant global）的简单标量 load 可直接折叠为初始值
      if (!LI->isSimple()) return LatticeVal::bottom();
      if (auto *GV = dyn_cast<GlobalVariable>(LI->getPointerOperand())) {
        if (GV->isConstant() && GV->hasInitializer()) {
          Constant *Init = GV->getInitializer();
          if (Init && Init->getType() == LI->getType() &&
              !isa<UndefValue>(Init) && !isa<PoisonValue>(Init))
            return LatticeVal::constant(Init);
        }
      }
      return LatticeVal::bottom();
    }

    if (!isPureOpcode(I->getOpcode())) return LatticeVal::bottom();

    SmallVector<Constant *, 8> ConstOps;
    for (Value *Op : I->operands()) {
      LatticeVal LV = valueOf(Op);
      if (LV.isTop()) return LatticeVal::top();
      if (LV.isBottom()) return LatticeVal::bottom();
      ConstOps.push_back(LV.Const);
    }

    // 分析阶段还没有改写 IR，因此用“指令 + 格中常量操作数”直接折叠，
    // 而不是看 IR 里尚未替换的真实操作数
    Constant *C = ConstantFoldInstOperands(I, ConstOps, DL);

    if (!C || C->getType() != I->getType()) return LatticeVal::bottom();
    if (isa<UndefValue>(C) || isa<PoisonValue>(C)) return LatticeVal::bottom();
    return LatticeVal::constant(C);
  }

  void processInstruction(Instruction *I) {
    BasicBlock *BB = I->getParent();
    if (!Executable.contains(BB)) return;

    if (I->isTerminator()) {
      processTerminator(I);
      return;
    }

    Type *Ty = I->getType();
    if (Ty->isVoidTy() || Ty->isTokenTy() || Ty->isMetadataTy()) return;

    LatticeVal Old = valueOf(I);
    LatticeVal New = evaluate(I);
    if (New == Old) return;

    Lattice[I] = New;
    for (User *U : I->users()) {
      if (auto *UserInst = dyn_cast<Instruction>(U)) enqueue(UserInst);
    }
  }

  void processTerminator(Instruction *Term) {
    BasicBlock *BB = Term->getParent();

    if (auto *BI = dyn_cast<UncondBrInst>(Term)) {
      markEdge(BB, BI->getSuccessor(0));
      return;
    }

    if (auto *CI = dyn_cast<CondBrInst>(Term)) {
      LatticeVal Cond = valueOf(CI->getCondition());
      if (Cond.isTop()) return;  // 条件未定，暂不扩散可行边
      if (Cond.isBottom()) {
        markEdge(BB, CI->getSuccessor(0));
        markEdge(BB, CI->getSuccessor(1));
        return;
      }
      auto *CInt = dyn_cast<ConstantInt>(Cond.Const);
      if (!CInt) {
        markEdge(BB, CI->getSuccessor(0));
        markEdge(BB, CI->getSuccessor(1));
        return;
      }
      markEdge(BB, CI->getSuccessor(CInt->isZero() ? 1 : 0));
      return;
    }

    if (auto *SI = dyn_cast<SwitchInst>(Term)) {
      LatticeVal Cond = valueOf(SI->getCondition());
      if (Cond.isTop()) return;
      if (Cond.isBottom()) {
        for (unsigned i = 0; i < SI->getNumSuccessors(); ++i)
          markEdge(BB, SI->getSuccessor(i));
        return;
      }
      auto *CInt = dyn_cast<ConstantInt>(Cond.Const);
      if (!CInt) {
        for (unsigned i = 0; i < SI->getNumSuccessors(); ++i)
          markEdge(BB, SI->getSuccessor(i));
        return;
      }
      BasicBlock *Dest = SI->getDefaultDest();
      for (auto &Case : SI->cases()) {
        if (Case.getCaseValue()->getValue() == CInt->getValue()) {
          Dest = Case.getCaseSuccessor();
          break;
        }
      }
      markEdge(BB, Dest);
      return;
    }

    // ret / resume / invoke / callbr 等：可达时保守把所有后继视为可行
    for (unsigned i = 0; i < Term->getNumSuccessors(); ++i)
      markEdge(BB, Term->getSuccessor(i));
  }

  bool rewrite(unsigned &ConstantCount, unsigned &BranchCount) {
    bool Changed = false;
    SmallVector<WeakTrackingVH, 16> FoldedInsts;

    // 1. 把格值为常量的指令替换为常量
    for (BasicBlock &BB : F) {
      if (!Executable.contains(&BB)) continue;
      for (Instruction &I : BB) {
        auto It = Lattice.find(&I);
        if (It == Lattice.end() || !It->second.isConst()) continue;
        Constant *C = It->second.Const;
        if (!C || C->getType() != I.getType()) continue;
        if (I.getType()->isVoidTy() || I.isTerminator()) continue;

        const bool HadUses = !I.use_empty();
        I.replaceAllUsesWith(C);
        FoldedInsts.push_back(&I);
        if (HadUses) ++ConstantCount;
        Changed = true;
      }
    }

    // 2. 条件为常量的条件分支 / switch 折叠为单边跳转
    for (BasicBlock &BB : F) {
      if (!Executable.contains(&BB)) continue;
      Instruction *Term = BB.getTerminator();
      bool ConstCond = false;
      if (auto *CBI = dyn_cast<CondBrInst>(Term))
        ConstCond = isa<ConstantInt>(CBI->getCondition());
      else if (auto *SI = dyn_cast<SwitchInst>(Term))
        ConstCond = isa<ConstantInt>(SI->getCondition());

      if (ConstCond && ConstantFoldTerminator(&BB, true)) {
        ++BranchCount;
        Changed = true;
      }
    }

    // 3. 删除已被常量替换的纯指令
    for (WeakTrackingVH &Handle : FoldedInsts) {
      Value *V = Handle;
      auto *I = dyn_cast_or_null<Instruction>(V);
      if (!I || !I->getParent()) continue;
      if (I->use_empty() && isInstructionTriviallyDead(I)) {
        I->eraseFromParent();
        Changed = true;
      }
    }

    // 4. 清理因分支剪枝而不可达的块
    if (EliminateUnreachableBlocks(F)) Changed = true;

    return Changed;
  }

  Function &F;
  const DataLayout &DL;
  DenseMap<Instruction *, LatticeVal> Lattice;
  DenseMap<BasicBlock *, SmallPtrSet<BasicBlock *, 4>> FeasiblePreds;
  SmallPtrSet<BasicBlock *, 16> Executable;
  SmallVector<Instruction *, 32> Worklist;
  SmallPtrSet<Instruction *, 32> InWorklist;
};

}  // namespace

PreservedAnalyses MiniSCCPPass::run(Function &F, FunctionAnalysisManager &) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  unsigned ConstantCount = 0;
  unsigned BranchCount = 0;
  SparseCCP SCCP(F);
  const bool Changed = SCCP.run(ConstantCount, BranchCount);

  if (Stats) {
    Stats->sccpConsts += ConstantCount;
    Stats->sccpBranches += BranchCount;
  }
  if (!Changed) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
