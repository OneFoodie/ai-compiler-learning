#include "llvm_emitter.h"

#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mini {

namespace {

enum class IrType { None, Double, Bool };

const char* llvmType(IrType type) {
  switch (type) {
    case IrType::Double: return "double";
    case IrType::Bool: return "i1";
    default: return "";
  }
}

const char* zeroValue(IrType type) {
  return type == IrType::Bool ? "false" : "0.0";
}

class Emitter {
 public:
  Emitter(const Program& program, DiagnosticSink& diags)
      : program_(program), diags_(diags) {}

  std::string emit() {
    // P2-2 子集：函数参数与返回值统一为 double，且所有路径必须有 return
    for (const auto& fn : program_.functions) {
      if (!bodyGuaranteesReturn(fn.body)) {
        error(fn.line, fn.col,
              "P2-2 子集要求函数所有路径都有 return number（不支持隐式 nil）");
        return "";
      }
    }

    for (const auto& stmt : program_.statements) {
      if (failed_ || terminated_) break;
      emitStmt(*stmt);
    }
    if (failed_) return "";

    std::string functionDefs;
    for (const auto& fn : program_.functions) {
      const std::string def = emitFunction(fn);
      if (failed_) return "";
      functionDefs += "\n" + def;
    }

    std::ostringstream out;
    out << "; 由 mini-compiler 前端生成（P2-2 子集：double / bool + 函数，无字符串）\n";
    out << "target triple = \"x86_64-pc-windows-msvc\"\n";
    out << "@fmt_num = private unnamed_addr constant [4 x i8] c\"%g\\0A\\00\"\n";
    out << "@fmt_bool = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n";
    out << "@str_true = private unnamed_addr constant [5 x i8] c\"true\\00\"\n";
    out << "@str_false = private unnamed_addr constant [6 x i8] c\"false\\00\"\n";
    out << "declare i32 @printf(ptr, ...)\n\n";
    if (!globalsDecl_.empty()) {
      out << globalsDecl_ << "\n";
    }
    out << "define i32 @main() {\nentry:\n";
    out << entryAllocas_;
    out << body_;
    if (!terminated_) out << "  ret i32 0\n";
    out << "}\n";
    out << functionDefs;
    return out.str();
  }

 private:
  struct Value {
    std::string operand;
    IrType type = IrType::None;
  };

  void error(int line, int col, const std::string& message) {
    if (failed_) return;
    failed_ = true;
    diags_.error(line, col, message);
  }

  std::string newTemp() { return "%t" + std::to_string(tempCounter_++); }

  std::string newLabel(const char* prefix) {
    return std::string(prefix) + "." + std::to_string(labelCounter_++);
  }

  void line(const std::string& text) {
    if (terminated_) return;
    body_ += "  " + text + "\n";
  }

  // 发射分支并结束当前基本块（终止符）
  void emitBranch(const std::string& text) {
    if (terminated_) return;
    line(text);
    terminated_ = true;
  }

  void startBlock(const std::string& label) {
    body_ += label + ":\n";
    currentBlock_ = label;
    terminated_ = false;
  }

  static std::string formatDouble(double value) {
    std::ostringstream out;
    out << std::setprecision(17) << value;
    std::string text = out.str();
    if (text.find('.') == std::string::npos &&
        text.find('e') == std::string::npos &&
        text.find('E') == std::string::npos) {
      text += ".0";
    }
    return text;
  }

  static std::pair<int, int> location(const Expr& expr) {
    return std::visit(
        Overloaded{
            [](const NumberExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const StringExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const BoolExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const NilExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const VariableExpr& e) {
              return std::pair<int, int>{e.line, e.col};
            },
            [](const UnaryExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const BinaryExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const AssignExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const ConditionalExpr& e) {
              return std::pair<int, int>{e.line, e.col};
            },
            [](const CallExpr& e) { return std::pair<int, int>{e.line, e.col}; },
            [](const GroupingExpr& e) {
              return std::pair<int, int>{e.line, e.col};
            },
        },
        expr.node);
  }

