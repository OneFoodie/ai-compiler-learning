#include "mini_passes.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/IteratedDominanceFrontier.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

using namespace llvm;

namespace mini {
namespace {

// 激进死代码消除（ADCE）：
// 1. 乐观假设所有指令都是死的，只把“根”指令（副作用、return 等）标为活跃；
// 2. 沿 SSA 操作数反向传播活跃性（包括 phi 的每个前驱边）；
// 3. 用后支配树 + 反向迭代支配边界（ReverseIDFCalculator）找控制依赖源：
//    若某个活跃块必须执行，决定它是否执行的分支条件也要保活；
// 4. 最后删除所有不活跃指令，并把不活跃条件分支改写为无条件分支后清理不可达块。
class AggressiveDCE {
 public:
  AggressiveDCE(Function &F, PostDominatorTree &PDT) : F(F), PDT(PDT) {}

  bool run(unsigned &RemovedCount, unsigned &BranchCount) {
    initialize();
    propagateLiveness();
    return rewriteDeadCode(RemovedCount, BranchCount);
  }

 private:
  bool isLive(Instruction *I) const { return LiveInst.contains(I); }

  // 反向 BFS：ExitDistance[BB] = 从 BB 到最近退出块（ret/resume/unreachable）的最短边数
  void computeExitDistance() {
    SmallVector<BasicBlock *, 32> Queue;
    for (BasicBlock &BB : F) {
      Instruction *T = BB.getTerminator();
      if (!T) continue;
      if (isa<ReturnInst>(T) || isa<ResumeInst>(T) || isa<UnreachableInst>(T)) {
        ExitDistance[&BB] = 0;
        Queue.push_back(&BB);
      }
    }
    for (std::size_t Head = 0; Head < Queue.size(); ++Head) {
      BasicBlock *BB = Queue[Head];
      const unsigned Dist = ExitDistance[BB];
      for (BasicBlock *Pred : predecessors(BB)) {
        if (ExitDistance.find(Pred) == ExitDistance.end()) {
          ExitDistance[Pred] = Dist + 1;
          Queue.push_back(Pred);
        }
      }
    }
  }

  void initialize() {
    computeExitDistance();

    // 根指令：有副作用（store / 有副作用 call / volatile load / fence 等），
    // 或不是无条件/条件分支/switch 的终结指令（ret / resume / unreachable 等）
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        bool Root = false;
        if (I.isEHPad() || I.mayHaveSideEffects()) {
          Root = true;
        } else if (I.isTerminator() && !isa<UncondBrInst>(&I) &&
                   !isa<CondBrInst>(&I) && !isa<SwitchInst>(&I)) {
          Root = true;
        }
        if (Root) markLiveInstruction(&I);
      }
    }

    // 无法到达退出块的块（无限循环）保留其终结指令，避免改变终止行为
    for (BasicBlock &BB : F) {
      if (ExitDistance.find(&BB) == ExitDistance.end())
        markLiveInstruction(BB.getTerminator());
    }

    // 与 LLVM ADCE 默认行为一致：保留循环回边的终结指令（adce-remove-loops=false）
    SmallVector<std::pair<const BasicBlock *, const BasicBlock *>, 8> Backedges;
    FindFunctionBackedges(F, Backedges);
    for (const auto &Edge : Backedges) {
      BasicBlock *Src = const_cast<BasicBlock *>(Edge.first);
      markLiveInstruction(Src->getTerminator());
    }

    // 入口块总是活跃；若入口以无条件分支结尾，其分支也立即活跃
    BasicBlock *Entry = &F.getEntryBlock();
    if (LiveBlock.insert(Entry).second &&
        isa<UncondBrInst>(Entry->getTerminator())) {
      markLiveInstruction(Entry->getTerminator());
    }

    for (BasicBlock &BB : F) {
      if (!isLive(BB.getTerminator())) BlocksWithDeadTerminators.insert(&BB);
    }
  }

  void markLiveInstruction(Instruction *I) {
    if (!LiveInst.insert(I).second) return;
    Worklist.push_back(I);

    BasicBlock *BB = I->getParent();
    if (I == BB->getTerminator()) {
      BlocksWithDeadTerminators.remove(BB);
      if (!isa<UncondBrInst>(I)) {
        for (unsigned i = 0; i < I->getNumSuccessors(); ++i)
          markLiveBlock(I->getSuccessor(i));
      }
    }
    markLiveBlock(BB);
  }

  void markLiveBlock(BasicBlock *BB) {
    if (!LiveBlock.insert(BB).second) return;
    if (CFLiveBlock.insert(BB).second) NewLiveBlocks.insert(BB);
    // 活跃块的无条件分支不需要做控制依赖分析，直接保活
    if (isa<UncondBrInst>(BB->getTerminator()))
      markLiveInstruction(BB->getTerminator());
  }

  void markPhiLive(PHINode *PN) {
    BasicBlock *BB = PN->getParent();
    if (!LivePhiBlocks.insert(BB).second) return;
    // 保留 phi 的入边意味着：每个前驱是否执行也要由相应的控制分支决定
    for (BasicBlock *Pred : predecessors(BB)) {
      if (CFLiveBlock.insert(Pred).second) NewLiveBlocks.insert(Pred);
    }
  }

