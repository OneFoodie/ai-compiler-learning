#include "mini/compiler.h"

#include <cstddef>
#include <utility>

namespace mini {

namespace {

class Compiler {
 public:
  explicit Compiler(const Program& program) : program_(program) {}

  Module compile() {
    module_.globalCount = program_.globalCount;
    module_.localCount = program_.localCount;
    module_.globals = program_.globalNames;

    chunk_ = &module_.main;
    for (const auto& stmt : program_.statements) compileStmt(*stmt);

    for (const auto& decl : program_.functions) {
      Function fn;
      fn.name = decl.name;
      fn.arity = static_cast<int>(decl.params.size());
      fn.localCount = decl.localCount;
      chunk_ = &fn.chunk;
      for (const auto& stmt : decl.body) compileStmt(*stmt);
      // 函数末尾隐式返回 nil
      emit(OpCode::NIL, decl.line, decl.col);
      emit(OpCode::RETURN, decl.line, decl.col);
      module_.functions.push_back(std::move(fn));
    }
    return std::move(module_);
  }

 private:
  Chunk& chunk() { return *chunk_; }

  int emit(OpCode op, int line, int col, int a = 0, int b = 0) {
    return chunk().emit(op, line, col, a, b);
  }

  int codeSize() { return static_cast<int>(chunk().code.size()); }

  void patch(int index, int target) {
    chunk().code[static_cast<std::size_t>(index)].a = target;
  }

  void compileStmt(const Stmt& stmt) {
    std::visit(
        Overloaded{
            [this](const LetStmt& s) {
              compileExpr(*s.initializer);
              if (s.isGlobal) {
                emit(OpCode::SET_GLOBAL, s.line, s.col, s.slot);
              } else {
                emit(OpCode::SET_LOCAL, s.line, s.col, s.slot);
              }
              emit(OpCode::POP, s.line, s.col);
            },
            [this](const PrintStmt& s) {
              compileExpr(*s.value);
              emit(OpCode::PRINT, s.line, s.col);
            },
            [this](const ExprStmt& s) {
              compileExpr(*s.expr);
              emit(OpCode::POP, s.line, s.col);
            },
            [this](const BlockStmt& s) {
              for (const auto& inner : s.statements) compileStmt(*inner);
            },
            [this](const IfStmt& s) {
              compileExpr(*s.condition);
              const int jumpElse =
                  emit(OpCode::JUMP_IF_FALSE, s.line, s.col, -1);
              compileStmt(*s.thenBranch);
              if (s.elseBranch) {
                const int jumpEnd = emit(OpCode::JUMP, s.line, s.col, -1);
                patch(jumpElse, codeSize());
                compileStmt(*s.elseBranch);
                patch(jumpEnd, codeSize());
              } else {
                patch(jumpElse, codeSize());
              }
            },
            [this](const WhileStmt& s) {
              const int loopStart = codeSize();
              compileExpr(*s.condition);
              const int jumpExit =
                  emit(OpCode::JUMP_IF_FALSE, s.line, s.col, -1);
              compileStmt(*s.body);
              emit(OpCode::JUMP, s.line, s.col, loopStart);
              patch(jumpExit, codeSize());
            },
            [this](const ReturnStmt& s) {
              compileExpr(*s.value);
              emit(OpCode::RETURN, s.line, s.col);
            },
        },
        stmt.node);
  }

  void compileExpr(const Expr& expr) {
    std::visit(
        Overloaded{
            [this](const NumberExpr& e) {
              const int idx = chunk().addConstant(makeNumber(e.value));
              emit(OpCode::CONSTANT, e.line, e.col, idx);
            },
            [this](const StringExpr& e) {
              const int idx = chunk().addConstant(makeString(e.value));
              emit(OpCode::CONSTANT, e.line, e.col, idx);
            },
            [this](const BoolExpr& e) {
              emit(e.value ? OpCode::TRUE : OpCode::FALSE, e.line, e.col);
            },
            [this](const NilExpr& e) { emit(OpCode::NIL, e.line, e.col); },
            [this](const VariableExpr& e) {
              if (e.isGlobal) {
                emit(OpCode::GET_GLOBAL, e.line, e.col, e.slot);
              } else {
                emit(OpCode::GET_LOCAL, e.line, e.col, e.slot);
              }
            },
            [this](const UnaryExpr& e) {
              compileExpr(*e.operand);
              OpCode opCode = OpCode::NEGATE;
              if (e.op == UnaryOp::NOT) {
                opCode = OpCode::NOT;
              } else if (e.op == UnaryOp::BITWISE_NOT) {
                opCode = OpCode::BITWISE_NOT;
              }
              emit(opCode, e.line, e.col);
            },
            [this](const BinaryExpr& e) { compileBinary(e); },
            [this](const AssignExpr& e) {
              compileExpr(*e.value);
              if (e.isGlobal) {
                emit(OpCode::SET_GLOBAL, e.line, e.col, e.slot);
              } else {
                emit(OpCode::SET_LOCAL, e.line, e.col, e.slot);
              }
            },
            [this](const ConditionalExpr& e) {
              compileExpr(*e.condition);
              const int jumpElse =
                  emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
              compileExpr(*e.thenBranch);
              const int jumpEnd = emit(OpCode::JUMP, e.line, e.col, -1);
              patch(jumpElse, codeSize());
              compileExpr(*e.elseBranch);
              patch(jumpEnd, codeSize());
            },
            [this](const CallExpr& e) {
              for (const auto& arg : e.arguments) compileExpr(*arg);
              emit(OpCode::CALL, e.line, e.col, e.functionIndex,
                   static_cast<int>(e.arguments.size()));
            },
            [this](const GroupingExpr& e) { compileExpr(*e.expr); },
        },
        expr.node);
  }