  // ---------- return 分析（所有路径是否都 return） ----------

  bool bodyGuaranteesReturn(const std::vector<StmtPtr>& body) const {
    return !body.empty() && stmtGuaranteesReturn(*body.back());
  }

  bool stmtGuaranteesReturn(const Stmt& stmt) const {
    return std::visit(
        Overloaded{
            [](const ReturnStmt&) -> bool { return true; },
            [this](const BlockStmt& s) -> bool {
              return bodyGuaranteesReturn(s.statements);
            },
            [this](const IfStmt& s) -> bool {
              return s.elseBranch != nullptr &&
                     stmtGuaranteesReturn(*s.thenBranch) &&
                     stmtGuaranteesReturn(*s.elseBranch);
            },
            [](const auto&) -> bool { return false; },
        },
        stmt.node);
  }

  // ---------- 类型与槽位 ----------

  std::string slotPtr(bool isGlobal, int slot) const {
    if (isGlobal) return "@g." + std::to_string(slot);
    return "%v." + std::to_string(slot);
  }

  IrType slotType(bool isGlobal, int slot) const {
    if (isGlobal) {
      const auto found = globalTypes_.find(slot);
      return found == globalTypes_.end() ? IrType::None : found->second;
    }
    if (slot < 0 || static_cast<std::size_t>(slot) >= localTypes_.size()) {
      return IrType::None;
    }
    return localTypes_[static_cast<std::size_t>(slot)];
  }

  void setLocalType(int slot, IrType type) {
    if (slot < 0) return;
    const std::size_t index = static_cast<std::size_t>(slot);
    if (localTypes_.size() <= index) {
      localTypes_.resize(index + 1, IrType::None);
    }
    localTypes_[index] = type;
  }

  std::string declareLocal(int slot, IrType type) {
    setLocalType(slot, type);
    const std::string ptr = slotPtr(false, slot);
    entryAllocas_ += "  " + ptr + " = alloca " + llvmType(type) + "\n";
    return ptr;
  }

  // ---------- 语句 ----------

  void emitStmt(const Stmt& stmt) {
    if (terminated_) return;
    std::visit(
        Overloaded{
            [this](const LetStmt& s) { emitLet(s); },
            [this](const PrintStmt& s) { emitPrint(s); },
            [this](const ExprStmt& s) { (void)eval(*s.expr); },
            [this](const BlockStmt& s) {
              for (const auto& inner : s.statements) {
                if (failed_ || terminated_) return;
                emitStmt(*inner);
              }
            },
            [this](const IfStmt& s) { emitIf(s); },
            [this](const WhileStmt& s) { emitWhile(s); },
            [this](const ReturnStmt& s) { emitReturn(s); },
        },
        stmt.node);
  }

  void emitLet(const LetStmt& s) {
    const Value init = eval(*s.initializer);
    if (failed_ || init.type == IrType::None) return;
    const std::string ty = llvmType(init.type);
    if (s.isGlobal) {
      globalTypes_[s.slot] = init.type;
      globalsDecl_ += "@g." + std::to_string(s.slot) + " = internal global " +
                      ty + " " + zeroValue(init.type) + "\n";
      line("store " + ty + " " + init.operand + ", ptr " +
           slotPtr(true, s.slot));
    } else {
      const std::string ptr = declareLocal(s.slot, init.type);
      line("store " + ty + " " + init.operand + ", ptr " + ptr);
    }
  }

  void emitPrint(const PrintStmt& s) {
    const Value v = eval(*s.value);
    if (failed_ || v.type == IrType::None) return;
    if (v.type == IrType::Double) {
      line("call i32 (ptr, ...) @printf(ptr @fmt_num, double " + v.operand +
           ")");
      return;
    }
    const std::string textPtr = newTemp();
    line(textPtr + " = select i1 " + v.operand +
         ", ptr @str_true, ptr @str_false");
    line("call i32 (ptr, ...) @printf(ptr @fmt_bool, ptr " + textPtr + ")");
  }

