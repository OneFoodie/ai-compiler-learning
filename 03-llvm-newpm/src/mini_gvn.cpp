#include "mini_passes.h"
#include "pass_utils.h"

#include "llvm/ADT/Hashing.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Operator.h"

#include <cstddef>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace llvm;

namespace mini {
namespace {

// 规范化的表达式键：opcode + 谓词 + 标志 + 类型 + 操作数
struct ExprKey {
  unsigned Opcode = 0;
  unsigned Pred = 0;
  unsigned Flags = 0;
  const Type *Ty = nullptr;
  SmallVector<const Value *, 4> Ops;

  bool operator==(const ExprKey &Other) const {
    return Opcode == Other.Opcode && Pred == Other.Pred &&
           Flags == Other.Flags && Ty == Other.Ty && Ops == Other.Ops;
  }
};

struct ExprKeyHash {
  std::size_t operator()(const ExprKey &K) const {
    std::size_t H = hash_combine(K.Opcode, K.Pred, K.Flags, K.Ty);
    for (const Value *V : K.Ops) H = hash_combine(H, V);
    return H;
  }
};

constexpr unsigned kFlagInbounds = 1u << 16;
constexpr unsigned kFlagExact = 1u << 17;

// FastMathFlags 的位值没有公开 getter，这里按布尔查询还原成整数参与键比较
unsigned fmfBits(const FastMathFlags &FMF) {
  unsigned Bits = 0;
  if (FMF.allowReassoc()) Bits |= 1u << 0;
  if (FMF.noNaNs()) Bits |= 1u << 1;
  if (FMF.noInfs()) Bits |= 1u << 2;
  if (FMF.noSignedZeros()) Bits |= 1u << 3;
  if (FMF.allowReciprocal()) Bits |= 1u << 4;
  if (FMF.allowContract()) Bits |= 1u << 5;
  if (FMF.approxFunc()) Bits |= 1u << 6;
  return Bits;
}

bool buildKey(const Instruction &I, ExprKey &Key) {
  if (!isPureOpcode(I.getOpcode())) return false;
  if (I.isTerminator() || I.mayReadOrWriteMemory() || isa<PHINode>(&I))
    return false;

  Key.Opcode = I.getOpcode();
  Key.Ty = I.getType();

  if (auto *FPMO = dyn_cast<FPMathOperator>(&I))
    Key.Flags = fmfBits(FPMO->getFastMathFlags());
  if (auto *ExactOp = dyn_cast<PossiblyExactOperator>(&I)) {
    if (ExactOp->isExact()) Key.Flags |= kFlagExact;
  }
  if (auto *GEP = dyn_cast<GetElementPtrInst>(&I)) {
    if (GEP->isInBounds()) Key.Flags |= kFlagInbounds;
  }

  if (auto *Cmp = dyn_cast<CmpInst>(&I)) {
    CmpInst::Predicate Pred = Cmp->getPredicate();
    const Value *LHS = Cmp->getOperand(0);
    const Value *RHS = Cmp->getOperand(1);
    // 比较规范化：x > y == y < x，x == y == y == x
    if (std::less<const Value *>()(RHS, LHS)) {
      std::swap(LHS, RHS);
      Pred = CmpInst::getSwappedPredicate(Pred);
    }
    Key.Pred = static_cast<unsigned>(Pred);
    Key.Ops.push_back(LHS);
    Key.Ops.push_back(RHS);
    return true;
  }

  for (const Use &U : I.operands()) Key.Ops.push_back(U.get());
  if (isCommutativeOpcode(Key.Opcode) && Key.Ops.size() == 2 &&
      std::less<const Value *>()(Key.Ops[1], Key.Ops[0])) {
    std::swap(Key.Ops[0], Key.Ops[1]);
  }
  return true;
}

// 沿支配树 DFS 维护作用域哈希表：进入块时记录新增键，离开子树时回滚，
// 保证复用的代表值一定支配当前指令。
class ScopedGVN {
 public:
  ScopedGVN(DominatorTree &DT) : DT(DT) {}

  unsigned run() {
    DomTreeNode *Root = DT.getRootNode();
    if (!Root) return 0;
    visitBlock(Root->getBlock());
    return Redundant;
  }

 private:
  void visitBlock(BasicBlock *BB) {
    const std::size_t Mark = InsertedKeys.size();
    for (auto BI = BB->begin(), BE = BB->end(); BI != BE;) {
      Instruction &I = *BI++;
      ExprKey Key;
      if (!buildKey(I, Key)) continue;

      auto It = Table.find(Key);
      if (It != Table.end() && It->second != &I &&
          It->second->getType() == I.getType()) {
        Instruction *Leader = It->second;
        I.replaceAllUsesWith(Leader);
        I.eraseFromParent();
        ++Redundant;
        continue;
      }

      auto Res = Table.emplace(Key, &I);
      if (Res.second) InsertedKeys.push_back(std::move(Key));
    }

    if (DomTreeNode *Node = DT.getNode(BB)) {
      for (DomTreeNode *Child : Node->children())
        visitBlock(Child->getBlock());
    }

    while (InsertedKeys.size() > Mark) {
      Table.erase(InsertedKeys.back());
      InsertedKeys.pop_back();
    }
  }

  DominatorTree &DT;
  unsigned Redundant = 0;
  std::unordered_map<ExprKey, Instruction *, ExprKeyHash> Table;
  std::vector<ExprKey> InsertedKeys;
};

}  // namespace

PreservedAnalyses MiniGVNPass::run(Function &F, FunctionAnalysisManager &AM) {
  if (F.isDeclaration()) return PreservedAnalyses::all();

  DominatorTree &DT = AM.getResult<DominatorTreeAnalysis>(F);
  ScopedGVN GVN(DT);
  const unsigned Count = GVN.run();
  if (Stats) Stats->gvnRedundant += Count;

  if (Count == 0) return PreservedAnalyses::all();
  // 只删除了指令、没有改 CFG；保守起见不声明保留任何分析
  return PreservedAnalyses::none();
}

}  // namespace mini
