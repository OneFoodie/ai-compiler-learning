#ifndef MINI_MLIRGEN_H
#define MINI_MLIRGEN_H

#include "mini/Frontend.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"

#include <string>

namespace mini {

/// 把 mini 子集 AST 降级为 MLIR Module（mini + func/scf/memref/arith）。
mlir::OwningOpRef<mlir::ModuleOp> generateMLIR(
    mlir::MLIRContext &context, const ModuleAST &module,
    const std::string &sourceName, std::string &error);

}  // namespace mini

#endif  // MINI_MLIRGEN_H