  void emitReturn(const ReturnStmt& s) {
    const Value v = eval(*s.value);
    if (failed_) return;
    if (v.type != IrType::Double) {
      error(s.line, s.col,
            "P2-2 子集要求 return 的值为 number（函数返回值统一 double）");
      return;
    }
    emitBranch("ret double " + v.operand);
  }

  Value requireBool(const Expr& expr, const char* what) {
    const Value v = eval(expr);
    if (failed_) return {};
    if (v.type != IrType::Bool) {
      const auto loc = location(expr);
      error(loc.first, loc.second,
            std::string(what) + " 必须是 bool（P2 静态类型要求）");
      return {};
    }
    return v;
  }

  void emitIf(const IfStmt& s) {
    const Value cond = requireBool(*s.condition, "if 条件");
    if (failed_) return;
    const std::string thenLabel = newLabel("if.then");
    const std::string endLabel = newLabel("if.end");
    const std::string elseLabel =
        s.elseBranch ? newLabel("if.else") : endLabel;

    emitBranch("br i1 " + cond.operand + ", label %" + thenLabel +
               ", label %" + elseLabel);
    startBlock(thenLabel);
    emitStmt(*s.thenBranch);
    const bool thenFalls = !terminated_;
    if (thenFalls) emitBranch("br label %" + endLabel);

    bool elseFalls = true;
    if (s.elseBranch) {
      startBlock(elseLabel);
      emitStmt(*s.elseBranch);
      elseFalls = !terminated_;
      if (elseFalls) emitBranch("br label %" + endLabel);
    }

    if (s.elseBranch && !thenFalls && !elseFalls) {
      // 两个分支都以 return 结束，后续 end 块不可达
      terminated_ = true;
    } else {
      startBlock(endLabel);
    }
  }

  void emitWhile(const WhileStmt& s) {
    const std::string condLabel = newLabel("while.cond");
    const std::string bodyLabel = newLabel("while.body");
    const std::string endLabel = newLabel("while.end");

    emitBranch("br label %" + condLabel);
    startBlock(condLabel);
    const Value cond = requireBool(*s.condition, "while 条件");
    if (failed_) return;
    emitBranch("br i1 " + cond.operand + ", label %" + bodyLabel +
               ", label %" + endLabel);

    startBlock(bodyLabel);
    emitStmt(*s.body);
    if (!terminated_) emitBranch("br label %" + condLabel);

    startBlock(endLabel);
  }

  // ---------- 函数 ----------

  std::string emitFunction(const FunctionDecl& fn) {
    // 保存 main 的发射状态
    std::string savedBody = std::move(body_);
    body_.clear();
    std::string savedAllocas = std::move(entryAllocas_);
    entryAllocas_.clear();
    std::vector<IrType> savedLocals = std::move(localTypes_);
    localTypes_.clear();
    const std::string savedBlock = currentBlock_;
    currentBlock_ = "entry";
    const bool savedTerminated = terminated_;
    terminated_ = false;

    const std::size_t arity = fn.params.size();
    for (std::size_t i = 0; i < arity; ++i) {
      const std::string slot = std::to_string(i);
      entryAllocas_ += "  %v." + slot + " = alloca double\n";
      entryAllocas_ += "  store double %arg" + slot + ", ptr %v." + slot +
                       "\n";
      setLocalType(static_cast<int>(i), IrType::Double);
    }

    for (const auto& stmt : fn.body) {
      if (failed_ || terminated_) break;
      emitStmt(*stmt);
    }

    std::ostringstream out;
    out << "define double @fn." << fn.name << "(";
    for (std::size_t i = 0; i < arity; ++i) {
      if (i > 0) out << ", ";
      out << "double %arg" << i;
    }
    out << ") {\nentry:\n" << entryAllocas_ << body_;
    if (!terminated_) out << "  ret double 0.0\n";
    out << "}\n";

    // 恢复 main 的发射状态
    body_ = std::move(savedBody);
    entryAllocas_ = std::move(savedAllocas);
    localTypes_ = std::move(savedLocals);
    currentBlock_ = savedBlock;
    terminated_ = savedTerminated;
    return out.str();
  }

