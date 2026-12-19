#pragma once

#include "mini/ast.h"
#include "mini/chunk.h"

namespace mini {

// 将已通过 Resolver 标注的 AST 编译为字节码 Module
Module compile(const Program& program);

}  // namespace mini
