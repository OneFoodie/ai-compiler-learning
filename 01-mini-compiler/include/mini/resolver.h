#pragma once

#include "mini/ast.h"
#include "mini/diagnostic.h"

namespace mini {

// 解析变量绑定（全局下标 / 局部槽位），检查未定义变量与重复声明，
// 并填充 Program 的 localCount / globalCount / globalNames
bool resolve(Program& program, DiagnosticSink& diags);

}  // namespace mini