  // ---------- 表达式 ----------

  Value eval(const Expr& expr) {
    return std::visit(
        Overloaded{
            [this](const NumberExpr& e) -> Value {
              return Value{formatDouble(e.value), IrType::Double};
            },
            [this](const BoolExpr& e) -> Value {
              return Value{e.value ? "true" : "false", IrType::Bool};
            },
            [this](const StringExpr& e) -> Value {
              error(e.line, e.col, "P2 LLVM IR 子集暂不支持字符串");
              return {};
            },
            [this](const NilExpr& e) -> Value {
              error(e.line, e.col, "P2 LLVM IR 子集暂不支持 nil");
              return {};
            },
            [this](const VariableExpr& e) -> Value {
              const IrType type = slotType(e.isGlobal, e.slot);
              if (type == IrType::None) {
                error(e.line, e.col,
                      "LLVM 生成内部错误：变量类型未知 '" + e.name + "'");
                return {};
              }
              const std::string tmp = newTemp();
              line(tmp + " = load " + llvmType(type) + ", ptr " +
                   slotPtr(e.isGlobal, e.slot));
              return Value{tmp, type};
            },
            [this](const UnaryExpr& e) -> Value { return evalUnary(e); },
            [this](const BinaryExpr& e) -> Value { return evalBinary(e); },
            [this](const AssignExpr& e) -> Value { return evalAssign(e); },
            [this](const ConditionalExpr& e) -> Value {
              return evalConditional(e);
            },
            [this](const CallExpr& e) -> Value { return evalCall(e); },
            [this](const GroupingExpr& e) -> Value { return eval(*e.expr); },
        },
        expr.node);
  }

  Value evalCall(const CallExpr& e) {
    if (e.functionIndex < 0 ||
        static_cast<std::size_t>(e.functionIndex) >= program_.functions.size()) {
      error(e.line, e.col, "LLVM 生成内部错误：函数索引越界");
      return {};
    }
    std::vector<std::string> argOperands;
    for (const auto& arg : e.arguments) {
      const Value v = eval(*arg);
      if (failed_) return {};
      if (v.type != IrType::Double) {
        error(e.line, e.col,
              "函数调用参数必须是 number（P2-2 参数统一 double）");
        return {};
      }
      argOperands.push_back(v.operand);
    }
    std::ostringstream call;
    call << "call double @fn." << e.name << "(";
    for (std::size_t i = 0; i < argOperands.size(); ++i) {
      if (i > 0) call << ", ";
      call << "double " << argOperands[i];
    }
    call << ")";
    const std::string tmp = newTemp();
    line(tmp + " = " + call.str());
    return Value{tmp, IrType::Double};
  }

  Value evalUnary(const UnaryExpr& e) {
    const Value v = eval(*e.operand);
    if (failed_) return {};

    if (e.op == UnaryOp::NEGATE) {
      if (v.type != IrType::Double) {
        error(e.line, e.col, "一元 '-' 需要 number（P2 静态类型要求）");
        return {};
      }
      const std::string tmp = newTemp();
      line(tmp + " = fneg double " + v.operand);
      return Value{tmp, IrType::Double};
    }
    if (e.op == UnaryOp::NOT) {
      if (v.type != IrType::Bool) {
        error(e.line, e.col, "'!' 需要 bool（P2 静态类型要求）");
        return {};
      }
      const std::string tmp = newTemp();
      line(tmp + " = xor i1 " + v.operand + ", true");
      return Value{tmp, IrType::Bool};
    }
    error(e.line, e.col, "P2 LLVM IR 子集暂不支持位运算 '~'");
    return {};
  }