  void propagateLiveness() {
    while (true) {
      while (!Worklist.empty()) {
        Instruction *I = Worklist.pop_back_val();
        for (Use &U : I->operands()) {
          if (auto *OpInst = dyn_cast<Instruction>(U.get()))
            markLiveInstruction(OpInst);
        }
        if (auto *PN = dyn_cast<PHINode>(I)) markPhiLive(PN);
      }

      if (NewLiveBlocks.empty() || BlocksWithDeadTerminators.empty()) break;

      // 反向支配边界：找出那些“当前终结指令还是死的、但控制了 NewLiveBlocks”的块
      SmallPtrSet<BasicBlock *, 16> DeadTermBlocks;
      for (BasicBlock *BB : BlocksWithDeadTerminators)
        DeadTermBlocks.insert(BB);

      IDFBlocks.clear();
      ReverseIDFCalculator IDFs(PDT);
      IDFs.setDefiningBlocks(NewLiveBlocks);
      IDFs.setLiveInBlocks(DeadTermBlocks);
      IDFs.calculate(IDFBlocks);
      NewLiveBlocks.clear();

      for (BasicBlock *BB : IDFBlocks)
        markLiveInstruction(BB->getTerminator());
    }
  }

  bool rewriteDeadCode(unsigned &RemovedCount, unsigned &BranchCount) {
    bool Changed = false;

    // 1. 把不再需要的条件分支 / switch 改写为指向某个能到达退出的后继的无条件分支
    for (BasicBlock *BB : BlocksWithDeadTerminators) {
      Instruction *Term = BB->getTerminator();
      if (!Term || isa<UncondBrInst>(Term)) continue;
      if (!isa<CondBrInst>(Term) && !isa<SwitchInst>(Term)) continue;

      // 选择离退出块最近的后继，保证改写后仍能走到函数退出
      BasicBlock *Preferred = nullptr;
      unsigned BestDist = ~0u;
      for (unsigned i = 0; i < Term->getNumSuccessors(); ++i) {
        BasicBlock *Succ = Term->getSuccessor(i);
        auto It = ExitDistance.find(Succ);
        if (It != ExitDistance.end() && It->second < BestDist) {
          BestDist = It->second;
          Preferred = Succ;
        }
      }
      if (!Preferred) Preferred = Term->getSuccessor(0);

      // 保留第一条通向 Preferred 的边，其余边从后继 phi 中移除；
      // 与 LLVM ADCE 相同：若 Preferred 重复出现，多出来的边也要移除
      bool First = true;
      for (BasicBlock *Succ : successors(BB)) {
        if (!First || Succ != Preferred) {
          Succ->removePredecessor(BB);
        } else {
          First = false;
        }
      }

      IRBuilder<> Builder(Term);
      UncondBrInst *NewBr = Builder.CreateBr(Preferred);
      Term->eraseFromParent();
      LiveInst.insert(NewBr);
      ++BranchCount;
      Changed = true;
    }

    // 2. 删除改写分支后不可达的块（例如死分支的另一侧）
    if (EliminateUnreachableBlocks(F)) Changed = true;

    // 3. 删除所有不活跃的非终结指令；先统一 dropAllReferences 再统一删除，
    //    这样死循环 phi 环 / 互相引用的死指令也能被整体删除
    SmallVector<Instruction *, 64> DeadInsts;
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB) {
        if (I.isTerminator()) continue;
        if (!LiveInst.contains(&I)) DeadInsts.push_back(&I);
      }
    }
    for (Instruction *I : DeadInsts) I->dropAllReferences();
    for (Instruction *I : DeadInsts) I->eraseFromParent();
    if (!DeadInsts.empty()) {
      RemovedCount += static_cast<unsigned>(DeadInsts.size());
      Changed = true;
    }

    return Changed;
  }

  Function &F;
  PostDominatorTree &PDT;
  SmallPtrSet<Instruction *, 32> LiveInst;
  SmallPtrSet<BasicBlock *, 16> LiveBlock;
  SmallPtrSet<BasicBlock *, 16> CFLiveBlock;
  SmallPtrSet<BasicBlock *, 16> NewLiveBlocks;
  SmallPtrSet<BasicBlock *, 16> LivePhiBlocks;
  DenseMap<BasicBlock *, unsigned> ExitDistance;
  SmallSetVector<BasicBlock *, 16> BlocksWithDeadTerminators;
  SmallVector<Instruction *, 64> Worklist;
  SmallVector<BasicBlock *, 32> IDFBlocks;
};

}  // namespace

PreservedAnalyses MiniADCEPass::run(Function &F, FunctionAnalysisManager &AM) {
  if (F.isDeclaration() || F.empty()) return PreservedAnalyses::all();

  PostDominatorTree &PDT = AM.getResult<PostDominatorTreeAnalysis>(F);
  unsigned RemovedCount = 0;
  unsigned BranchCount = 0;
  AggressiveDCE ADCE(F, PDT);
  const bool Changed = ADCE.run(RemovedCount, BranchCount);

  if (Stats) {
    Stats->adceRemoved += RemovedCount;
    Stats->adceBranches += BranchCount;
  }
  if (!Changed) return PreservedAnalyses::all();
  return PreservedAnalyses::none();
}

}  // namespace mini
