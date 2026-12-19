#pragma once

#include <memory>
#include <vector>

#include "mini/ast.h"
#include "mini/diagnostic.h"
#include "mini/token.h"

namespace mini {

// Token 流 -> Program；语法错误写入 diags 并尝试同步恢复
std::unique_ptr<Program> parse(const std::vector<Token>& tokens,
                               DiagnosticSink& diags);

}  // namespace mini