  Value evalAssign(const AssignExpr& e) {
    const Value v = eval(*e.value);
    if (failed_) return {};
    const IrType targetType = slotType(e.isGlobal, e.slot);
    if (targetType == IrType::None) {
      error(e.line, e.col,
            "LLVM 生成内部错误：赋值目标类型未知 '" + e.name + "'");
      return {};
    }
    if (targetType != v.type) {
      error(e.line, e.col,
            "赋值类型不匹配（P2 静态类型要求）：变量 '" + e.name +
                "' 与右值类型不同");
      return {};
    }
    line("store " + std::string(llvmType(v.type)) + " " + v.operand +
         ", ptr " + slotPtr(e.isGlobal, e.slot));
    return v;
  }

  Value evalBinary(const BinaryExpr& e) {
    if (e.op == BinaryOp::AND || e.op == BinaryOp::OR) {
      return evalLogical(e);
    }
    if (e.op == BinaryOp::BITWISE_AND || e.op == BinaryOp::BITWISE_OR ||
        e.op == BinaryOp::BITWISE_XOR || e.op == BinaryOp::SHIFT_LEFT ||
        e.op == BinaryOp::SHIFT_RIGHT) {
      error(e.line, e.col,
            "P2 LLVM IR 子集暂不支持位运算（仅 double / bool）");
      return {};
    }

    const Value left = eval(*e.left);
    if (failed_) return {};
    const Value right = eval(*e.right);
    if (failed_) return {};

    if (e.op == BinaryOp::EQUAL || e.op == BinaryOp::NOT_EQUAL) {
      if (left.type != right.type) {
        error(e.line, e.col,
              "相等比较需要同类型操作数（P2 静态类型要求）");
        return {};
      }
      const std::string tmp = newTemp();
      if (left.type == IrType::Double) {
        const char* pred = (e.op == BinaryOp::EQUAL) ? "oeq" : "one";
        line(tmp + " = fcmp " + pred + " double " + left.operand + ", " +
             right.operand);
      } else {
        const char* pred = (e.op == BinaryOp::EQUAL) ? "eq" : "ne";
        line(tmp + " = icmp " + pred + " i1 " + left.operand + ", " +
             right.operand);
      }
      return Value{tmp, IrType::Bool};
    }

    if (left.type != IrType::Double || right.type != IrType::Double) {
      error(e.line, e.col,
            "算术 / 比较运算需要两个 number（P2 静态类型要求）");
      return {};
    }

    const std::string tmp = newTemp();
    switch (e.op) {
      case BinaryOp::ADD:
        line(tmp + " = fadd double " + left.operand + ", " + right.operand);
        return Value{tmp, IrType::Double};
      case BinaryOp::SUBTRACT:
        line(tmp + " = fsub double " + left.operand + ", " + right.operand);
        return Value{tmp, IrType::Double};
      case BinaryOp::MULTIPLY:
        line(tmp + " = fmul double " + left.operand + ", " + right.operand);
        return Value{tmp, IrType::Double};
      case BinaryOp::DIVIDE:
        line(tmp + " = fdiv double " + left.operand + ", " + right.operand);
        return Value{tmp, IrType::Double};
      case BinaryOp::MODULO:
        line(tmp + " = frem double " + left.operand + ", " + right.operand);
        return Value{tmp, IrType::Double};
      case BinaryOp::GREATER:
      case BinaryOp::GREATER_EQUAL:
      case BinaryOp::LESS:
      case BinaryOp::LESS_EQUAL: {
        const char* pred = "olt";
        if (e.op == BinaryOp::GREATER) pred = "ogt";
        else if (e.op == BinaryOp::GREATER_EQUAL) pred = "oge";
        else if (e.op == BinaryOp::LESS) pred = "olt";
        else pred = "ole";
        line(tmp + " = fcmp " + pred + " double " + left.operand + ", " +
             right.operand);
        return Value{tmp, IrType::Bool};
      }
      default:
        break;
    }
    error(e.line, e.col, "P2 不支持的二元运算");
    return {};
  }

