#include "mini/vm.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace mini {

namespace {

constexpr std::size_t kMaxCallFrames = 256;

struct CallFrame {
  const Chunk* chunk = nullptr;
  std::size_t ip = 0;
  std::size_t slotBase = 0;
  int functionIndex = -1;  // -1 表示 main
};

class VM {
 public:
  VM(const Module& module, DiagnosticSink& diags)
      : module_(module), diags_(diags) {}

  InterpretResult run() {
    globals_.assign(static_cast<std::size_t>(module_.globalCount), makeNil());
    // main 的局部槽位位于值栈底部，表达式求值从其上继续增长
    stack_.assign(static_cast<std::size_t>(module_.localCount), makeNil());
    frames_.push_back(CallFrame{&module_.main, 0, 0, -1});

    while (true) {
      CallFrame& frame = frames_.back();
      const Chunk& chunk = *frame.chunk;
      if (frame.ip >= chunk.code.size()) {
        if (frames_.size() == 1) return InterpretResult::OK;
        runtimeError(Instruction{}, "函数缺少返回指令（内部错误）");
        return InterpretResult::RUNTIME_ERROR;
      }
      const Instruction& inst = chunk.code[frame.ip++];
      switch (inst.op) {
        case OpCode::CONSTANT:
          push(chunk.constants[static_cast<std::size_t>(inst.a)]);
          break;
        case OpCode::NIL:
          push(makeNil());
          break;
        case OpCode::TRUE:
          push(makeBool(true));
          break;
        case OpCode::FALSE:
          push(makeBool(false));
          break;
        case OpCode::GET_LOCAL:
          push(stack_[frame.slotBase + static_cast<std::size_t>(inst.a)]);
          break;
        case OpCode::SET_LOCAL:
          // 用栈顶值写入并保留栈顶（赋值表达式的结果）
          stack_[frame.slotBase + static_cast<std::size_t>(inst.a)] =
              stack_.back();
          break;
        case OpCode::GET_GLOBAL:
          push(globals_[static_cast<std::size_t>(inst.a)]);
          break;
        case OpCode::SET_GLOBAL:
          globals_[static_cast<std::size_t>(inst.a)] = stack_.back();
          break;
        case OpCode::ADD: {
          const Value right = pop();
          const Value left = pop();
          if (isNumber(left) && isNumber(right)) {
            push(makeNumber(std::get<double>(left) + std::get<double>(right)));
            break;
          }
          if (isString(left) && isString(right)) {
            push(makeString(std::get<std::string>(left) +
                            std::get<std::string>(right)));
            break;
          }
          runtimeError(
              inst,
              std::string(
                  "类型不匹配：'+' 需要两个 number 或两个 string，实际为 ") +
                  typeName(left) + " 和 " + typeName(right));
          return InterpretResult::RUNTIME_ERROR;
        }
        case OpCode::SUBTRACT: {
          double lhs = 0.0;
          double rhs = 0.0;
          if (!popNumbers(inst, lhs, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(lhs - rhs));
          break;
        }
        case OpCode::MULTIPLY: {
          double lhs = 0.0;
          double rhs = 0.0;
          if (!popNumbers(inst, lhs, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(lhs * rhs));
          break;
        }
        case OpCode::DIVIDE: {
          double lhs = 0.0;
          double rhs = 0.0;
          if (!popNumbers(inst, lhs, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          if (rhs == 0.0) {
            runtimeError(inst, "除数为 0");
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(lhs / rhs));
          break;
        }
        case OpCode::MODULO: {
          double lhs = 0.0;
          double rhs = 0.0;
          if (!popNumbers(inst, lhs, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          if (rhs == 0.0) {
            runtimeError(inst, "除数为 0");
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(std::fmod(lhs, rhs)));
          break;
        }
        case OpCode::NEGATE: {
          const Value value = pop();
          if (!isNumber(value)) {
            runtimeError(
                inst, std::string("类型不匹配：一元 '-' 需要 number，实际为 ") +
                          typeName(value));
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(-std::get<double>(value)));
          break;
        }
        case OpCode::NOT: {
          const Value value = pop();
          if (!isBool(value)) {
            runtimeError(inst,
                         std::string("类型不匹配：'!' 需要 bool，实际为 ") +
                             typeName(value));
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeBool(!std::get<bool>(value)));
          break;
        }
        case OpCode::BITWISE_NOT: {
          const Value value = pop();
          int32_t bits = 0;
          if (!toInt32(inst, value, bits)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeNumber(static_cast<double>(static_cast<int32_t>(~bits))));
          break;
        }
        case OpCode::EQUAL: {
          const Value rhs = pop();
          const Value lhs = pop();
          push(makeBool(valuesEqual(lhs, rhs)));
          break;
        }
        case OpCode::GREATER:
        case OpCode::GREATER_EQUAL:
        case OpCode::LESS:
        case OpCode::LESS_EQUAL: {
          double lhs = 0.0;
          double rhs = 0.0;
          if (!popNumbers(inst, lhs, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          bool result = false;
          switch (inst.op) {
            case OpCode::GREATER: result = lhs > rhs; break;
            case OpCode::GREATER_EQUAL: result = lhs >= rhs; break;
            case OpCode::LESS: result = lhs < rhs; break;
            case OpCode::LESS_EQUAL: result = lhs <= rhs; break;
            default: break;
          }
          push(makeBool(result));
          break;
        }
        case OpCode::BITWISE_AND:
        case OpCode::BITWISE_OR:
        case OpCode::BITWISE_XOR: {
          const Value right = pop();
          const Value left = pop();
          int32_t lhs = 0;
          int32_t rhs = 0;
          if (!toInt32(inst, left, lhs) || !toInt32(inst, right, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          int32_t result = 0;
          if (inst.op == OpCode::BITWISE_AND) {
            result = lhs & rhs;
          } else if (inst.op == OpCode::BITWISE_OR) {
            result = lhs | rhs;
          } else {
            result = lhs ^ rhs;
          }
          push(makeNumber(static_cast<double>(result)));
          break;
        }
        case OpCode::SHIFT_LEFT:
        case OpCode::SHIFT_RIGHT: {
          const Value right = pop();
          const Value left = pop();
          int32_t lhs = 0;
          int32_t rhs = 0;
          if (!toInt32(inst, left, lhs) || !toInt32(inst, right, rhs)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint32_t count = static_cast<uint32_t>(rhs) & 31u;
          int32_t result = 0;
          if (inst.op == OpCode::SHIFT_LEFT) {
            result = static_cast<int32_t>(static_cast<uint32_t>(lhs) << count);
          } else if (lhs >= 0) {
            result = lhs >> static_cast<int32_t>(count);
          } else {
            // 算术右移：保留符号位（避免对负数右移的实现相关行为）
            result = ~((~lhs) >> static_cast<int32_t>(count));
          }
          push(makeNumber(static_cast<double>(result)));
          break;
        }
        case OpCode::JUMP:
          frame.ip = static_cast<std::size_t>(inst.a);
          break;
        case OpCode::JUMP_IF_FALSE: {
          const Value value = pop();
          if (!isBool(value)) {
            runtimeError(inst,
                         std::string("类型不匹配：条件需要 bool，实际为 ") +
                             typeName(value));
            return InterpretResult::RUNTIME_ERROR;
          }
          if (!std::get<bool>(value)) {
            frame.ip = static_cast<std::size_t>(inst.a);
          }
          break;
        }
        case OpCode::CALL: {
          const int funcIndex = inst.a;
          if (funcIndex < 0 ||
              static_cast<std::size_t>(funcIndex) >= module_.functions.size()) {
            runtimeError(inst, "调用了不存在的函数");
            return InterpretResult::RUNTIME_ERROR;
          }
          if (frames_.size() >= kMaxCallFrames) {
            runtimeError(inst, "调用栈溢出（最大调用深度 256）");
            return InterpretResult::RUNTIME_ERROR;
          }
          const Function& fn =
              module_.functions[static_cast<std::size_t>(funcIndex)];
          const std::size_t argc = static_cast<std::size_t>(inst.b);
          const std::size_t argBase = stack_.size() - argc;
          // 实参占前 arity 个槽位，其余局部槽位初始化为 nil
          stack_.resize(argBase + static_cast<std::size_t>(fn.localCount),
                        makeNil());
          frames_.push_back(CallFrame{&fn.chunk, 0, argBase, funcIndex});
          break;
        }
        case OpCode::RETURN: {
          if (frames_.size() <= 1) {
            runtimeError(inst, "顶层代码不能执行 RETURN");
            return InterpretResult::RUNTIME_ERROR;
          }
          const Value result = pop();
          const std::size_t slotBase = frame.slotBase;
          stack_.resize(slotBase);
          frames_.pop_back();
          push(result);
          break;
        }
        case OpCode::PRINT: {
          const Value value = pop();
          std::cout << toString(value) << "\n";
          break;
        }
        case OpCode::POP:
          pop();
          break;
      }
    }
  }

 private:
  void push(Value value) { stack_.push_back(std::move(value)); }

  Value pop() {
    Value value = std::move(stack_.back());
    stack_.pop_back();
    return value;
  }

  bool popNumbers(const Instruction& inst, double& lhs, double& rhs) {
    const Value right = pop();
    const Value left = pop();
    if (!isNumber(left) || !isNumber(right)) {
      runtimeError(inst,
                   std::string("类型不匹配：算术 / 比较运算需要两个 number，实际为 ") +
                       typeName(left) + " 和 " + typeName(right));
      return false;
    }
    lhs = std::get<double>(left);
    rhs = std::get<double>(right);
    return true;
  }

  // 位运算：把 Number 向零截断为 int32，并检查范围
  bool toInt32(const Instruction& inst, const Value& value, int32_t& out) {
    if (!isNumber(value)) {
      runtimeError(inst, std::string("类型不匹配：位运算需要 number，实际为 ") +
                             typeName(value));
      return false;
    }
    const double truncated = std::trunc(std::get<double>(value));
    if (!std::isfinite(truncated) || truncated < -2147483648.0 ||
        truncated > 2147483647.0) {
      runtimeError(inst, "位运算操作数超出 32 位整数范围");
      return false;
    }
    out = static_cast<int32_t>(truncated);
    return true;
  }

  // 输出错误信息并附带调用栈（从最内层到最外层）
  void runtimeError(const Instruction& inst, const std::string& message) {
    std::string full = message;
    for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
      const char* name = "main";
      if (it->functionIndex >= 0 &&
          static_cast<std::size_t>(it->functionIndex) <
              module_.functions.size()) {
        name = module_.functions[static_cast<std::size_t>(it->functionIndex)]
                   .name.c_str();
      }
      int line = 0;
      int col = 0;
      if (it->ip > 0 && it->ip - 1 < it->chunk->code.size()) {
        const Instruction& atInst = it->chunk->code[it->ip - 1];
        line = atInst.line;
        col = atInst.col;
      }
      full += "\n    at ";
      full += name;
      full += " (";
      full += std::to_string(line) + ":" + std::to_string(col) + ")";
    }
    diags_.error(inst.line, inst.col, full);
  }

  const Module& module_;
  DiagnosticSink& diags_;
  std::vector<Value> stack_;
  std::vector<Value> globals_;
  std::vector<CallFrame> frames_;
};

}  // namespace

InterpretResult run(const Module& module, DiagnosticSink& diags) {
  VM vm(module, diags);
  return vm.run();
}

}  // namespace mini
