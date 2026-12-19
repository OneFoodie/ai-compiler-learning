#ifndef MINI_NEWPM_PASSES_H
#define MINI_NEWPM_PASSES_H

#include "llvm/IR/PassManager.h"
#include "llvm/Support/Error.h"

namespace llvm {
class Function;
class Module;
}  // namespace llvm

namespace mini {

// 各 pass 的优化计数（由驱动或测试传入，统计本次运行的结果）
struct PassStats {
  unsigned gvnRedundant = 0;
  unsigned licmHoisted = 0;
  unsigned folded = 0;
  unsigned dceRemoved = 0;
  unsigned sccpConsts = 0;
  unsigned sccpBranches = 0;
  unsigned adceRemoved = 0;
  unsigned adceBranches = 0;
  unsigned vectorizedLoops = 0;
  unsigned vectorizedInsts = 0;
  unsigned mem2regPromoted = 0;
  unsigned mem2regPhis = 0;
  unsigned inlinedCalls = 0;
  unsigned lsrReduced = 0;
  unsigned unrolledLoops = 0;
  unsigned unrolledIterations = 0;
  unsigned globalsPromoted = 0;
};

// 基于 DominatorTree 作用域哈希的全局值编号 / 公共子表达式消除
class MiniGVNPass : public llvm::RequiredPassInfoMixin<MiniGVNPass> {
 public:
  explicit MiniGVNPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 基于 LoopInfo + AAResults 的循环不变量外提（块内纯运算 + 不可别名的 load）
class MiniLICMPass : public llvm::RequiredPassInfoMixin<MiniLICMPass> {
 public:
  explicit MiniLICMPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 基于 ConstantFoldInstruction 的常量折叠
class MiniConstFoldPass : public llvm::RequiredPassInfoMixin<MiniConstFoldPass> {
 public:
  explicit MiniConstFoldPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 基于 isInstructionTriviallyDead 的死代码消除
class MiniDCEPass : public llvm::RequiredPassInfoMixin<MiniDCEPass> {
 public:
  explicit MiniDCEPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 稀疏条件常量传播（SCCP）：格值 Top/Const/Bottom + 可行边，折叠常量并剪枝死分支
class MiniSCCPPass : public llvm::RequiredPassInfoMixin<MiniSCCPPass> {
 public:
  explicit MiniSCCPPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 激进死代码消除（ADCE）：从根指令反向标记活跃；用后支配树 + 反向 IDF 保留控制依赖，
// 可删除普通 DCE 删不掉的死循环/phi 环，并把无用的条件分支改写为无条件分支
class MiniADCEPass : public llvm::RequiredPassInfoMixin<MiniADCEPass> {
 public:
  explicit MiniADCEPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 跨迭代循环向量化（SIMD width = 4）：
// 识别单块计数循环，用仿射下标 + 依赖距离向量判断跨迭代依赖是否合法；
// 生成向量主循环 + 标量余数循环，保持原循环 do-while 语义
class MiniLoopVectorizePass : public llvm::RequiredPassInfoMixin<MiniLoopVectorizePass> {
 public:
  explicit MiniLoopVectorizePass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 把局部 alloca 变量提升为 SSA（支配边界插 phi + 支配树 DFS 重命名）
class MiniMem2RegPass : public llvm::RequiredPassInfoMixin<MiniMem2RegPass> {
 public:
  explicit MiniMem2RegPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 全局变量提升（ModulePass）：把只在 main 中使用、仅作标量 load/store 的全局变量
// 转成 main 入口的 alloca 并复用 mem2reg 提升为 SSA
class MiniGlobalToSSAPass : public llvm::RequiredPassInfoMixin<MiniGlobalToSSAPass> {
 public:
  explicit MiniGlobalToSSAPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 函数内联（ModulePass）：内联叶子、非递归、直接调用
class MiniInlinePass : public llvm::RequiredPassInfoMixin<MiniInlinePass> {
 public:
  explicit MiniInlinePass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 循环强度削减：归纳变量 × 常量 → 派生归纳变量加法链
class MiniLSRPass : public llvm::RequiredPassInfoMixin<MiniLSRPass> {
 public:
  explicit MiniLSRPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 循环完全展开：常数 trip count（<= 16）的单块计数循环按迭代顺序展开为直线代码
class MiniUnrollPass : public llvm::RequiredPassInfoMixin<MiniUnrollPass> {
 public:
  explicit MiniUnrollPass(PassStats *Stats = nullptr) : Stats(Stats) {}
  llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &AM);

 private:
  PassStats *Stats;
};

// 用 PassBuilder 解析并运行 pipeline；支持自定义 pass 与 LLVM 内置 pass 混用。
// 例如: "function(mini-gvn,mini-licm,mini-fold,mini-dce)"
llvm::Error runMiniPipeline(llvm::Module &M, llvm::StringRef Pipeline,
                            PassStats *Stats = nullptr);

}  // namespace mini

#endif  // MINI_NEWPM_PASSES_H
