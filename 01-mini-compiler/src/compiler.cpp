#include "mini/compiler.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>
#include <utility>

namespace mini {

namespace {

int alignUp(int v, int align) {
  if (align < 1) align = 1;
  return (v + align - 1) / align * align;
}

class Compiler {
 public:
  explicit Compiler(const Program& program) : program_(program) {}

  Module compile() {
    module_.globalCount = program_.globalCount;
    module_.localCount = program_.localCount;
    module_.globals = program_.globalNames;
    module_.isC = program_.isC;

    if (program_.isC) computeGlobalLayout();

    chunk_ = &module_.main;
    currentFunction_ = nullptr;
    if (program_.isC) {
      emit(OpCode::C_ENTER_GLOBALS, 1, 1, globalSize_);
    }
    for (const auto& stmt : program_.statements) compileStmt(*stmt);

    for (auto& decl : program_.functions) {
      Function fn;
      fn.name = decl.name;
      fn.arity = static_cast<int>(decl.params.size());
      fn.localCount = decl.localCount;
      chunk_ = &fn.chunk;
      currentFunction_ = &decl;
      if (program_.isC) {
        const int frameSize = computeFunctionLayout(decl);
        emit(OpCode::C_ENTER_FRAME, decl.line, decl.col, frameSize);
        // 将值栈上的实参拷贝到本地内存对象
        for (std::size_t i = 0; i < decl.params.size(); ++i) {
          const int off = localOffsets_[static_cast<int>(i)];
          emit(OpCode::C_LOCAL_ADDR, decl.line, decl.col, off);
          emit(OpCode::GET_LOCAL, decl.line, decl.col, static_cast<int>(i));
          CType pt = i < decl.paramTypes.size()
                         ? decl.paramTypes[i]
                         : makeCType(CTypeKind::Int);
          if (pt.kind == CTypeKind::Unknown) pt = makeCType(CTypeKind::Int);
          emit(OpCode::C_STORE, decl.line, decl.col,
               static_cast<int>(pt.kind));
          emit(OpCode::POP, decl.line, decl.col);
        }
        for (const auto& stmt : decl.body) compileStmt(*stmt);
        // 函数末尾隐式返回
        CType rt = decl.returnType;
        if (rt.kind == CTypeKind::Unknown) rt = makeCType(CTypeKind::Int);
        if (rt.kind == CTypeKind::Void) {
          emit(OpCode::NIL, decl.line, decl.col);
        } else {
          int idx = chunk().addConstant(makeNumber(0.0));
          emit(OpCode::CONSTANT, decl.line, decl.col, idx);
          emitCastKind(makeCType(CTypeKind::Double), rt, decl.line, decl.col);
        }
        emit(OpCode::C_LEAVE_FRAME, decl.line, decl.col);
        emit(OpCode::RETURN, decl.line, decl.col);
      } else {
        for (const auto& stmt : decl.body) compileStmt(*stmt);
        emit(OpCode::NIL, decl.line, decl.col);
        emit(OpCode::RETURN, decl.line, decl.col);
      }
      currentFunction_ = nullptr;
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

  static CType decay(const CType& t) { return cDecayType(t); }

  static bool isPointer(const CType& t) {
    return t.kind == CTypeKind::Pointer;
  }

  void emitCastKind(const CType& fromRaw, const CType& to, int line, int col) {
    if (!program_.isC || to.kind == CTypeKind::Unknown ||
        to.kind == CTypeKind::Void) {
      return;
    }
    const CType from = decay(fromRaw);
    if (from.kind == CTypeKind::Unknown) return;
    if (from.kind == CTypeKind::Pointer && to.kind == CTypeKind::Pointer) {
      return;
    }
    if (from.kind == to.kind) {
      if (from.kind == CTypeKind::Float) {
        emit(OpCode::C_CAST, line, col, static_cast<int>(to.kind),
             static_cast<int>(from.kind));
      }
      return;
    }
    emit(OpCode::C_CAST, line, col, static_cast<int>(to.kind),
         static_cast<int>(from.kind));
  }

  // ---------- 布局计算 ----------

  void computeGlobalLayout() {
    globalOffsets_.clear();
    std::unordered_map<int, CType> types;
    for (const auto& stmt : program_.statements) {
      if (const auto* let = std::get_if<LetStmt>(&stmt->node)) {
        if (let->isGlobal) types[let->slot] = let->declType;
      }
    }
    int offset = 0;
    int maxAlign = 1;
    for (int slot = 0; slot < program_.globalCount; ++slot) {
      auto it = types.find(slot);
      CType t = it != types.end() ? it->second : makeCType(CTypeKind::Int);
      const int a = cAlignOf(t);
      offset = alignUp(offset, a);
      globalOffsets_[slot] = offset;
      int sz = cSizeOf(t);
      if (sz <= 0) sz = 1;
      offset += sz;
      if (a > maxAlign) maxAlign = a;
    }
    globalSize_ = alignUp(offset, maxAlign);
  }

  void collectLocalTypes(
      const std::vector<StmtPtr>& body,
      std::unordered_map<int, CType>& types) const {
    for (const auto& stmt : body) {
      if (!stmt) continue;
      if (const auto* let = std::get_if<LetStmt>(&stmt->node)) {
        types[let->slot] = let->declType;
      } else if (const auto* block = std::get_if<BlockStmt>(&stmt->node)) {
        collectLocalTypes(block->statements, types);
      } else if (const auto* ifs = std::get_if<IfStmt>(&stmt->node)) {
        if (ifs->thenBranch) {
          if (const auto* tb =
                  std::get_if<BlockStmt>(&ifs->thenBranch->node)) {
            collectLocalTypes(tb->statements, types);
          } else if (const auto* tl =
                         std::get_if<LetStmt>(&ifs->thenBranch->node)) {
            types[tl->slot] = tl->declType;
          }
        }
        if (ifs->elseBranch) {
          if (const auto* eb =
                  std::get_if<BlockStmt>(&ifs->elseBranch->node)) {
            collectLocalTypes(eb->statements, types);
          } else if (const auto* el =
                         std::get_if<LetStmt>(&ifs->elseBranch->node)) {
            types[el->slot] = el->declType;
          }
        }
      } else if (const auto* wh = std::get_if<WhileStmt>(&stmt->node)) {
        if (wh->body) {
          if (const auto* bb = std::get_if<BlockStmt>(&wh->body->node)) {
            collectLocalTypes(bb->statements, types);
          } else if (const auto* bl =
                         std::get_if<LetStmt>(&wh->body->node)) {
            types[bl->slot] = bl->declType;
          }
        }
      }
    }
  }

  int computeFunctionLayout(const FunctionDecl& fn) {
    localOffsets_.clear();
    std::unordered_map<int, CType> types;
    for (std::size_t i = 0; i < fn.params.size(); ++i) {
      CType pt = i < fn.paramTypes.size() ? fn.paramTypes[i]
                                          : makeCType(CTypeKind::Int);
      if (pt.kind == CTypeKind::Unknown) pt = makeCType(CTypeKind::Int);
      types[static_cast<int>(i)] = pt;
    }
    collectLocalTypes(fn.body, types);
    int offset = 0;
    int maxAlign = 1;
    for (int slot = 0; slot < fn.localCount; ++slot) {
      auto it = types.find(slot);
      CType t = it != types.end() ? it->second : makeCType(CTypeKind::Int);
      const int a = cAlignOf(t);
      offset = alignUp(offset, a);
      localOffsets_[slot] = offset;
      int sz = cSizeOf(t);
      if (sz <= 0) sz = 1;
      offset += sz;
      if (a > maxAlign) maxAlign = a;
    }
    return alignUp(offset, maxAlign);
  }

  // ---------- 语句 ----------

  void compileStmt(const Stmt& stmt) {
    if (program_.isC) {
      compileStmtC(stmt);
      return;
    }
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
            [this](const PrintfStmt& s) {
              compileExpr(*s.format);
              for (const auto& arg : s.arguments) compileExpr(*arg);
              emit(OpCode::PRINTF, s.line, s.col, 0,
                   static_cast<int>(s.arguments.size()));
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

  void compileStmtC(const Stmt& stmt) {
    std::visit(
        Overloaded{
            [this](const LetStmt& s) {
              if (s.isGlobal) {
                const int off = globalOffsets_[s.slot];
                auto emitAddr = [this, off, &s]() {
                  emit(OpCode::C_GLOBAL_ADDR, s.line, s.col, off);
                };
                compileInitAt(emitAddr, s.declType, s.initializer.get(),
                              s.line, s.col);
              } else {
                const int off = localOffsets_[s.slot];
                auto emitAddr = [this, off, &s]() {
                  emit(OpCode::C_LOCAL_ADDR, s.line, s.col, off);
                };
                compileInitAt(emitAddr, s.declType, s.initializer.get(),
                              s.line, s.col);
              }
            },
            [this](const PrintStmt& s) {
              compileExpr(*s.value);
              emit(OpCode::PRINT, s.line, s.col);
            },
            [this](const PrintfStmt& s) {
              compileExpr(*s.format);
              for (const auto& arg : s.arguments) compileExpr(*arg);
              emit(OpCode::PRINTF, s.line, s.col, 0,
                   static_cast<int>(s.arguments.size()));
            },
            [this](const ExprStmt& s) {
              compileExpr(*s.expr);
              emit(OpCode::POP, s.line, s.col);
            },
            [this](const BlockStmt& s) {
              for (const auto& inner : s.statements) compileStmtC(*inner);
            },
            [this](const IfStmt& s) {
              compileConditionC(*s.condition, s.line, s.col);
              const int jumpElse =
                  emit(OpCode::JUMP_IF_FALSE, s.line, s.col, -1);
              compileStmtC(*s.thenBranch);
              if (s.elseBranch) {
                const int jumpEnd = emit(OpCode::JUMP, s.line, s.col, -1);
                patch(jumpElse, codeSize());
                compileStmtC(*s.elseBranch);
                patch(jumpEnd, codeSize());
              } else {
                patch(jumpElse, codeSize());
              }
            },
            [this](const WhileStmt& s) {
              const int loopStart = codeSize();
              compileConditionC(*s.condition, s.line, s.col);
              const int jumpExit =
                  emit(OpCode::JUMP_IF_FALSE, s.line, s.col, -1);
              compileStmtC(*s.body);
              emit(OpCode::JUMP, s.line, s.col, loopStart);
              patch(jumpExit, codeSize());
            },
            [this](const ReturnStmt& s) {
              compileExpr(*s.value);
              if (currentFunction_ != nullptr) {
                CType rt = currentFunction_->returnType;
                if (rt.kind != CTypeKind::Unknown) {
                  emitCastKind(s.value->ctype, rt, s.line, s.col);
                }
              }
              emit(OpCode::C_LEAVE_FRAME, s.line, s.col);
              emit(OpCode::RETURN, s.line, s.col);
            },
        },
        stmt.node);
  }

  void compileConditionC(const Expr& expr, int line, int col) {
    compileExpr(expr);
    emit(OpCode::C_TRUTHY, line, col,
         static_cast<int>(decay(expr.ctype).kind));
  }

  void compileInitAt(const std::function<void()>& emitAddr, const CType& type,
                     const Expr* init, int line, int col) {
    if (type.kind == CTypeKind::Array) {
      const int total = cSizeOf(type);
      if (total > 0) {
        emitAddr();
        emit(OpCode::C_MEMZERO, line, col, total);
      }
      CType elem = type.element ? *type.element : makeCType(CTypeKind::Int);
      if (init == nullptr) return;
      if (const auto* list = std::get_if<InitListExpr>(&init->node)) {
        int elemSize = cSizeOf(elem);
        if (elemSize <= 0) elemSize = 1;
        const int n = std::min(static_cast<int>(list->elements.size()),
                               type.arrayLen);
        for (int i = 0; i < n; ++i) {
          auto subAddr = [this, &emitAddr, i, elemSize, line, col]() {
            emitAddr();
            if (i * elemSize != 0) {
              emit(OpCode::C_PADDR, line, col, i * elemSize);
            }
          };
          compileInitAt(subAddr, elem, list->elements[static_cast<std::size_t>(i)].get(),
                        line, col);
        }
      } else if (const auto* str = std::get_if<StringExpr>(&init->node)) {
        if (cIsCharType(elem)) {
          const std::string& text = str->value;
          const int maxN = type.arrayLen;
          for (int i = 0; i < maxN &&
                          i <= static_cast<int>(text.size());
               ++i) {
            const unsigned char ch =
                i < static_cast<int>(text.size())
                    ? static_cast<unsigned char>(text[static_cast<std::size_t>(i)])
                    : 0;
            emitAddr();
            if (i != 0) emit(OpCode::C_PADDR, line, col, i);
            int idx = chunk().addConstant(makeNumber(static_cast<double>(ch)));
            emit(OpCode::CONSTANT, line, col, idx);
            emitCastKind(makeCType(CTypeKind::Double),
                         makeCType(CTypeKind::UChar), line, col);
            emit(OpCode::C_STORE, line, col,
                 static_cast<int>(CTypeKind::UChar));
            emit(OpCode::POP, line, col);
          }
        }
      }
      return;
    }
    if (type.kind == CTypeKind::Struct) {
      const int total = cSizeOf(type);
      if (total > 0) {
        emitAddr();
        emit(OpCode::C_MEMZERO, line, col, total);
      }
      if (init == nullptr) return;
      if (const auto* list = std::get_if<InitListExpr>(&init->node)) {
        if (type.record) {
          const auto& fields = type.record->fields;
          const int n = std::min(static_cast<int>(list->elements.size()),
                                 static_cast<int>(fields.size()));
          for (int i = 0; i < n; ++i) {
            const int off = fields[static_cast<std::size_t>(i)].offset;
            auto subAddr = [this, &emitAddr, off, line, col]() {
              emitAddr();
              if (off != 0) emit(OpCode::C_PADDR, line, col, off);
            };
            compileInitAt(subAddr, fields[static_cast<std::size_t>(i)].type,
                          list->elements[static_cast<std::size_t>(i)].get(),
                          line, col);
          }
        }
      } else {
        emitAddr();
        compileAddress(*init);
        emit(OpCode::C_COPY, line, col, total);
        emit(OpCode::POP, line, col);
      }
      return;
    }
    // 标量 / 指针 / 枚举
    if (init != nullptr) {
      emitAddr();
      compileExpr(*init);
      emitCastKind(init->ctype, type, line, col);
      emit(OpCode::C_STORE, line, col, static_cast<int>(type.kind));
      emit(OpCode::POP, line, col);
    } else {
      const int sz = cSizeOf(type);
      if (sz > 0) {
        emitAddr();
        emit(OpCode::C_MEMZERO, line, col, sz);
      }
    }
  }

  // ---------- 地址计算 ----------

  void emitVarAddress(const VariableExpr& v) {
    if (v.isGlobal) {
      emit(OpCode::C_GLOBAL_ADDR, v.line, v.col, globalOffsets_[v.slot]);
    } else {
      emit(OpCode::C_LOCAL_ADDR, v.line, v.col, localOffsets_[v.slot]);
    }
  }

  static const CField* findField(const CType& structType,
                                 const std::string& name) {
    if (!structType.record) return nullptr;
    for (const auto& f : structType.record->fields) {
      if (f.name == name) return &f;
    }
    return nullptr;
  }

  void compileAddress(const Expr& e) {
    if (const auto* v = std::get_if<VariableExpr>(&e.node)) {
      emitVarAddress(*v);
      return;
    }
    if (const auto* g = std::get_if<GroupingExpr>(&e.node)) {
      compileAddress(*g->expr);
      return;
    }
    if (const auto* idx = std::get_if<IndexExpr>(&e.node)) {
      const CType baseRaw = idx->base->ctype;
      if (baseRaw.kind == CTypeKind::Array) {
        compileAddress(*idx->base);
      } else {
        compileExpr(*idx->base);
      }
      compileExpr(*idx->index);
      int elemSize = cSizeOf(e.ctype);
      if (elemSize <= 0) elemSize = 1;
      emit(OpCode::C_PADD, idx->line, idx->col, elemSize);
      return;
    }
    if (const auto* m = std::get_if<MemberExpr>(&e.node)) {
      CType structType;
      if (m->arrow) {
        CType p = decay(m->object->ctype);
        structType = p.pointee ? *p.pointee : makeCType(CTypeKind::Unknown);
        compileExpr(*m->object);
      } else {
        structType = m->object->ctype;
        compileAddress(*m->object);
      }
      const CField* field = findField(structType, m->member);
      if (field != nullptr && field->offset != 0) {
        emit(OpCode::C_PADDR, m->line, m->col, field->offset);
      }
      return;
    }
    if (const auto* u = std::get_if<UnaryExpr>(&e.node)) {
      if (u->op == UnaryOp::DEREF) {
        compileExpr(*u->operand);
        return;
      }
    }
    // 非左值兜底：按值求值（内部不应到达）
    compileExpr(e);
  }

  // ---------- 表达式 ----------

  void compileExpr(const Expr& expr) {
    if (program_.isC) {
      compileExprC(expr);
      return;
    }
    compileExprMini(expr);
  }

  void compileExprMini(const Expr& expr) {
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
            [this](const CastExpr& e) {
              compileExpr(*e.operand);
              emit(OpCode::C_CAST, e.line, e.col,
                   static_cast<int>(e.target.kind));
            },
            [this](const auto&) { emit(OpCode::NIL, 0, 0); },
        },
        expr.node);
  }

  void compileExprC(const Expr& expr) {
    std::visit(
        Overloaded{
            [this, &expr](const NumberExpr& e) {
              const int idx = chunk().addConstant(makeNumber(e.value));
              emit(OpCode::CONSTANT, e.line, e.col, idx);
              // 字面量常量以 double 存储，再按字面量静态类型插入 C 转换：
              // float 舍入、整数规范化、double 直接复用。
              emitCastKind(makeCType(CTypeKind::Double), expr.ctype, e.line,
                           e.col);
            },
            [this](const StringExpr& e) {
              const int idx = chunk().addConstant(makeString(e.value));
              emit(OpCode::C_STR, e.line, e.col, idx);
            },
            [this](const BoolExpr& e) {
              emit(e.value ? OpCode::TRUE : OpCode::FALSE, e.line, e.col);
            },
            [this](const NilExpr& e) { emit(OpCode::NIL, e.line, e.col); },
            [this, &expr](const VariableExpr& e) {
              emitVarAddress(e);
              if (expr.ctype.kind != CTypeKind::Array &&
                  expr.ctype.kind != CTypeKind::Struct &&
                  expr.ctype.kind != CTypeKind::Unknown) {
                emit(OpCode::C_LOAD, e.line, e.col,
                     static_cast<int>(expr.ctype.kind));
              }
            },
            [this, &expr](const UnaryExpr& e) {
              if (e.op == UnaryOp::ADDRESS_OF) {
                compileAddress(*e.operand);
                return;
              }
              if (e.op == UnaryOp::DEREF) {
                compileExpr(*e.operand);
                if (expr.ctype.kind == CTypeKind::Array ||
                    expr.ctype.kind == CTypeKind::Struct) {
                  return;
                }
                emit(OpCode::C_LOAD, e.line, e.col,
                     static_cast<int>(expr.ctype.kind));
                return;
              }
              compileExpr(*e.operand);
              if (e.op == UnaryOp::NOT) {
                emit(OpCode::C_TRUTHY, e.line, e.col,
                     static_cast<int>(decay(e.operand->ctype).kind));
                emit(OpCode::NOT, e.line, e.col);
              } else if (e.op == UnaryOp::NEGATE) {
                emitCastKind(e.operand->ctype, expr.ctype, e.line, e.col);
                if (cIsInteger(expr.ctype.kind)) {
                  emit(OpCode::C_INEG, e.line, e.col,
                       static_cast<int>(expr.ctype.kind));
                } else {
                  emit(OpCode::NEGATE, e.line, e.col);
                  if (expr.ctype.kind == CTypeKind::Float) {
                    emit(OpCode::C_CAST, e.line, e.col,
                         static_cast<int>(CTypeKind::Float),
                         static_cast<int>(CTypeKind::Float));
                  }
                }
              } else {
                // BITWISE_NOT
                emitCastKind(e.operand->ctype, expr.ctype, e.line, e.col);
                if (cIsInteger(expr.ctype.kind)) {
                  emit(OpCode::C_INOT, e.line, e.col,
                       static_cast<int>(expr.ctype.kind));
                } else {
                  emit(OpCode::BITWISE_NOT, e.line, e.col);
                }
              }
            },
            [this](const BinaryExpr& e) { compileCBinaryC(e); },
            [this](const AssignExpr& e) { compileCAssign(e); },
            [this, &expr](const ConditionalExpr& e) {
              compileConditionC(*e.condition, e.line, e.col);
              const int jumpElse =
                  emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
              compileExpr(*e.thenBranch);
              emitCastKind(e.thenBranch->ctype, expr.ctype, e.line, e.col);
              const int jumpEnd = emit(OpCode::JUMP, e.line, e.col, -1);
              patch(jumpElse, codeSize());
              compileExpr(*e.elseBranch);
              emitCastKind(e.elseBranch->ctype, expr.ctype, e.line, e.col);
              patch(jumpEnd, codeSize());
            },
            [this](const CallExpr& e) {
              for (std::size_t i = 0; i < e.arguments.size(); ++i) {
                compileExpr(*e.arguments[i]);
                if (e.functionIndex >= 0 &&
                    static_cast<std::size_t>(e.functionIndex) <
                        program_.functions.size()) {
                  const auto& params =
                      program_.functions[static_cast<std::size_t>(
                          e.functionIndex)].paramTypes;
                  if (i < params.size()) {
                    emitCastKind(e.arguments[i]->ctype, params[i], e.line,
                                 e.col);
                  }
                }
              }
              emit(OpCode::CALL, e.line, e.col, e.functionIndex,
                   static_cast<int>(e.arguments.size()));
            },
            [this](const GroupingExpr& e) { compileExpr(*e.expr); },
            [this](const CastExpr& e) {
              compileExpr(*e.operand);
              emitCastKind(e.operand->ctype, e.target, e.line, e.col);
            },
            [this, &expr](const IndexExpr& e) {
              compileAddress(expr);
              if (expr.ctype.kind != CTypeKind::Array &&
                  expr.ctype.kind != CTypeKind::Struct &&
                  expr.ctype.kind != CTypeKind::Unknown) {
                emit(OpCode::C_LOAD, e.line, e.col,
                     static_cast<int>(expr.ctype.kind));
              }
            },
            [this, &expr](const MemberExpr& e) {
              compileAddress(expr);
              if (expr.ctype.kind != CTypeKind::Array &&
                  expr.ctype.kind != CTypeKind::Struct &&
                  expr.ctype.kind != CTypeKind::Unknown) {
                emit(OpCode::C_LOAD, e.line, e.col,
                     static_cast<int>(expr.ctype.kind));
              }
            },
            [this, &expr](const IncDecExpr& e) {
              compileAddress(*e.target);
              CType t = expr.ctype;
              int elemSize = 0;
              if (t.kind == CTypeKind::Pointer && t.pointee) {
                elemSize = cSizeOf(*t.pointee);
              }
              const int packed = (elemSize << 2) |
                                 (e.isIncrement ? 1 : 0) |
                                 (e.isPrefix ? 2 : 0);
              emit(OpCode::C_INCDEC, e.line, e.col,
                   static_cast<int>(t.kind), packed);
            },
            [this](const SizeofExpr& e) {
              const int size = cSizeOf(e.operandType);
              const int idx = chunk().addConstant(makeNumber(size));
              emit(OpCode::CONSTANT, e.line, e.col, idx);
              emitCastKind(makeCType(CTypeKind::Double),
                           makeCType(CTypeKind::ULongLong), e.line, e.col);
            },
            [this](const InitListExpr& e) { emit(OpCode::NIL, e.line, e.col); },
            [this](const auto& e) {
              using Node = std::decay_t<decltype(e)>;
              if constexpr (IsTypedLiteralExpr<Node>::value) {
                const int idx =
                    chunk().addConstant(makeNumber(static_cast<double>(e.value)));
                emit(OpCode::CONSTANT, e.line, e.col, idx);
                emitCastKind(makeCType(CTypeKind::Double),
                             makeCType(Node::literalKind), e.line, e.col);
              } else {
                emit(OpCode::NIL, e.line, e.col);
              }
            },
        },
        expr.node);
  }

  void emitTruthyC(const Expr& expr, int line, int col) {
    emit(OpCode::C_TRUTHY, line, col,
         static_cast<int>(decay(expr.ctype).kind));
  }

  void emitCBinaryOp(BinaryOp op, CTypeKind common, int line, int col) {
    if (cIsInteger(common)) {
      switch (op) {
        case BinaryOp::ADD:
          emit(OpCode::C_IADD, line, col, static_cast<int>(common));
          return;
        case BinaryOp::SUBTRACT:
          emit(OpCode::C_ISUB, line, col, static_cast<int>(common));
          return;
        case BinaryOp::MULTIPLY:
          emit(OpCode::C_IMUL, line, col, static_cast<int>(common));
          return;
        case BinaryOp::DIVIDE:
          emit(OpCode::C_IDIV, line, col, static_cast<int>(common));
          return;
        case BinaryOp::MODULO:
          emit(OpCode::C_IMOD, line, col, static_cast<int>(common));
          return;
        case BinaryOp::BITWISE_AND:
          emit(OpCode::C_IAND, line, col, static_cast<int>(common));
          return;
        case BinaryOp::BITWISE_OR:
          emit(OpCode::C_IOR, line, col, static_cast<int>(common));
          return;
        case BinaryOp::BITWISE_XOR:
          emit(OpCode::C_IXOR, line, col, static_cast<int>(common));
          return;
        default:
          break;
      }
      int cmp = -1;
      switch (op) {
        case BinaryOp::EQUAL: cmp = 0; break;
        case BinaryOp::NOT_EQUAL: cmp = 1; break;
        case BinaryOp::LESS: cmp = 2; break;
        case BinaryOp::LESS_EQUAL: cmp = 3; break;
        case BinaryOp::GREATER: cmp = 4; break;
        case BinaryOp::GREATER_EQUAL: cmp = 5; break;
        default: break;
      }
      if (cmp >= 0) {
        emit(OpCode::C_ICMP, line, col, cmp, static_cast<int>(common));
      }
      return;
    }

    bool arithmetic = false;
    switch (op) {
      case BinaryOp::ADD:
        emit(OpCode::ADD, line, col);
        arithmetic = true;
        break;
      case BinaryOp::SUBTRACT:
        emit(OpCode::SUBTRACT, line, col);
        arithmetic = true;
        break;
      case BinaryOp::MULTIPLY:
        emit(OpCode::MULTIPLY, line, col);
        arithmetic = true;
        break;
      case BinaryOp::DIVIDE:
        emit(OpCode::DIVIDE, line, col);
        arithmetic = true;
        break;
      case BinaryOp::MODULO:
        emit(OpCode::MODULO, line, col);
        arithmetic = true;
        break;
      case BinaryOp::EQUAL:
        emit(OpCode::EQUAL, line, col);
        break;
      case BinaryOp::NOT_EQUAL:
        emit(OpCode::EQUAL, line, col);
        emit(OpCode::NOT, line, col);
        break;
      case BinaryOp::GREATER:
        emit(OpCode::GREATER, line, col);
        break;
      case BinaryOp::GREATER_EQUAL:
        emit(OpCode::GREATER_EQUAL, line, col);
        break;
      case BinaryOp::LESS:
        emit(OpCode::LESS, line, col);
        break;
      case BinaryOp::LESS_EQUAL:
        emit(OpCode::LESS_EQUAL, line, col);
        break;
      default:
        break;
    }
    if (arithmetic && common == CTypeKind::Float) {
      emit(OpCode::C_CAST, line, col, static_cast<int>(CTypeKind::Float),
           static_cast<int>(CTypeKind::Float));
    }
  }

  void compileCBinaryC(const BinaryExpr& e) {
    if (e.op == BinaryOp::AND) {
      compileExpr(*e.left);
      emitTruthyC(*e.left, e.line, e.col);
      const int jumpFalse1 = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
      compileExpr(*e.right);
      emitTruthyC(*e.right, e.line, e.col);
      const int jumpFalse2 = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
      emit(OpCode::TRUE, e.line, e.col);
      const int jumpEnd = emit(OpCode::JUMP, e.line, e.col, -1);
      const int falseTarget = codeSize();
      patch(jumpFalse1, falseTarget);
      patch(jumpFalse2, falseTarget);
      emit(OpCode::FALSE, e.line, e.col);
      patch(jumpEnd, codeSize());
      return;
    }
    if (e.op == BinaryOp::OR) {
      compileExpr(*e.left);
      emitTruthyC(*e.left, e.line, e.col);
      const int jumpCheckB = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
      emit(OpCode::TRUE, e.line, e.col);
      const int jumpEnd1 = emit(OpCode::JUMP, e.line, e.col, -1);
      patch(jumpCheckB, codeSize());
      compileExpr(*e.right);
      emitTruthyC(*e.right, e.line, e.col);
      const int jumpFalse = emit(OpCode::JUMP_IF_FALSE, e.line, e.col, -1);
      emit(OpCode::TRUE, e.line, e.col);
      const int jumpEnd2 = emit(OpCode::JUMP, e.line, e.col, -1);
      patch(jumpFalse, codeSize());
      emit(OpCode::FALSE, e.line, e.col);
      const int endTarget = codeSize();
      patch(jumpEnd1, endTarget);
      patch(jumpEnd2, endTarget);
      return;
    }

    const CType lRaw = e.left->ctype;
    const CType rRaw = e.right->ctype;
    const CType l = decay(lRaw);
    const CType r = decay(rRaw);

    if (e.op == BinaryOp::ADD) {
      if (isPointer(l) && cIsInteger(r.kind)) {
        compileExpr(*e.left);
        compileExpr(*e.right);
        int sz = l.pointee ? cSizeOf(*l.pointee) : 1;
        if (sz <= 0) sz = 1;
        emit(OpCode::C_PADD, e.line, e.col, sz);
        return;
      }
      if (cIsInteger(l.kind) && isPointer(r)) {
        compileExpr(*e.right);
        compileExpr(*e.left);
        int sz = r.pointee ? cSizeOf(*r.pointee) : 1;
        if (sz <= 0) sz = 1;
        emit(OpCode::C_PADD, e.line, e.col, sz);
        return;
      }
    }
    if (e.op == BinaryOp::SUBTRACT) {
      if (isPointer(l) && cIsInteger(r.kind)) {
        compileExpr(*e.left);
        compileExpr(*e.right);
        int sz = l.pointee ? cSizeOf(*l.pointee) : 1;
        if (sz <= 0) sz = 1;
        emit(OpCode::C_PSUB, e.line, e.col, sz);
        return;
      }
      if (isPointer(l) && isPointer(r)) {
        compileExpr(*e.left);
        compileExpr(*e.right);
        int sz = l.pointee ? cSizeOf(*l.pointee) : 1;
        if (sz <= 0) sz = 1;
        emit(OpCode::C_PDIFF, e.line, e.col, sz);
        return;
      }
    }

    if (isPointer(l) || isPointer(r)) {
      // 指针比较（含与空指针常量比较）
      compileExpr(*e.left);
      compileExpr(*e.right);
      switch (e.op) {
        case BinaryOp::EQUAL:
          emit(OpCode::EQUAL, e.line, e.col);
          break;
        case BinaryOp::NOT_EQUAL:
          emit(OpCode::EQUAL, e.line, e.col);
          emit(OpCode::NOT, e.line, e.col);
          break;
        case BinaryOp::GREATER:
          emit(OpCode::GREATER, e.line, e.col);
          break;
        case BinaryOp::GREATER_EQUAL:
          emit(OpCode::GREATER_EQUAL, e.line, e.col);
          break;
        case BinaryOp::LESS:
          emit(OpCode::LESS, e.line, e.col);
          break;
        case BinaryOp::LESS_EQUAL:
          emit(OpCode::LESS_EQUAL, e.line, e.col);
          break;
        default:
          emit(OpCode::EQUAL, e.line, e.col);
          break;
      }
      return;
    }

    if (e.op == BinaryOp::SHIFT_LEFT || e.op == BinaryOp::SHIFT_RIGHT) {
      const CTypeKind lt = cPromote(l.kind);
      const CTypeKind rt = cPromote(r.kind);
      compileExpr(*e.left);
      emitCastKind(lRaw, makeCType(lt), e.line, e.col);
      compileExpr(*e.right);
      emitCastKind(rRaw, makeCType(rt), e.line, e.col);
      emit(e.op == BinaryOp::SHIFT_LEFT ? OpCode::C_ISHL : OpCode::C_ISHR,
           e.line, e.col, static_cast<int>(lt));
      return;
    }

    const CTypeKind common = cUsualArithmetic(l.kind, r.kind);
    if (common == CTypeKind::Unknown) {
      compileExpr(*e.left);
      compileExpr(*e.right);
      emit(OpCode::ADD, e.line, e.col);
      return;
    }
    compileExpr(*e.left);
    emitCastKind(lRaw, makeCType(common), e.line, e.col);
    compileExpr(*e.right);
    emitCastKind(rRaw, makeCType(common), e.line, e.col);
    emitCBinaryOp(e.op, common, e.line, e.col);
  }

  void compileCAssign(const AssignExpr& e) {
    const CType targetType = e.target->ctype;
    if (targetType.kind == CTypeKind::Struct) {
      compileAddress(*e.target);
      compileAddress(*e.value);
      emit(OpCode::C_COPY, e.line, e.col, cSizeOf(targetType));
      return;
    }
    if (e.isCompound) {
      compileAddress(*e.target);
      emit(OpCode::DUP, e.line, e.col);
      emit(OpCode::C_LOAD, e.line, e.col,
           static_cast<int>(targetType.kind));
      if (targetType.kind == CTypeKind::Pointer) {
        compileExpr(*e.value);
        int sz = targetType.pointee ? cSizeOf(*targetType.pointee) : 1;
        if (sz <= 0) sz = 1;
        emit(e.compoundOp == BinaryOp::SUBTRACT ? OpCode::C_PSUB
                                                : OpCode::C_PADD,
             e.line, e.col, sz);
      } else if (e.compoundOp == BinaryOp::SHIFT_LEFT ||
                 e.compoundOp == BinaryOp::SHIFT_RIGHT) {
        const CType valueType = decay(e.value->ctype);
        const CTypeKind lt = cPromote(targetType.kind);
        const CTypeKind rt = cPromote(valueType.kind);
        emitCastKind(targetType, makeCType(lt), e.line, e.col);
        compileExpr(*e.value);
        emitCastKind(e.value->ctype, makeCType(rt), e.line, e.col);
        emit(e.compoundOp == BinaryOp::SHIFT_LEFT ? OpCode::C_ISHL
                                                  : OpCode::C_ISHR,
             e.line, e.col, static_cast<int>(lt));
        emitCastKind(makeCType(lt), targetType, e.line, e.col);
      } else {
        const CType valueType = decay(e.value->ctype);
        CTypeKind common = cUsualArithmetic(targetType.kind, valueType.kind);
        if (common == CTypeKind::Unknown) common = targetType.kind;
        emitCastKind(targetType, makeCType(common), e.line, e.col);
        compileExpr(*e.value);
        emitCastKind(e.value->ctype, makeCType(common), e.line, e.col);
        emitCBinaryOp(e.compoundOp, common, e.line, e.col);
        emitCastKind(makeCType(common), targetType, e.line, e.col);
      }
      emit(OpCode::C_STORE, e.line, e.col,
           static_cast<int>(targetType.kind));
      return;
    }
    compileAddress(*e.target);
    compileExpr(*e.value);
    emitCastKind(e.value->ctype, targetType, e.line, e.col);
    emit(OpCode::C_STORE, e.line, e.col, static_cast<int>(targetType.kind));
  }

  // ---------- 纯迷你语言二元运算 ----------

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
  const FunctionDecl* currentFunction_ = nullptr;
  std::unordered_map<int, int> localOffsets_;
  std::unordered_map<int, int> globalOffsets_;
  int globalSize_ = 0;
};

}  // namespace

Module compile(const Program& program) {
  Compiler compiler(program);
  return compiler.compile();
}

}  // namespace mini
