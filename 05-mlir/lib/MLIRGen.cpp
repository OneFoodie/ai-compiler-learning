#include "mini/MLIRGen.h"

#include "mini/Dialect.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Location.h"
#include "mlir/IR/Verifier.h"

#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <string>
#include <utility>

using namespace mlir;
namespace mini_dialect = ::mlir::mini;

namespace mini {

namespace {

class MLIRGenImpl {
public:
  MLIRGenImpl(MLIRContext &context, std::string sourceName)
      : context(context), builder(&context), sourceName(std::move(sourceName)) {}

  OwningOpRef<ModuleOp> generate(const ModuleAST &ast, std::string &error) {
    auto module = ModuleOp::create(builder.getUnknownLoc());
    this->module = module;

    for (const auto &function : ast.functions) {
      if (!genFunction(function)) {
        error = errorMessage;
        return nullptr;
      }
    }

    if (failed(verify(module))) {
      error = "MLIR module verification failed";
      return nullptr;
    }
    return module;
  }

private:
  MLIRContext &context;
  OpBuilder builder;
  std::string sourceName;
  ModuleOp module;
  Block *entryBlock = nullptr;
  llvm::StringMap<Value> locals;
  int controlDepth = 0;
  std::string errorMessage;

  Type i32() const { return IntegerType::get(&context, 32); }
  Type memrefI32() const { return MemRefType::get({}, i32()); }

  Location loc(int line, int col) {
    return FileLineColLoc::get(builder.getStringAttr(sourceName),
                               static_cast<unsigned>(line),
                               static_cast<unsigned>(col));
  }

  bool fail(const Stmt &stmt, const std::string &message) {
    if (errorMessage.empty()) {
      errorMessage = sourceName + ":" + std::to_string(stmt.line) + ":" +
                     std::to_string(stmt.col) + ": " + message;
    }
    return false;
  }

  bool fail(const Expr &expr, const std::string &message) {
    if (errorMessage.empty()) {
      errorMessage = sourceName + ":" + std::to_string(expr.line) + ":" +
                     std::to_string(expr.col) + ": " + message;
    }
    return false;
  }

  Value makeConstant(int64_t value, int line, int col) {
    return mini_dialect::ConstantOp::create(builder, loc(line, col),
                                            static_cast<int32_t>(value))
        .getResult();
  }

  Value createVariableSlot(const Location &location) {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(entryBlock);
    return memref::AllocaOp::create(builder, location, memrefI32(), ValueRange{});
  }

  Value loadVariable(llvm::StringRef name, const Expr &expr) {
    auto it = locals.find(name);
    if (it == locals.end()) {
      fail(expr, "undefined variable '" + name.str() + "'");
      return Value();
    }
    return memref::LoadOp::create(builder, loc(expr.line, expr.col), it->second,
                                  ValueRange{})
        .getResult();
  }

  bool storeVariable(llvm::StringRef name, Value value, const Stmt &stmt) {
    auto it = locals.find(name);
    if (it == locals.end()) {
      return fail(stmt, "undefined variable '" + name.str() + "'");
    }
    memref::StoreOp::create(builder, loc(stmt.line, stmt.col), value, it->second,
                            ValueRange{});
    return true;
  }

  bool genFunction(const FunctionAST &fn) {
    SmallVector<Type> argTypes(fn.params.size(), i32());
    auto funcType = builder.getFunctionType(argTypes, TypeRange{i32()});
    builder.setInsertionPointToEnd(module.getBody());
    auto function =
        func::FuncOp::create(builder, loc(fn.line, fn.col), fn.name, funcType);

    Block *entry = function.addEntryBlock();
    entryBlock = entry;
    locals.clear();
    controlDepth = 0;

    // 参数也保存到函数入口的栈槽里，方便后续赋值和读写在 IR 中统一表示。
    builder.setInsertionPointToStart(entry);
    for (size_t i = 0; i < fn.params.size(); ++i) {
      if (locals.count(fn.params[i])) {
        Stmt fake;
        fake.line = fn.line;
        fake.col = fn.col;
        return fail(fake, "duplicate parameter '" + fn.params[i] + "'");
      }
      Value slot = memref::AllocaOp::create(builder, loc(fn.line, fn.col),
                                            memrefI32(), ValueRange{});
      memref::StoreOp::create(builder, loc(fn.line, fn.col),
                              entry->getArgument(i), slot, ValueRange{});
      locals[fn.params[i]] = slot;
    }
    builder.setInsertionPointToEnd(entry);

    for (const auto &stmt : fn.body) {
      if (!genStmt(*stmt)) return false;
    }

    // 和 C 的 main 一样，缺少显式 return 时补 return 0。
    Block *current = builder.getInsertionBlock();
    if (current && !current->mightHaveTerminator()) {
      Value zero = makeConstant(0, fn.line, fn.col);
      func::ReturnOp::create(builder, loc(fn.line, fn.col), zero);
    }
    return true;
  }

