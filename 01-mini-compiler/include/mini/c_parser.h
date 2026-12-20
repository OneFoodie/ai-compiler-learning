#pragma once

#include <memory>
#include <string>
#include <vector>

#include "mini/ast.h"
#include "mini/diagnostic.h"
#include "mini/token.h"

namespace mini {

// 去掉 #include 等预处理行以及 /* ... */ 注释，保留行号。
std::string preprocessCSource(const std::string& source);

// 简单判断源码是否明显是 C 风格（#include / printf / int main(...) 等）。
bool looksLikeCSource(const std::string& source);

// C 子集前端：Token 流 -> 复用现有 Program/AST。
// 支持 int main()、类型声明、printf(...)、if/else/while/for/return、函数定义。
std::unique_ptr<Program> parseC(const std::vector<Token>& tokens,
                               DiagnosticSink& diags);

}  // namespace mini
