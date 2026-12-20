#include "mini/c_typecheck.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mini/c_type.h"

namespace mini {

namespace {

std::string typeDisplay(const CType& t) {
  switch (t.kind) {
    case CTypeKind::Pointer:
      return (t.pointee ? typeDisplay(*t.pointee) : std::string("void")) + "*";
    case CTypeKind::Array:
      return (t.element ? typeDisplay(*t.element) : std::string("?")) + "[" +
             std::to_string(t.arrayLen) + "]";
    case CTypeKind::Struct:
      return "struct " + (t.record ? t.record->tag : std::string("?"));
    case CTypeKind::Enum:
      return "enum";
    default:
      return cTypeName(t.kind);
  }
}

bool isArithmetic(const CType& t) { return cIsArithmetic(t.kind); }
bool isInteger(const CType& t) { return cIsInteger(t.kind); }
bool isPointer(const CType& t) { return t.kind == CTypeKind::Pointer; }
bool isStruct(const CType& t) { return t.kind == CTypeKind::Struct; }
bool isScalar(const CType& t) { return cIsScalar(t.kind); }
bool isArray(const CType& t) { return t.kind == CTypeKind::Array; }

bool isLValue(const Expr& e) {
  if (std::holds_alternative<VariableExpr>(e.node)) return true;
  if (std::holds_alternative<IndexExpr>(e.node)) return true;
  if (const auto* m = std::get_if<MemberExpr>(&e.node)) {
    if (m->arrow) return true;
    return m->object && isLValue(*m->object);
  }
  if (const auto* u = std::get_if<UnaryExpr>(&e.node)) {
    return u->op == UnaryOp::DEREF;
  }
  if (const auto* g = std::get_if<GroupingExpr>(&e.node)) {
    return g->expr && isLValue(*g->expr);
  }
  return false;
}

struct IntConstInfo {
  bool ok = false;
  bool isUnsigned = false;
  int64_t s = 0;
  uint64_t u = 0;
};

IntConstInfo getIntConst(const Expr& e);

IntConstInfo getIntConst(const Expr& e) {
  IntConstInfo r;
  std::visit(
      Overloaded{
          [&r](const IntLiteralExpr& l) {
            r.ok = true;
            r.s = l.value;
          },
          [&r](const UIntLiteralExpr& l) {
            r.ok = true;
            r.isUnsigned = true;
            r.u = l.value;
          },
          [&r](const LongLiteralExpr& l) {
            r.ok = true;
            r.s = l.value;
          },
          [&r](const ULongLiteralExpr& l) {
            r.ok = true;
            r.isUnsigned = true;
            r.u = l.value;
          },
          [&r](const LongLongLiteralExpr& l) {
            r.ok = true;
            r.s = l.value;
          },
          [&r](const ULongLongLiteralExpr& l) {
            r.ok = true;
            r.isUnsigned = true;
            r.u = l.value;
          },
          [&r](const BoolExpr& b) {
            r.ok = true;
            r.s = b.value ? 1 : 0;
          },
          [&r](const NumberExpr& n) {
            r.ok = true;
            r.s = static_cast<int64_t>(n.value);
          },
          [&r](const GroupingExpr& g) {
            if (g.expr) r = getIntConst(*g.expr);
          },
          [&r](const CastExpr& c) {
            if (c.operand && c.target.kind != CTypeKind::Pointer) {
              r = getIntConst(*c.operand);
            }
          },
          [&r](const UnaryExpr& u) {
            if (u.op != UnaryOp::NEGATE || !u.operand) return;
            const IntConstInfo v = getIntConst(*u.operand);
            if (!v.ok || v.isUnsigned || v.s == INT64_MIN) return;
            r.ok = true;
            r.s = -v.s;
          },
          [](const auto&) {},
      },
      e.node);
  return r;
}

bool isNullConstant(const Expr& e) {
  if (const auto* b = std::get_if<BoolExpr>(&e.node)) {
    return !b->value;
  }
  const IntConstInfo c = getIntConst(e);
  if (c.ok) return c.isUnsigned ? c.u == 0 : c.s == 0;
  if (const auto* g = std::get_if<GroupingExpr>(&e.node)) {
    return g->expr && isNullConstant(*g->expr);
  }
  if (const auto* cst = std::get_if<CastExpr>(&e.node)) {
    if (cst->operand && cst->target.kind != CTypeKind::Pointer) {
      return isNullConstant(*cst->operand);
    }
  }
  return false;
}

bool literalFitsTarget(const Expr& value, const CType& to) {
  if (!cIsInteger(to.kind)) return false;
  const IntConstInfo c = getIntConst(value);
  if (!c.ok) return false;
  if (to.kind == CTypeKind::Bool) {
    return c.isUnsigned ? c.u <= 1 : (c.s == 0 || c.s == 1);
  }
  const int bits = cTypeBits(to.kind);
  const uint64_t kU64Max = ~static_cast<uint64_t>(0);
  if (cIsUnsigned(to.kind)) {
    const uint64_t max = bits >= 64 ? kU64Max : ((uint64_t(1) << bits) - 1);
    if (c.isUnsigned) return c.u <= max;
    return c.s >= 0 && static_cast<uint64_t>(c.s) <= max;
  }
  int64_t minV = 0;
  int64_t maxV = 0;
  if (bits >= 64) {
    minV = INT64_MIN;
    maxV = INT64_MAX;
  } else {
    minV = -(static_cast<int64_t>(1) << (bits - 1));
    maxV = (static_cast<int64_t>(1) << (bits - 1)) - 1;
  }
  if (c.isUnsigned) return c.u <= static_cast<uint64_t>(maxV);
  return c.s >= minV && c.s <= maxV;
}

bool floatLiteralExactlyRepresentable(const Expr& value, const CType& to) {
  if (to.kind != CTypeKind::Float) return false;
  if (std::holds_alternative<FloatLiteralExpr>(value.node)) return true;
  double d = 0.0;
  if (const auto* n = std::get_if<DoubleLiteralExpr>(&value.node)) {
    d = n->value;
  } else if (const auto* n2 = std::get_if<LongDoubleLiteralExpr>(&value.node)) {
    d = static_cast<double>(n2->value);
  } else if (const IntConstInfo c = getIntConst(value); c.ok) {
    if (c.isUnsigned) {
      if (c.u > static_cast<uint64_t>(INT64_MAX)) return false;
      d = static_cast<double>(c.u);
    } else {
      d = static_cast<double>(c.s);
    }
  } else {
    return false;
  }
  const float f = static_cast<float>(d);
  return static_cast<double>(f) == d;
}

// 目标类型是否能无损容纳源类型的全部取值
bool canRepresentAll(const CType& from, const CType& to) {
  if (from.kind == CTypeKind::Unknown || to.kind == CTypeKind::Unknown) {
    return true;
  }
  if (from.kind == to.kind) return true;
  const bool fi = cIsInteger(from.kind);
  const bool ti = cIsInteger(to.kind);
  const bool ff = cIsFloat(from.kind);
  const bool tf = cIsFloat(to.kind);
  if (fi && ti) {
    if (from.kind == CTypeKind::Bool) return true;
    if (to.kind == CTypeKind::Bool) return false;
    const int fb = cTypeBits(from.kind);
    const int tb = cTypeBits(to.kind);
    const bool fu = cIsUnsigned(from.kind);
    const bool tu = cIsUnsigned(to.kind);
    if (fu == tu) return tb >= fb;
    return tb > fb;
  }
  if (ff && tf) {
    return cTypeBits(to.kind) >= cTypeBits(from.kind);
  }
  if (ff && ti) return false;  // 浮点转整数会截断小数
  if (fi && tf) {
    const int mantissaBits = (to.kind == CTypeKind::Float) ? 24 : 53;
    const int fb = (from.kind == CTypeKind::Bool) ? 1 : cTypeBits(from.kind);
    return fb <= mantissaBits;
  }
  return true;
}

class CTypeChecker {
 public:
  CTypeChecker(Program& program, DiagnosticSink& diags)
      : program_(program), diags_(diags) {}

