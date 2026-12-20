#ifndef MINI_PASSES_H
#define MINI_PASSES_H

namespace mini {

/// 注册自定义 Pass：P3-3 常量折叠/模式化简、局部 CSE、DCE、lowering to arith；
/// P3-4 mini-lower-print；P3-5 AI tensor ops lowering（mini-lower-tensor）。
void registerMiniPasses();

}  // namespace mini

#endif  // MINI_PASSES_H
