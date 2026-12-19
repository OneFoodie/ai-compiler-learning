#pragma once

#include <string>

#include "mini/ast.h"
#include "mini/diagnostic.h"

namespace mini {

// P2-1：将迷你语言子集（double / bool，无字符串、无函数）翻译为 LLVM IR 文本。
// 失败时写入 diags 并返回空字符串。
std::string emitLlvmIr(const Program& program, DiagnosticSink& diags);

}  // namespace mini
