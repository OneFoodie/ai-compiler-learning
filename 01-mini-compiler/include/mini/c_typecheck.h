#pragma once

#include "mini/ast.h"
#include "mini/diagnostic.h"

namespace mini {

// C 标量类型检查：为每个表达式填充 Expr::ctype，检查隐式转换/条件/调用/返回类型。
void typecheckC(Program& program, DiagnosticSink& diags);

}  // namespace mini