  void check() {
    for (auto& fn : program_.functions) {
      functions_[fn.name] = &fn;
      if (fn.returnType.kind == CTypeKind::Unknown) {
        fn.returnType.kind = CTypeKind::Int;
      }
      if (fn.paramTypes.size() != fn.params.size()) {
        fn.paramTypes.resize(fn.params.size());
      }
      for (auto& pt : fn.paramTypes) {
        if (pt.kind == CTypeKind::Unknown) pt.kind = CTypeKind::Int;
      }
      if (fn.returnType.kind == CTypeKind::Struct) {
        error(fn.line, fn.col, "暂不支持返回结构体类型（请返回结构体指针）");
      } else if (fn.returnType.kind == CTypeKind::Array) {
        error(fn.line, fn.col, "函数不能返回数组类型");
      }
      for (std::size_t i = 0; i < fn.paramTypes.size(); ++i) {
        if (fn.paramTypes[i].kind == CTypeKind::Struct) {
          error(fn.line, fn.col,
                "暂不支持按值传递结构体参数（请使用结构体指针）");
        } else if (fn.paramTypes[i].kind == CTypeKind::Array) {
          error(fn.line, fn.col, "数组形参需要退化为指针");
        }
      }
    }

    scopes_.emplace_back();  // 全局作用域
    for (auto& stmt : program_.statements) {
      if (auto* let = std::get_if<LetStmt>(&stmt->node)) {
        CType dt = let->declType;
        if (dt.kind == CTypeKind::Unknown) dt = makeCType(CTypeKind::Int);
        inferArrayLength(dt, let->initializer.get());
        let->declType = dt;
        scopes_.back()[let->name] = dt;
      }
    }

    for (auto& fn : program_.functions) {
      checkFunction(fn);
    }

    for (auto& stmt : program_.statements) {
      if (auto* let = std::get_if<LetStmt>(&stmt->node)) {
        if (let->initializer) {
          CType dt = let->declType;
          checkInitializer(dt, *let->initializer, let->line, let->col,
                           "全局变量初始化");
          let->declType = dt;
        }
      } else {
        checkStmt(*stmt);
      }
    }
    scopes_.pop_back();
  }

