#include "mini/resolver.h"

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mini {

namespace {

class Resolver {
 public:
  Resolver(Program& program, DiagnosticSink& diags)
      : program_(program), diags_(diags) {}

  bool run() {
    // 1. 预收集所有顶层函数：支持先调用后声明与相互递归
    for (std::size_t i = 0; i < program_.functions.size(); ++i) {
      FunctionDecl& fn = program_.functions[i];
      if (functions_.find(fn.name) != functions_.end()) {
        diags_.error(fn.line, fn.col, "重复声明函数 '" + fn.name + "'");
        continue;
      }
      functions_[fn.name] =
          FunctionSig{static_cast<int>(i), static_cast<int>(fn.params.size())};
    }

    // 2. 解析顶层语句：建立全局变量表与 main 的局部槽位
    scopes_.clear();
    nextSlot_ = 0;
    currentFunction_ = nullptr;
    for (auto& stmt : program_.statements) resolveStmt(*stmt);
    program_.localCount = nextSlot_;
    program_.globalCount = nextGlobal_;

    // 3. 解析函数体：共享全局表，各自独立的局部作用域与槽位计数
    for (auto& fn : program_.functions) resolveFunction(fn);
    return !diags_.hasErrors();
  }

 private:
  struct Binding {
    int slot = -1;
    bool isGlobal = false;
  };

  struct FunctionSig {
    int index = -1;
    int arity = 0;
  };

  std::optional<Binding> lookup(const std::string& name, int line, int col) {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
      const auto found = it->find(name);
      if (found != it->end()) return Binding{found->second, false};
    }
    const auto global = globals_.find(name);
    if (global != globals_.end()) return Binding{global->second, true};
    diags_.error(line, col, "未定义变量 '" + name + "'");
    return std::nullopt;
  }

  void resolveFunction(FunctionDecl& fn) {
    scopes_.clear();
    nextSlot_ = 0;
    currentFunction_ = &fn;
    scopes_.emplace_back();
    for (const auto& param : fn.params) {
      auto& scope = scopes_.back();
      if (scope.find(param) != scope.end()) {
        diags_.error(fn.line, fn.col, "重复声明参数 '" + param + "'");
        continue;
      }
      scope[param] = nextSlot_++;
    }
    for (auto& stmt : fn.body) resolveStmt(*stmt);
    scopes_.pop_back();
    fn.localCount = nextSlot_;
    currentFunction_ = nullptr;
  }

  void resolveStmt(Stmt& stmt) {
    std::visit(
        Overloaded{
            [this](LetStmt& s) {
              // 先解析初始值，再声明变量：let x = x; 中右侧引用外层 x
              if (s.initializer) resolveExpr(*s.initializer);
              if (scopes_.empty()) {
                if (globals_.find(s.name) != globals_.end() ||
                    functions_.find(s.name) != functions_.end()) {
                  diags_.error(s.line, s.col,
                               "重复声明变量 '" + s.name + "'");
                  return;
                }
                s.slot = nextGlobal_++;
                s.isGlobal = true;
                globals_[s.name] = s.slot;
                program_.globalNames.push_back(s.name);
              } else {
                auto& scope = scopes_.back();
                if (scope.find(s.name) != scope.end()) {
                  diags_.error(s.line, s.col,
                               "重复声明变量 '" + s.name + "'");
                  return;
                }
                s.slot = nextSlot_++;
                s.isGlobal = false;
                scope[s.name] = s.slot;
              }
            },
            [this](PrintStmt& s) { resolveExpr(*s.value); },
            [this](PrintfStmt& s) {
              resolveExpr(*s.format);
              for (auto& arg : s.arguments) resolveExpr(*arg);
            },
            [this](ExprStmt& s) { resolveExpr(*s.expr); },
            [this](BlockStmt& s) {
              scopes_.emplace_back();
              for (auto& inner : s.statements) resolveStmt(*inner);
              scopes_.pop_back();
            },
            [this](IfStmt& s) {
              resolveExpr(*s.condition);
              resolveStmt(*s.thenBranch);
              if (s.elseBranch) resolveStmt(*s.elseBranch);
            },
            [this](WhileStmt& s) {
              resolveExpr(*s.condition);
              resolveStmt(*s.body);
            },
            [this](ReturnStmt& s) {
              resolveExpr(*s.value);
              if (currentFunction_ == nullptr) {
                diags_.error(s.line, s.col, "return 只能在函数体内使用");
              }
            },
        },
        stmt.node);
  }

  void resolveExpr(Expr& expr) {
    std::visit(
        Overloaded{
            [this](VariableExpr& v) {
              const auto binding = lookup(v.name, v.line, v.col);
              if (!binding) return;
              v.slot = binding->slot;
              v.isGlobal = binding->isGlobal;
            },
            [this](UnaryExpr& u) { resolveExpr(*u.operand); },
            [this](BinaryExpr& b) {
              resolveExpr(*b.left);
              resolveExpr(*b.right);
            },
            [this](AssignExpr& a) {
              // 先解析右侧，再解析赋值目标
              resolveExpr(*a.value);
              if (a.target) {
                resolveExpr(*a.target);
                return;
              }
              const auto binding = lookup(a.name, a.line, a.col);
              if (!binding) return;
              a.slot = binding->slot;
              a.isGlobal = binding->isGlobal;
            },
            [this](ConditionalExpr& c) {
              resolveExpr(*c.condition);
              resolveExpr(*c.thenBranch);
              resolveExpr(*c.elseBranch);
            },
            [this](CallExpr& c) {
              for (auto& arg : c.arguments) resolveExpr(*arg);
              const auto found = functions_.find(c.name);
              if (found == functions_.end()) {
                diags_.error(c.line, c.col, "未定义函数 '" + c.name + "'");
                return;
              }
              const FunctionSig& sig = found->second;
              const int actual = static_cast<int>(c.arguments.size());
              if (actual != sig.arity) {
                diags_.error(c.line, c.col,
                             "函数 '" + c.name + "' 需要 " +
                                 std::to_string(sig.arity) + " 个参数，实际传入 " +
                                 std::to_string(actual) + " 个");
              }
              c.functionIndex = sig.index;
            },
            [this](GroupingExpr& g) { resolveExpr(*g.expr); },
            [this](CastExpr& c) { resolveExpr(*c.operand); },
            [this](IndexExpr& i) {
              resolveExpr(*i.base);
              resolveExpr(*i.index);
            },
            [this](MemberExpr& m) { resolveExpr(*m.object); },
            [this](IncDecExpr& i) { resolveExpr(*i.target); },
            [this](SizeofExpr& s) {
              if (s.operand) resolveExpr(*s.operand);
            },
            [this](InitListExpr& l) {
              for (auto& e : l.elements) resolveExpr(*e);
            },
            [](NumberExpr&) {},
            [](StringExpr&) {},
            [](BoolExpr&) {},
            [](NilExpr&) {},
            [](const auto&) {},
        },
        expr.node);
  }

  Program& program_;
  DiagnosticSink& diags_;
  std::vector<std::unordered_map<std::string, int>> scopes_;
  std::unordered_map<std::string, int> globals_;
  std::unordered_map<std::string, FunctionSig> functions_;
  FunctionDecl* currentFunction_ = nullptr;
  int nextSlot_ = 0;
  int nextGlobal_ = 0;
};

}  // namespace

bool resolve(Program& program, DiagnosticSink& diags) {
  Resolver resolver(program, diags);
  return resolver.run();
}

}  // namespace mini
