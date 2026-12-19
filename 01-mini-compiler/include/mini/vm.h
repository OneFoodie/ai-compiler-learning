#pragma once

#include "mini/chunk.h"
#include "mini/diagnostic.h"

namespace mini {

enum class InterpretResult { OK, RUNTIME_ERROR };

// 执行字节码；运行时错误写入 diags 并立即中止
InterpretResult run(const Module& module, DiagnosticSink& diags);

}  // namespace mini