 private:
  Program& program_;
  DiagnosticSink& diags_;
  std::unordered_map<std::string, FunctionDecl*> functions_;
  std::vector<std::unordered_map<std::string, CType>> scopes_;
  CType currentReturn_ = makeCType(CTypeKind::Void);

  void error(int line, int col, const std::string& msg) {
    diags_.error(line, col, msg);
  }

  void warning(int line, int col, const std::string& msg) {
    diags_.warning(line, col, msg);
  }

  CType lookup(const std::string& name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
      auto found = it->find(name);
      if (found != it->end()) return found->second;
    }
    return makeCType(CTypeKind::Unknown);
  }

  void inferArrayLength(CType& t, const Expr* init) {
    if (t.kind != CTypeKind::Array || t.arrayLen != 0 || !init) return;
    if (const auto* list = std::get_if<InitListExpr>(&init->node)) {
      t.arrayLen = static_cast<int>(list->elements.size());
    } else if (const auto* str = std::get_if<StringExpr>(&init->node)) {
      if (t.element && cIsCharType(*t.element)) {
        t.arrayLen = static_cast<int>(str->value.size()) + 1;
      }
    }
    if (t.arrayLen == 0) t.arrayLen = 1;
  }

  void checkConvertible(Expr& value, const CType& fromRaw, const CType& to,
                        int line, int col, const char* where) {
    const CType from = cDecayType(fromRaw);
    if (from.kind == CTypeKind::Unknown || to.kind == CTypeKind::Unknown) {
      return;
    }
    if (to.kind == CTypeKind::Void) {
      if (from.kind != CTypeKind::Void) {
        error(line, col, std::string(where) + "：void 不能接收值");
      }
      return;
    }
    if (from.kind == CTypeKind::Void) {
      error(line, col, std::string(where) + "：void 表达式不能提供值");
      return;
    }
    if (isArithmetic(from) && isArithmetic(to)) {
      if (!canRepresentAll(from, to)) {
        // 常量值在目标范围内（或浮点字面量可精确表示）时不产生误报
        if (isInteger(to) && literalFitsTarget(value, to)) return;
        if (to.kind == CTypeKind::Float &&
            floatLiteralExactlyRepresentable(value, to)) {
          return;
        }
        warning(line, col, std::string(where) + "：隐式窄化转换从 " +
                              typeDisplay(from) + " 到 " + typeDisplay(to) +
                              " 可能丢失数据");
      }
      return;
    }
    if (isPointer(from) && isPointer(to)) {
      if (cSameType(from, to) || cIsVoidPointer(from) || cIsVoidPointer(to)) {
        return;
      }
      error(line, col, std::string(where) + "：指针类型不兼容 " +
                            typeDisplay(from) + " -> " + typeDisplay(to));
      return;
    }
    if (isPointer(to) && isArithmetic(from)) {
      if (isNullConstant(value)) return;
      error(line, col, std::string(where) + "：不能将 " + typeDisplay(from) +
                            " 隐式转换为 " + typeDisplay(to) + "（请使用强制转换）");
      return;
    }
    if (isArithmetic(to) && isPointer(from)) {
      error(line, col, std::string(where) + "：不能将指针隐式转换为 " +
                            typeDisplay(to) + "（请使用强制转换）");
      return;
    }
    if (isStruct(from) && isStruct(to) && cSameType(from, to)) return;
    error(line, col, std::string(where) + "：无法从 " + typeDisplay(from) +
                          " 转换为 " + typeDisplay(to));
  }

  void checkCastConvertible(const CType& fromRaw, const CType& to, int line,
                            int col) {
    const CType from = cDecayType(fromRaw);
    if (from.kind == CTypeKind::Unknown || to.kind == CTypeKind::Unknown) {
      return;
    }
    if (to.kind == CTypeKind::Void) return;
    if (isScalar(from) && isScalar(to)) return;
    if (isStruct(from) && isStruct(to) && cSameType(from, to)) return;
    error(line, col, "无法从 " + typeDisplay(from) + " 强制转换到 " +
                          typeDisplay(to));
  }

