#pragma once

#include <string>

#include "mini/chunk.h"

namespace mini {

struct Program;

// 将字节码 Module 翻译为 x86-64（Windows x64 ABI）Intel 语法汇编文本。
// 值使用 64 位 NaN-boxing 表示，动态运算由 x64_runtime.c 中的 mini_rt_* 辅助函数完成。
std::string generateX64Assembly(const Module& module);

// C 前端原生 x86-64 后端：直接把已通过类型检查/解析的 C AST 生成原生 Windows x64
// 汇编（原生栈槽、寄存器参数 ABI、真实整数/浮点指令、直接调用 printf）。
std::string generateX64NativeAssembly(const Program& program);

}  // namespace mini
