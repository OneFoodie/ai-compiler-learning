#ifndef MINI_DIALECT_H
#define MINI_DIALECT_H

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Dialect.h"
#include "mlir/IR/OpDefinition.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "mini/MiniOpsDialect.h.inc"

#define GET_OP_CLASSES
#include "mini/MiniOps.h.inc"

#endif // MINI_DIALECT_H