  void checkInitializer(CType& target, Expr& init, int line, int col,
                        const char* where) {
    if (target.kind == CTypeKind::Array) {
      CType elem = target.element ? *target.element : makeCType(CTypeKind::Int);
      if (auto* list = std::get_if<InitListExpr>(&init.node)) {
        if (target.arrayLen == 0) {
          target.arrayLen = static_cast<int>(list->elements.size());
        }
        if (static_cast<int>(list->elements.size()) > target.arrayLen) {
          error(line, col, std::string(where) + "：数组初始化元素过多");
        }
        const std::size_t n = std::min<std::size_t>(
            list->elements.size(), static_cast<std::size_t>(target.arrayLen));
        for (std::size_t i = 0; i < n; ++i) {
          CType et = elem;
          checkInitializer(et, *list->elements[i], line, col, where);
        }
        init.ctype = target;
        return;
      }
      if (auto* str = std::get_if<StringExpr>(&init.node)) {
        if (!cIsCharType(elem)) {
          error(line, col,
                std::string(where) + "：只有字符数组可以使用字符串初始化");
          return;
        }
        const int need = static_cast<int>(str->value.size()) + 1;
        if (target.arrayLen == 0) target.arrayLen = need;
        if (static_cast<int>(str->value.size()) > target.arrayLen) {
          error(line, col, std::string(where) + "：字符串初始化超出数组长度");
        }
        init.ctype = makePointerType(makeCType(CTypeKind::Char));
        return;
      }
      error(line, col,
            std::string(where) + "：数组需要使用 { ... } 初始化列表初始化");
      return;
    }
    if (target.kind == CTypeKind::Struct) {
      if (auto* list = std::get_if<InitListExpr>(&init.node)) {
        if (!target.record || !target.record->complete) {
          error(line, col, std::string(where) + "：不完整结构体类型");
          return;
        }
        const auto& fields = target.record->fields;
        if (list->elements.size() > fields.size()) {
          error(line, col, std::string(where) + "：结构体初始化成员过多");
        }
        const std::size_t n =
            std::min(list->elements.size(), fields.size());
        for (std::size_t i = 0; i < n; ++i) {
          CType ft = fields[i].type;
          checkInitializer(ft, *list->elements[i], line, col, where);
        }
        init.ctype = target;
        return;
      }
      CType fromRaw = checkExpr(init);
      CType from = cDecayType(fromRaw);
      if (!(isStruct(from) && cSameType(from, target))) {
        error(line, col, std::string(where) + "：结构体初始化需要同类型结构体");
      }
      (void)line;
      (void)col;
      return;
    }
    if (std::holds_alternative<InitListExpr>(init.node)) {
      error(line, col, std::string(where) + "：标量类型不能使用初始化列表");
      return;
    }
    CType from = checkExpr(init);
    checkConvertible(init, from, target, line, col, where);
  }

  void checkFunction(FunctionDecl& fn) {
    currentReturn_ = fn.returnType;
    scopes_.emplace_back();
    for (std::size_t i = 0; i < fn.params.size(); ++i) {
      scopes_.back()[fn.params[i]] = fn.paramTypes[i];
    }
    for (auto& stmt : fn.body) checkStmt(*stmt);
    scopes_.pop_back();
    currentReturn_ = makeCType(CTypeKind::Void);
  }