  Value genCond(const Expr &expr) {
    Value value = genExpr(expr);
    if (!value) return Value();
    if (value.getType().isInteger(1)) return value;
    Value zero = makeConstant(0, expr.line, expr.col);
    return arith::CmpIOp::create(builder, loc(expr.line, expr.col),
                                 arith::CmpIPredicate::ne, value, zero)
        .getResult();
  }

  Value genExpr(const Expr &expr) {
    switch (expr.kind) {
    case ExprKind::IntLit:
      return makeConstant(expr.intValue, expr.line, expr.col);
    case ExprKind::Var:
      return loadVariable(expr.name, expr);
    case ExprKind::Unary: {
      if (expr.name == "-") {
        Value operand = genExpr(*expr.operands[0]);
        if (!operand) return Value();
        Value zero = makeConstant(0, expr.line, expr.col);
        return mini_dialect::SubOp::create(builder, loc(expr.line, expr.col),
                                           zero, operand)
            .getResult();
      }
      fail(expr, "unsupported unary operator '" + expr.name + "'");
      return Value();
    }
    case ExprKind::Binary: {
      Value lhs = genExpr(*expr.operands[0]);
      if (!lhs) return Value();
      Value rhs = genExpr(*expr.operands[1]);
      if (!rhs) return Value();
      Location location = loc(expr.line, expr.col);

      if (expr.name == "+")
        return mini_dialect::AddOp::create(builder, location, lhs, rhs)
            .getResult();
      if (expr.name == "-")
        return mini_dialect::SubOp::create(builder, location, lhs, rhs)
            .getResult();
      if (expr.name == "*")
        return mini_dialect::MulOp::create(builder, location, lhs, rhs)
            .getResult();
      if (expr.name == "/")
        return mini_dialect::DivOp::create(builder, location, lhs, rhs)
            .getResult();

      arith::CmpIPredicate predicate;
      if (expr.name == "==")
        predicate = arith::CmpIPredicate::eq;
      else if (expr.name == "!=")
        predicate = arith::CmpIPredicate::ne;
      else if (expr.name == "<")
        predicate = arith::CmpIPredicate::slt;
      else if (expr.name == "<=")
        predicate = arith::CmpIPredicate::sle;
      else if (expr.name == ">")
        predicate = arith::CmpIPredicate::sgt;
      else if (expr.name == ">=")
        predicate = arith::CmpIPredicate::sge;
      else {
        fail(expr, "unsupported binary operator '" + expr.name + "'");
        return Value();
      }
      return arith::CmpIOp::create(builder, location, predicate, lhs, rhs)
          .getResult();
    }
    case ExprKind::Call: {
      SmallVector<Value> args;
      for (const auto &argExpr : expr.operands) {
        Value arg = genExpr(*argExpr);
        if (!arg) return Value();
        args.push_back(arg);
      }
      auto call = func::CallOp::create(
          builder, loc(expr.line, expr.col), TypeRange{i32()},
          SymbolRefAttr::get(builder.getContext(), expr.name), args);
      return call.getResult(0);
    }
    }
    return Value();
  }

  bool genBlockBody(const Stmt &block) {
    for (const auto &stmt : block.body) {
      if (!genStmt(*stmt)) return false;
    }
    return true;
  }