  void compileBinary(const BinaryExpr& e) {
    if (e.op == BinaryOp::AND) {
      compileAnd(e);
      return;
    }
    if (e.op == BinaryOp::OR) {
      compileOr(e);
      return;
    }
    compileExpr(*e.left);
    compileExpr(*e.right);
    switch (e.op) {
      case BinaryOp::ADD: emit(OpCode::ADD, e.line, e.col); break;
      case BinaryOp::SUBTRACT: emit(OpCode::SUBTRACT, e.line, e.col); break;
      case BinaryOp::MULTIPLY: emit(OpCode::MULTIPLY, e.line, e.col); break;
      case BinaryOp::DIVIDE: emit(OpCode::DIVIDE, e.line, e.col); break;
      case BinaryOp::MODULO: emit(OpCode::MODULO, e.line, e.col); break;
      case BinaryOp::EQUAL: emit(OpCode::EQUAL, e.line, e.col); break;
      case BinaryOp::NOT_EQUAL:
        emit(OpCode::EQUAL, e.line, e.col);
        emit(OpCode::NOT, e.line, e.col);
        break;
      case BinaryOp::GREATER: emit(OpCode::GREATER, e.line, e.col); break;
      case BinaryOp::GREATER_EQUAL:
        emit(OpCode::GREATER_EQUAL, e.line, e.col);
        break;
      case BinaryOp::LESS: emit(OpCode::LESS, e.line, e.col); break;
      case BinaryOp::LESS_EQUAL:
        emit(OpCode::LESS_EQUAL, e.line, e.col);
        break;
      case BinaryOp::BITWISE_AND:
        emit(OpCode::BITWISE_AND, e.line, e.col);
        break;
      case BinaryOp::BITWISE_OR:
        emit(OpCode::BITWISE_OR, e.line, e.col);
        break;
      case BinaryOp::BITWISE_XOR:
        emit(OpCode::BITWISE_XOR, e.line, e.col);
        break;
      case BinaryOp::SHIFT_LEFT:
        emit(OpCode::SHIFT_LEFT, e.line, e.col);
        break;
      case BinaryOp::SHIFT_RIGHT:
        emit(OpCode::SHIFT_RIGHT, e.line, e.col);
        break;
      default: break;
    }
  }

  // a && b（短路，且两端都必须是 bool）：
  //   a; JUMP_IF_FALSE Lfalse; b; JUMP_IF_FALSE Lfalse;
  //   TRUE; JUMP Lend; Lfalse: FALSE; Lend:
  void compileAnd(const BinaryExpr& e) {
    compileExpr(*e.left);
    const int jumpFalse1 = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
    compileExpr(*e.right);
    const int jumpFalse2 = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
    emit(OpCode::TRUE, e.line, e.col);
    const int jumpEnd = emit(OpCode::JUMP, e.line, e.col, -1);
    const int falseTarget = codeSize();
    patch(jumpFalse1, falseTarget);
    patch(jumpFalse2, falseTarget);
    emit(OpCode::FALSE, e.line, e.col);
    patch(jumpEnd, codeSize());
  }

  // a || b（短路，且两端都必须是 bool）：
  //   a; JUMP_IF_FALSE LcheckB; TRUE; JUMP Lend;
  //   LcheckB: b; JUMP_IF_FALSE Lfalse; TRUE; JUMP Lend;
  //   Lfalse: FALSE; Lend:
  void compileOr(const BinaryExpr& e) {
    compileExpr(*e.left);
    const int jumpCheckB = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
    emit(OpCode::TRUE, e.line, e.col);
    const int jumpEnd1 = emit(OpCode::JUMP, e.line, e.col, -1);
    patch(jumpCheckB, codeSize());
    compileExpr(*e.right);
    const int jumpFalse = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
    emit(OpCode::TRUE, e.line, e.col);
    const int jumpEnd2 = emit(OpCode::JUMP, e.line, e.col, -1);
    patch(jumpFalse, codeSize());
    emit(OpCode::FALSE, e.line, e.col);
    const int endTarget = codeSize();
    patch(jumpEnd1, endTarget);
    patch(jumpEnd2, endTarget);
  }

  const Program& program_;
  Module module_;
  Chunk* chunk_ = nullptr;
};

}  // namespace

Module compile(const Program& program) {
  Compiler compiler(program);
  return compiler.compile();
}

}  // namespace mini