  void checkStmt(Stmt& stmt) {
    if (auto* let = std::get_if<LetStmt>(&stmt.node)) {
      CType dt = let->declType;
      if (dt.kind == CTypeKind::Unknown) dt = makeCType(CTypeKind::Int);
      inferArrayLength(dt, let->initializer.get());
      if (let->initializer) {
        checkInitializer(dt, *let->initializer, let->line, let->col,
                         "变量初始化");
      } else {
        if (dt.kind == CTypeKind::Array && dt.arrayLen == 0) {
          error(let->line, let->col, "数组声明需要长度或初始化列表");
        }
        if (dt.kind == CTypeKind::Struct && dt.record && !dt.record->complete) {
          error(let->line, let->col, "不完整结构体类型不能定义变量");
        }
      }
      let->declType = dt;
      auto& scope = scopes_.empty() ? scopes_.emplace_back() : scopes_.back();
      scope[let->name] = dt;
      return;
    }
    if (auto* print = std::get_if<PrintStmt>(&stmt.node)) {
      checkExpr(*print->value);
      return;
    }
    if (auto* pf = std::get_if<PrintfStmt>(&stmt.node)) {
      CType fmtRaw = checkExpr(*pf->format);
      CType fmt = cDecayType(fmtRaw);
      if (fmt.kind != CTypeKind::Unknown && !cIsCharPointer(fmt)) {
        error(pf->line, pf->col, "printf 第一个参数必须是 char* 字符串");
      }
      for (auto& arg : pf->arguments) {
        CType atRaw = checkExpr(*arg);
        CType at = cDecayType(atRaw);
        if (at.kind == CTypeKind::Struct || at.kind == CTypeKind::Void) {
          error(pf->line, pf->col, "printf 参数必须是标量或指针类型");
        }
      }
      return;
    }
    if (auto* expr = std::get_if<ExprStmt>(&stmt.node)) {
      checkExpr(*expr->expr);
      return;
    }
    if (auto* block = std::get_if<BlockStmt>(&stmt.node)) {
      scopes_.emplace_back();
      for (auto& inner : block->statements) checkStmt(*inner);
      scopes_.pop_back();
      return;
    }
    if (auto* ifs = std::get_if<IfStmt>(&stmt.node)) {
      CType condRaw = checkExpr(*ifs->condition);
      CType cond = cDecayType(condRaw);
      if (cond.kind != CTypeKind::Unknown && !isScalar(cond)) {
        error(ifs->line, ifs->col, "if 条件必须是标量类型");
      }
      checkStmt(*ifs->thenBranch);
      if (ifs->elseBranch) checkStmt(*ifs->elseBranch);
      return;
    }
    if (auto* wh = std::get_if<WhileStmt>(&stmt.node)) {
      CType condRaw = checkExpr(*wh->condition);
      CType cond = cDecayType(condRaw);
      if (cond.kind != CTypeKind::Unknown && !isScalar(cond)) {
        error(wh->line, wh->col, "while 条件必须是标量类型");
      }
      checkStmt(*wh->body);
      return;
    }
    if (auto* ret = std::get_if<ReturnStmt>(&stmt.node)) {
      CType valRaw = checkExpr(*ret->value);
      CType val = cDecayType(valRaw);
      if (currentReturn_.kind == CTypeKind::Void) {
        if (val.kind != CTypeKind::Void) {
          error(ret->line, ret->col, "void 函数不能返回值");
        }
        return;
      }
      if (val.kind == CTypeKind::Void) {
        error(ret->line, ret->col, "非 void 函数必须返回一个值");
        return;
      }
      checkConvertible(*ret->value, valRaw, currentReturn_, ret->line, ret->col,
                       "return");
      return;
    }
  }

  CType checkExpr(Expr& expr) {
    CType t = checkExprNode(expr);
    expr.ctype = t;
    return t;
  }

