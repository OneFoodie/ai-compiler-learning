#pragma once

#include <string>

namespace mini {

struct OptimizeOptions {
  bool mem2reg = true;          // 将可提升的 alloca / 单函数全局变量提升为 SSA（插入 phi）
  bool inlineCalls = true;      // 内联非递归用户函数并删除未引用函数
  bool unroll = true;           // SCEV 识别可数循环 + 小循环完全展开
  bool fold = true;             // 常量折叠 + 分支/select 化简 + 跨块常量传播
  bool gvn = true;              // 全局值编号 + 公共子表达式消除（支配树作用域）
  bool licm = true;             // 循环不变量外提（hoist 到唯一 preheader）
  bool lsr = true;              // 循环强度削减（归纳变量乘法 → 加法链）
  bool dce = true;              // 死代码消除（删除未使用的纯指令与不可达块）
  bool analyzeLiveness = false; // 生成块级活跃变量分析报告
  bool analyzeLoopAccess = false; // 生成循环内存访问分析报告
};

struct OptimizeResult {
  std::string ir;        // 优化后的 LLVM IR 文本
  std::string liveness;  // 活跃变量分析报告（仅 analyzeLiveness=true 时填充）
  std::string loopAccess; // 循环内存访问分析报告（仅 analyzeLoopAccess=true 时填充）
  int promoted = 0;      // mem2reg 提升的变量个数
  int inlinedCalls = 0;  // 内联的调用点数
  int unrolledLoops = 0; // 完全展开的循环个数
  int unrolledIterations = 0;  // 展开产生的迭代副本总数
  int gvnRedundant = 0;  // GVN/CSE 消除的冗余表达式数
  int licmHoisted = 0;   // LICM 外提到循环 preheader 的指令数
  int lsrReduced = 0;    // LSR 强度削减的乘法表达式数
  int folded = 0;        // 折叠 / 化简的指令数
  int removed = 0;       // DCE 删除的指令数（含不可达块）
};

// 对 mini_llvm 生成的 LLVM IR 文本执行常量折叠、DCE 与活跃变量分析
OptimizeResult optimizeLlvmIr(const std::string& irText,
                              const OptimizeOptions& options = {});

}  // namespace mini
