#pragma once

#include <string>
#include <vector>

#include "mini/diagnostic.h"
#include "mini/token.h"

namespace mini {

// 源码 -> Token 流（末尾保证有 END_OF_FILE）；词法错误写入 diags 后继续扫描
std::vector<Token> tokenize(const std::string& source, DiagnosticSink& diags);

}  // namespace mini