  CType checkExprNode(Expr& expr) {
    CTypeKind literalKind = CTypeKind::Unknown;
    if (typedLiteralKind(expr.node, literalKind)) {
      return makeCType(literalKind);
    }
    if (auto* n = std::get_if<NumberExpr>(&expr.node)) {
      (void)n;
      return expr.ctype.kind == CTypeKind::Unknown
                 ? makeCType(CTypeKind::Int)
                 : expr.ctype;
    }
    if (std::holds_alternative<StringExpr>(expr.node)) {
      return makePointerType(makeCType(CTypeKind::Char));
    }
    if (std::holds_alternative<BoolExpr>(expr.node)) {
      return makeCType(CTypeKind::Bool);
    }
    if (std::holds_alternative<NilExpr>(expr.node)) {
      return makeCType(CTypeKind::Void);
    }
    if (auto* v = std::get_if<VariableExpr>(&expr.node)) {
      return lookup(v->name);
    }
    if (auto* u = std::get_if<UnaryExpr>(&expr.node)) {
      CType inner = checkExpr(*u->operand);
      CType innerDecay = cDecayType(inner);
      if (u->op == UnaryOp::ADDRESS_OF) {
        if (!isLValue(*u->operand)) {
          error(u->line, u->col, "& 需要左值操作数");
        }
        return makePointerType(inner);
      }
      if (u->op == UnaryOp::DEREF) {
        if (innerDecay.kind != CTypeKind::Unknown && !isPointer(innerDecay)) {
          error(u->line, u->col, "解引用需要指针类型");
          return makeCType(CTypeKind::Unknown);
        }
        if (!innerDecay.pointee) return makeCType(CTypeKind::Unknown);
        if (innerDecay.pointee->kind == CTypeKind::Void) {
          error(u->line, u->col, "不能解引用 void*");
        }
        return *innerDecay.pointee;
      }
      if (u->op == UnaryOp::NOT) {
        if (innerDecay.kind != CTypeKind::Unknown && !isScalar(innerDecay)) {
          error(u->line, u->col, "! 需要标量类型");
        }
        return makeCType(CTypeKind::Bool);
      }
      if (u->op == UnaryOp::NEGATE) {
        if (innerDecay.kind != CTypeKind::Unknown && !isArithmetic(innerDecay)) {
          error(u->line, u->col, "一元 - 需要算术类型");
          return innerDecay;
        }
        return makeCType(cPromote(innerDecay.kind));
      }
      // BITWISE_NOT
      if (innerDecay.kind != CTypeKind::Unknown && !isInteger(innerDecay)) {
        error(u->line, u->col, "~ 需要整数类型");
        return innerDecay;
      }
      return makeCType(cPromote(innerDecay.kind));
    }
    if (auto* b = std::get_if<BinaryExpr>(&expr.node)) {
      CType lRaw = checkExpr(*b->left);
      CType rRaw = checkExpr(*b->right);
      CType l = cDecayType(lRaw);
      CType r = cDecayType(rRaw);
      const bool lp = isPointer(l);
      const bool rp = isPointer(r);
      const bool la = isArithmetic(l);
      const bool ra = isArithmetic(r);
      auto incompatiblePtrs = [&]() {
        if (l.kind == CTypeKind::Unknown || r.kind == CTypeKind::Unknown) {
          return false;
        }
        return !(cSameType(l, r) || cIsVoidPointer(l) || cIsVoidPointer(r));
      };
      switch (b->op) {
        case BinaryOp::ADD:
          if (lp && isInteger(r)) return l;
          if (isInteger(l) && rp) return r;
          if (lp || rp) {
            error(b->line, b->col, "指针加法需要指针与整数，且指针不能相加");
            return makeCType(CTypeKind::Unknown);
          }
          if (!la || !ra) {
            error(b->line, b->col, "算术运算需要数值类型");
            return makeCType(CTypeKind::Unknown);
          }
          return makeCType(cUsualArithmetic(l.kind, r.kind));
        case BinaryOp::SUBTRACT:
          if (lp && isInteger(r)) return l;
          if (lp && rp) {
            if (incompatiblePtrs()) {
              error(b->line, b->col, "指针相减要求两指针类型兼容");
            }
            return makeCType(CTypeKind::LongLong);
          }
          if (lp || rp) {
            error(b->line, b->col, "指针减法需要 指针-整数 或 指针-指针");
            return makeCType(CTypeKind::Unknown);
          }
          if (!la || !ra) {
            error(b->line, b->col, "算术运算需要数值类型");
            return makeCType(CTypeKind::Unknown);
          }
          return makeCType(cUsualArithmetic(l.kind, r.kind));
        case BinaryOp::MULTIPLY:
        case BinaryOp::DIVIDE:
          if (!la || !ra) {
            error(b->line, b->col, "算术运算需要数值类型");
            return makeCType(CTypeKind::Unknown);
          }
          return makeCType(cUsualArithmetic(l.kind, r.kind));
        case BinaryOp::MODULO:
          if (!isInteger(l) || !isInteger(r)) {
            error(b->line, b->col, "% 需要整数类型");
          }
          return makeCType(cUsualArithmetic(l.kind, r.kind));
        case BinaryOp::BITWISE_AND:
        case BinaryOp::BITWISE_OR:
        case BinaryOp::BITWISE_XOR:
          if (!isInteger(l) || !isInteger(r)) {
            error(b->line, b->col, "位运算需要整数类型");
          }
          return makeCType(cUsualArithmetic(l.kind, r.kind));
        case BinaryOp::SHIFT_LEFT:
        case BinaryOp::SHIFT_RIGHT:
          if (!isInteger(l) || !isInteger(r)) {
            error(b->line, b->col, "移位运算需要整数类型");
          }
          return makeCType(cPromote(l.kind));
        case BinaryOp::EQUAL:
        case BinaryOp::NOT_EQUAL:
          if (la && ra) return makeCType(CTypeKind::Bool);
          if (lp && rp) {
            if (incompatiblePtrs()) {
              error(b->line, b->col, "指针比较要求两指针类型兼容");
            }
            return makeCType(CTypeKind::Bool);
          }
          if (lp && isInteger(r)) {
            if (!isNullConstant(*b->right)) {
              error(b->line, b->col, "指针只能与 0 或同类型指针比较");
            }
            return makeCType(CTypeKind::Bool);
          }
          if (rp && isInteger(l)) {
            if (!isNullConstant(*b->left)) {
              error(b->line, b->col, "指针只能与 0 或同类型指针比较");
            }
            return makeCType(CTypeKind::Bool);
          }
          error(b->line, b->col, "相等比较两边类型不兼容");
          return makeCType(CTypeKind::Bool);
        case BinaryOp::GREATER:
        case BinaryOp::GREATER_EQUAL:
        case BinaryOp::LESS:
        case BinaryOp::LESS_EQUAL:
          if (la && ra) return makeCType(CTypeKind::Bool);
          if (lp && rp) {
            if (incompatiblePtrs()) {
              error(b->line, b->col, "指针比较要求两指针类型兼容");
            }
            return makeCType(CTypeKind::Bool);
          }
          error(b->line, b->col, "关系比较需要数值或兼容指针类型");
          return makeCType(CTypeKind::Bool);
        case BinaryOp::AND:
        case BinaryOp::OR:
          if ((l.kind != CTypeKind::Unknown && !isScalar(l)) ||
              (r.kind != CTypeKind::Unknown && !isScalar(r))) {
            error(b->line, b->col, "逻辑运算需要标量类型");
          }
          return makeCType(CTypeKind::Bool);
      }
      return makeCType(CTypeKind::Unknown);
    }
    if (auto* a = std::get_if<AssignExpr>(&expr.node)) {
      if (!a->target) return makeCType(CTypeKind::Unknown);
      CType target = checkExpr(*a->target);
      if (!isLValue(*a->target)) {
        error(a->line, a->col, "赋值左侧必须是左值");
      }
      if (target.kind == CTypeKind::Array) {
        error(a->line, a->col, "数组不能赋值");
        checkExpr(*a->value);
        return makeCType(CTypeKind::Unknown);
      }
      CType valueRaw = checkExpr(*a->value);
      CType value = cDecayType(valueRaw);
      if (a->isCompound) {
        BinaryOp op = a->compoundOp;
        if (isPointer(target)) {
          if (isInteger(value) &&
              (op == BinaryOp::ADD || op == BinaryOp::SUBTRACT)) {
            return target;
          }
          error(a->line, a->col, "指针复合赋值只支持 += / -= 整数");
          return target;
        }
        if (!isArithmetic(target) || !isArithmetic(value)) {
          error(a->line, a->col, "复合赋值需要算术类型");
          return target;
        }
        if ((op == BinaryOp::MODULO || op == BinaryOp::BITWISE_AND ||
             op == BinaryOp::BITWISE_OR || op == BinaryOp::BITWISE_XOR ||
             op == BinaryOp::SHIFT_LEFT || op == BinaryOp::SHIFT_RIGHT) &&
            (!isInteger(target) || !isInteger(value))) {
          error(a->line, a->col, "该复合赋值运算符需要整数类型");
        }
        const CTypeKind commonKind =
            cUsualArithmetic(target.kind, value.kind);
        if (commonKind != CTypeKind::Unknown &&
            !canRepresentAll(makeCType(commonKind), target)) {
          bool safe = false;
          if (isInteger(target) && literalFitsTarget(*a->value, target)) {
            safe = true;
          }
          if (target.kind == CTypeKind::Float &&
              floatLiteralExactlyRepresentable(*a->value, target)) {
            safe = true;
          }
          if (!safe) {
            warning(a->line, a->col,
                    "复合赋值：从 " + typeDisplay(makeCType(commonKind)) +
                        " 到 " + typeDisplay(target) + " 可能丢失数据");
          }
        }
        return target;
      }
      if (isStruct(target)) {
        if (!(isStruct(value) && cSameType(target, value))) {
          error(a->line, a->col, "结构体赋值两边类型不一致");
        } else if (!isLValue(*a->value)) {
          error(a->line, a->col, "结构体赋值右侧需要同类型结构体左值");
        }
        return target;
      }
      checkConvertible(*a->value, valueRaw, target, a->line, a->col, "赋值");
      return target;
    }
    if (auto* c = std::get_if<ConditionalExpr>(&expr.node)) {
      CType condRaw = checkExpr(*c->condition);
      CType cond = cDecayType(condRaw);
      if (cond.kind != CTypeKind::Unknown && !isScalar(cond)) {
        error(c->line, c->col, "三目条件必须是标量类型");
      }
      CType tRaw = checkExpr(*c->thenBranch);
      CType eRaw = checkExpr(*c->elseBranch);
      CType t = cDecayType(tRaw);
      CType e = cDecayType(eRaw);
      if (isArithmetic(t) && isArithmetic(e)) {
        return makeCType(cUsualArithmetic(t.kind, e.kind));
      }
      if (isPointer(t) && isPointer(e)) {
        if (cSameType(t, e)) return t;
        if (cIsVoidPointer(t)) return e;
        if (cIsVoidPointer(e)) return t;
        error(c->line, c->col, "三目表达式指针类型不兼容");
        return t;
      }
      if (isPointer(t) && isArithmetic(e) && isNullConstant(*c->elseBranch)) {
        return t;
      }
      if (isPointer(e) && isArithmetic(t) && isNullConstant(*c->thenBranch)) {
        return e;
      }
      if (isStruct(t) && isStruct(e) && cSameType(t, e)) return t;
      if (t.kind == CTypeKind::Unknown) return e;
      if (e.kind == CTypeKind::Unknown) return t;
      error(c->line, c->col, "三目表达式分支类型不兼容");
      return makeCType(CTypeKind::Unknown);
    }
    if (auto* call = std::get_if<CallExpr>(&expr.node)) {
      auto it = functions_.find(call->name);
      if (it == functions_.end()) {
        error(call->line, call->col, "调用未定义的函数 '" + call->name + "'");
        return makeCType(CTypeKind::Unknown);
      }
      FunctionDecl& fn = *it->second;
      if (call->arguments.size() != fn.params.size()) {
        error(call->line, call->col, "函数 '" + call->name + "' 参数个数不匹配");
      }
      const std::size_t n =
          std::min(call->arguments.size(), fn.params.size());
      for (std::size_t i = 0; i < n; ++i) {
        CType atRaw = checkExpr(*call->arguments[i]);
        checkConvertible(*call->arguments[i], atRaw, fn.paramTypes[i].kind ==
                                                          CTypeKind::Unknown
                                                      ? makeCType(CTypeKind::Int)
                                                      : fn.paramTypes[i],
                        call->line, call->col, "函数参数");
      }
      for (std::size_t i = n; i < call->arguments.size(); ++i) {
        checkExpr(*call->arguments[i]);
      }
      return fn.returnType;
    }
    if (auto* g = std::get_if<GroupingExpr>(&expr.node)) {
      return g->expr ? checkExpr(*g->expr) : makeCType(CTypeKind::Unknown);
    }
    if (auto* cast = std::get_if<CastExpr>(&expr.node)) {
      CType fromRaw = checkExpr(*cast->operand);
      checkCastConvertible(fromRaw, cast->target, cast->line, cast->col);
      return cast->target;
    }
    if (auto* idx = std::get_if<IndexExpr>(&expr.node)) {
      CType baseRaw = checkExpr(*idx->base);
      CType base = cDecayType(baseRaw);
      CType indexRaw = checkExpr(*idx->index);
      CType indexT = cDecayType(indexRaw);
      if (indexT.kind != CTypeKind::Unknown && !isInteger(indexT)) {
        error(idx->line, idx->col, "数组下标必须是整数类型");
      }
      if (base.kind != CTypeKind::Unknown && !isPointer(base)) {
        error(idx->line, idx->col, "下标运算需要数组或指针类型");
        return makeCType(CTypeKind::Unknown);
      }
      if (!base.pointee) return makeCType(CTypeKind::Unknown);
      if (base.pointee->kind == CTypeKind::Void) {
        error(idx->line, idx->col, "不能对 void* 进行下标访问");
        return makeCType(CTypeKind::Unknown);
      }
      return *base.pointee;
    }
    if (auto* m = std::get_if<MemberExpr>(&expr.node)) {
      CType objRaw = checkExpr(*m->object);
      CType structType;
      if (m->arrow) {
        CType p = cDecayType(objRaw);
        if (p.kind != CTypeKind::Unknown &&
            !(isPointer(p) && p.pointee &&
              p.pointee->kind == CTypeKind::Struct)) {
          error(m->line, m->col, "-> 左侧必须是指向结构体的指针");
          return makeCType(CTypeKind::Unknown);
        }
        structType = p.pointee ? *p.pointee : makeCType(CTypeKind::Unknown);
      } else {
        if (objRaw.kind != CTypeKind::Unknown && !isStruct(objRaw)) {
          error(m->line, m->col, ". 左侧必须是结构体类型");
          return makeCType(CTypeKind::Unknown);
        }
        if (!isLValue(*m->object)) {
          error(m->line, m->col, ". 左侧必须是左值结构体");
        }
        structType = objRaw;
      }
      if (!structType.record || !structType.record->complete) {
        error(m->line, m->col, "访问了不完整结构体的成员");
        return makeCType(CTypeKind::Unknown);
      }
      for (const auto& f : structType.record->fields) {
        if (f.name == m->member) return f.type;
      }
      error(m->line, m->col,
            "结构体没有成员 '" + m->member + "'");
      return makeCType(CTypeKind::Unknown);
    }
    if (auto* d = std::get_if<IncDecExpr>(&expr.node)) {
      CType target = checkExpr(*d->target);
      if (!isLValue(*d->target)) {
        error(d->line, d->col, "++/-- 需要左值操作数");
      }
      if (target.kind != CTypeKind::Unknown &&
          !(isArithmetic(target) || isPointer(target))) {
        error(d->line, d->col, "++/-- 需要算术类型或指针类型");
      }
      return target;
    }
    if (auto* s = std::get_if<SizeofExpr>(&expr.node)) {
      if (s->operand) {
        CType t = checkExpr(*s->operand);
        if (t.kind == CTypeKind::Struct && t.record && !t.record->complete) {
          error(s->line, s->col, "sizeof 不能用于不完整结构体类型");
        }
        if (t.kind == CTypeKind::Void) {
          error(s->line, s->col, "sizeof 不能用于 void 类型");
        }
        s->operandType = t;
      }
      return makeCType(CTypeKind::ULongLong);
    }
    if (auto* l = std::get_if<InitListExpr>(&expr.node)) {
      (void)l;
      error(0, 0, "初始化列表只能用于变量初始化");
      return makeCType(CTypeKind::Unknown);
    }
    return makeCType(CTypeKind::Unknown);
  }
};

}  // namespace

void typecheckC(Program& program, DiagnosticSink& diags) {
  CTypeChecker checker(program, diags);
  checker.check();
}

}  // namespace mini
