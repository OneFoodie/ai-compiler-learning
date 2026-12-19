#ifndef MINI_NEWPM_MEM2REG_UTILS_H
#define MINI_NEWPM_MEM2REG_UTILS_H

#include "llvm/IR/Dominators.h"

namespace llvm {
class Function;
}

namespace mini {

// 把 F 中可提升的 alloca 提升为 SSA（供 mini-mem2reg 与 mini-global-to-ssa 复用）
bool promoteAllocasInFunction(llvm::Function &F, llvm::DominatorTree &DT,
                              unsigned &Promoted, unsigned &Phis);

}  // namespace mini

#endif  // MINI_NEWPM_MEM2REG_UTILS_H