  bool genIf(const Stmt &stmt) {
    Value cond = genCond(*stmt.cond);
    if (!cond) return false;
    bool hasElse = stmt.elseStmt != nullptr;
    auto ifOp = scf::IfOp::create(builder, loc(stmt.line, stmt.col), cond, hasElse);

    {
      OpBuilder::InsertionGuard guard(builder);
      if (ifOp.getThenRegion().empty()) ifOp.getThenRegion().emplaceBlock();
      Block *thenBlock = &ifOp.getThenRegion().front();
      builder.setInsertionPointToStart(thenBlock);
      ++controlDepth;
      bool ok = genStmt(*stmt.thenStmt);
      --controlDepth;
      if (!ok) return false;
      if (!thenBlock->mightHaveTerminator()) {
        builder.setInsertionPointToEnd(thenBlock);
        scf::YieldOp::create(builder, loc(stmt.line, stmt.col));
      }
    }

    if (hasElse) {
      OpBuilder::InsertionGuard guard(builder);
      if (ifOp.getElseRegion().empty()) ifOp.getElseRegion().emplaceBlock();
      Block *elseBlock = &ifOp.getElseRegion().front();
      builder.setInsertionPointToStart(elseBlock);
      ++controlDepth;
      bool ok = genStmt(*stmt.elseStmt);
      --controlDepth;
      if (!ok) return false;
      if (!elseBlock->mightHaveTerminator()) {
        builder.setInsertionPointToEnd(elseBlock);
        scf::YieldOp::create(builder, loc(stmt.line, stmt.col));
      }
    }
    return true;
  }

  bool genWhile(const Stmt &stmt) {
    auto whileOp = scf::WhileOp::create(builder, loc(stmt.line, stmt.col),
                                        TypeRange{}, ValueRange{});
    if (whileOp.getBefore().empty()) whileOp.getBefore().emplaceBlock();
    if (whileOp.getAfter().empty()) whileOp.getAfter().emplaceBlock();

    OpBuilder::InsertionGuard guard(builder);
    Block *before = &whileOp.getBefore().front();
    builder.setInsertionPointToStart(before);
    Value cond = genCond(*stmt.cond);
    if (!cond) return false;
    builder.setInsertionPointToEnd(before);
    scf::ConditionOp::create(builder, loc(stmt.line, stmt.col), cond, ValueRange{});

    Block *after = &whileOp.getAfter().front();
    builder.setInsertionPointToStart(after);
    ++controlDepth;
    bool ok = genStmt(*stmt.thenStmt);
    --controlDepth;
    if (!ok) return false;
    if (!after->mightHaveTerminator()) {
      builder.setInsertionPointToEnd(after);
      scf::YieldOp::create(builder, loc(stmt.line, stmt.col));
    }
    return true;
  }

  bool atTerminatedEnd() const {
    Block *block = builder.getInsertionBlock();
    if (!block || !block->mightHaveTerminator()) return false;
    return builder.getInsertionPoint() == block->end();
  }

  bool genStmt(const Stmt &stmt) {
    // 如果已经在该 block 的 terminator 之后，忽略不可达语句；
    // 注意 scf.if 的 block 自带隐式 yield，插入点在 start 时仍可正常插入。
    if (atTerminatedEnd()) return true;

    switch (stmt.kind) {
    case StmtKind::Block:
      return genBlockBody(stmt);
    case StmtKind::VarDecl: {
      if (locals.count(stmt.name))
        return fail(stmt, "duplicate variable '" + stmt.name + "'");
      Value init = genExpr(*stmt.expr);
      if (!init) return false;
      Value slot = createVariableSlot(loc(stmt.line, stmt.col));
      if (!storeVariableNew(stmt.name, init, slot, stmt)) return false;
      return true;
    }
    case StmtKind::Assign: {
      Value value = genExpr(*stmt.expr);
      if (!value) return false;
      return storeVariable(stmt.name, value, stmt);
    }
    case StmtKind::Print: {
      Value value = genExpr(*stmt.expr);
      if (!value) return false;
      mini_dialect::PrintOp::create(builder, loc(stmt.line, stmt.col), value);
      return true;
    }
    case StmtKind::Return: {
      if (controlDepth > 0)
        return fail(stmt, "return inside if/while is not supported yet");
      Value value = genExpr(*stmt.expr);
      if (!value) return false;
      func::ReturnOp::create(builder, loc(stmt.line, stmt.col), value);
      return true;
    }
    case StmtKind::If:
      return genIf(stmt);
    case StmtKind::While:
      return genWhile(stmt);
    }
    return true;
  }

  bool storeVariableNew(llvm::StringRef name, Value value, Value slot,
                        const Stmt &stmt) {
    memref::StoreOp::create(builder, loc(stmt.line, stmt.col), value, slot,
                            ValueRange{});
    locals[name] = slot;
    return true;
  }
};

}  // namespace

OwningOpRef<ModuleOp> generateMLIR(MLIRContext &context,
                                   const ModuleAST &module,
                                   const std::string &sourceName,
                                   std::string &error) {
  return MLIRGenImpl(context, sourceName).generate(module, error);
}

}  // namespace mini