  Value evalLogical(const BinaryExpr& e) {
    const bool isAnd = (e.op == BinaryOp::AND);
    const Value lhs = eval(*e.left);
    if (failed_) return {};
    if (lhs.type != IrType::Bool) {
      error(e.line, e.col, "逻辑运算需要 bool 操作数（P2 静态类型要求）");
      return {};
    }
    const std::string lhsBlock = currentBlock_;
    const std::string rhsLabel = newLabel(isAnd ? "and.rhs" : "or.rhs");
    const std::string endLabel = newLabel(isAnd ? "and.end" : "or.end");

    if (isAnd) {
      emitBranch("br i1 " + lhs.operand + ", label %" + rhsLabel +
                 ", label %" + endLabel);
    } else {
      emitBranch("br i1 " + lhs.operand + ", label %" + endLabel +
                 ", label %" + rhsLabel);
    }

    startBlock(rhsLabel);
    const Value rhs = eval(*e.right);
    if (failed_) return {};
    if (rhs.type != IrType::Bool) {
      error(e.line, e.col, "逻辑运算需要 bool 操作数（P2 静态类型要求）");
      return {};
    }
    const std::string rhsBlock = currentBlock_;
    emitBranch("br label %" + endLabel);

    startBlock(endLabel);
    const std::string tmp = newTemp();
    const std::string shortCircuit = isAnd ? "false" : "true";
    line(tmp + " = phi i1 [ " + shortCircuit + ", %" + lhsBlock + " ], [ " +
         rhs.operand + ", %" + rhsBlock + " ]");
    return Value{tmp, IrType::Bool};
  }

  Value evalConditional(const ConditionalExpr& e) {
    const Value cond = eval(*e.condition);
    if (failed_) return {};
    if (cond.type != IrType::Bool) {
      error(e.line, e.col, "三目条件需要 bool（P2 静态类型要求）");
      return {};
    }
    const std::string thenLabel = newLabel("cond.then");
    const std::string elseLabel = newLabel("cond.else");
    const std::string endLabel = newLabel("cond.end");

    emitBranch("br i1 " + cond.operand + ", label %" + thenLabel +
               ", label %" + elseLabel);
    startBlock(thenLabel);
    const Value thenVal = eval(*e.thenBranch);
    if (failed_) return {};
    const std::string thenBlock = currentBlock_;
    emitBranch("br label %" + endLabel);

    startBlock(elseLabel);
    const Value elseVal = eval(*e.elseBranch);
    if (failed_) return {};
    const std::string elseBlock = currentBlock_;
    emitBranch("br label %" + endLabel);

    if (thenVal.type != elseVal.type) {
      error(e.line, e.col,
            "三目两个分支类型不一致（P2 静态类型要求）");
      return {};
    }

    startBlock(endLabel);
    const std::string tmp = newTemp();
    line(tmp + " = phi " + llvmType(thenVal.type) + " [ " + thenVal.operand +
         ", %" + thenBlock + " ], [ " + elseVal.operand + ", %" + elseBlock +
         " ]");
    return Value{tmp, thenVal.type};
  }

  const Program& program_;
  DiagnosticSink& diags_;
  std::string body_;
  std::string entryAllocas_;
  std::string globalsDecl_;
  std::unordered_map<int, IrType> globalTypes_;
  std::vector<IrType> localTypes_;
  std::string currentBlock_ = "entry";
  bool terminated_ = false;
  int tempCounter_ = 0;
  int labelCounter_ = 0;
  bool failed_ = false;
};

}  // namespace

std::string emitLlvmIr(const Program& program, DiagnosticSink& diags) {
  Emitter emitter(program, diags);
  return emitter.emit();
}

}  // namespace mini
