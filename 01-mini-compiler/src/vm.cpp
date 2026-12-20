#include "mini/vm.h"

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "mini/c_type.h"

namespace mini {

namespace {

constexpr std::size_t kMaxCallFrames = 256;

// ---------- C 标量类型数值规范化（值仍用 double 存储，按 C 类型截断/回绕） ----------
double cNormalizeInt(double v, CTypeKind kind) {
  if (!std::isfinite(v)) return v;
  const double t = std::trunc(v);
  if (kind == CTypeKind::Bool) return t != 0.0 ? 1.0 : 0.0;
  const int bits = cTypeBits(kind);
  const bool uns = cIsUnsigned(kind);
  if (bits == 64) {
    const double mod = 18446744073709551616.0;  // 2^64
    double r = std::fmod(t, mod);
    if (r < 0.0) r += mod;
    if (!uns && r >= 9223372036854775808.0) r -= mod;
    return r;
  }
  const double mod = std::ldexp(1.0, bits);
  double r = std::fmod(t, mod);
  if (r < 0.0) r += mod;
  if (!uns && r >= mod / 2.0) r -= mod;
  return r;
}

uint64_t cToBits(double v, CTypeKind kind) {
  const double n = cNormalizeInt(v, kind);
  const int bits = cTypeBits(kind);
  const uint64_t mask =
      bits >= 64 ? ~0ULL : ((1ULL << bits) - 1ULL);
  if (cIsUnsigned(kind)) {
    return static_cast<uint64_t>(n) & mask;
  }
  if (n < 0.0) {
    return static_cast<uint64_t>(static_cast<int64_t>(n)) & mask;
  }
  return static_cast<uint64_t>(n) & mask;
}

double cFromBits(uint64_t bits, CTypeKind kind) {
  const int width = cTypeBits(kind);
  const uint64_t mask =
      width >= 64 ? ~0ULL : ((1ULL << width) - 1ULL);
  bits &= mask;
  if (cIsUnsigned(kind)) return static_cast<double>(bits);
  if (width < 64 && (bits & (1ULL << (width - 1)))) {
    bits |= ~mask;
  }
  return static_cast<double>(static_cast<int64_t>(bits));
}

template <typename... Args>
std::string formatWith(const std::string& format, Args... args) {
  const int needed = std::snprintf(nullptr, 0, format.c_str(), args...);
  if (needed < 0) return std::string();
  std::string buf(static_cast<std::size_t>(needed) + 1, '\0');
  std::snprintf(&buf[0], buf.size(), format.c_str(), args...);
  buf.resize(static_cast<std::size_t>(needed));
  return buf;
}

struct CallFrame {
  const Chunk* chunk = nullptr;
  std::size_t ip = 0;
  std::size_t slotBase = 0;
  int functionIndex = -1;  // -1 表示 main
  std::size_t memMark = 0;
  uint64_t memBase = 0;
};

class VM {
 public:
  VM(const Module& module, DiagnosticSink& diags)
      : module_(module), diags_(diags) {}

  InterpretResult run() {
    globals_.assign(static_cast<std::size_t>(module_.globalCount), makeNil());
    // main 的局部槽位位于值栈底部，表达式求值从其上继续增长
    stack_.assign(static_cast<std::size_t>(module_.localCount), makeNil());
    memory_.assign(8, 0);  // 地址 0 保留为空指针
    memTop_ = 8;
    memory_.reserve(1 << 20);
    if (module_.isC) {
      auto scan = [this](const Chunk& c) {
        for (const auto& v : c.constants) {
          const auto* s = std::get_if<std::string>(&v);
          if (!s) continue;
          if (strAddrs_.find(*s) != strAddrs_.end()) continue;
          const uint64_t addr = allocMem(s->size() + 1);
          std::memcpy(memory_.data() + addr, s->c_str(), s->size() + 1);
          strAddrs_[*s] = addr;
        }
      };
      scan(module_.main);
      for (const auto& fn : module_.functions) scan(fn.chunk);
    }
    frames_.push_back(CallFrame{&module_.main, 0, 0, -1, 0, 0});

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
        case OpCode::PRINTF: {
          const int argc = inst.b;
          if (argc < 0 ||
              stack_.size() < static_cast<std::size_t>(argc) + 1) {
            runtimeError(inst, "printf 栈上参数不足");
            return InterpretResult::RUNTIME_ERROR;
          }
          std::vector<Value> args(static_cast<std::size_t>(argc));
          for (int i = argc - 1; i >= 0; --i) args[static_cast<std::size_t>(i)] = pop();
          const Value fmtVal = pop();
          std::string fmt;
          if (module_.isC) {
            if (!isNumber(fmtVal)) {
              runtimeError(inst, "printf 格式必须是 char* 字符串");
              return InterpretResult::RUNTIME_ERROR;
            }
            const uint64_t fmtAddr = static_cast<uint64_t>(
                std::trunc(std::get<double>(fmtVal)));
            if (!readCString(fmtAddr, fmt)) {
              runtimeError(inst, "printf 格式指针无效");
              return InterpretResult::RUNTIME_ERROR;
            }
          } else {
            if (!isString(fmtVal)) {
              runtimeError(inst, "printf 格式必须是字符串");
              return InterpretResult::RUNTIME_ERROR;
            }
            fmt = std::get<std::string>(fmtVal);
          }
          std::string out;
          std::string err;
          if (!formatPrintf(inst, fmt, args, out, err)) {
            runtimeError(inst, err);
            return InterpretResult::RUNTIME_ERROR;
          }
          std::cout << out;
          break;
        }
        case OpCode::C_CAST: {
          const Value v = pop();
          const CTypeKind to = static_cast<CTypeKind>(inst.a);
          const CTypeKind from = static_cast<CTypeKind>(inst.b);
          Value out;
          if (!castCValue(inst, v, from, to, out)) {
            return InterpretResult::RUNTIME_ERROR;
          }
          push(std::move(out));
          break;
        }
        case OpCode::C_TRUTHY: {
          const Value v = pop();
          bool result = false;
          if (isBool(v)) {
            result = std::get<bool>(v);
          } else if (isNumber(v)) {
            result = std::get<double>(v) != 0.0;
          } else if (isNil(v)) {
            result = false;
          } else if (isString(v)) {
            result = true;
          } else {
            runtimeError(inst, "无法把该值转换为 bool");
            return InterpretResult::RUNTIME_ERROR;
          }
          push(makeBool(result));
          break;
        }
        case OpCode::C_INEG:
        case OpCode::C_INOT: {
          const CTypeKind kind = static_cast<CTypeKind>(inst.a);
          const Value v = pop();
          if (!isNumber(v)) {
            runtimeError(inst, "C 整数运算需要数值");
            return InterpretResult::RUNTIME_ERROR;
          }
          const double a = cNormalizeInt(std::get<double>(v), kind);
          if (inst.op == OpCode::C_INEG) {
            push(makeNumber(cNormalizeInt(-a, kind)));
          } else {
            push(makeNumber(cFromBits(~cToBits(a, kind), kind)));
          }
          break;
        }
        case OpCode::C_ICMP: {
          const int cmp = inst.a;
          const CTypeKind kind = static_cast<CTypeKind>(inst.b);
          const Value rv = pop();
          const Value lv = pop();
          if (!isNumber(lv) || !isNumber(rv)) {
            runtimeError(inst, "C 比较需要数值");
            return InterpretResult::RUNTIME_ERROR;
          }
          const double a = cNormalizeInt(std::get<double>(lv), kind);
          const double b = cNormalizeInt(std::get<double>(rv), kind);
          bool res = false;
          switch (cmp) {
            case 0: res = a == b; break;
            case 1: res = a != b; break;
            case 2: res = a < b; break;
            case 3: res = a <= b; break;
            case 4: res = a > b; break;
            case 5: res = a >= b; break;
            default: break;
          }
          push(makeBool(res));
          break;
        }
        case OpCode::C_IADD:
        case OpCode::C_ISUB:
        case OpCode::C_IMUL:
        case OpCode::C_IDIV:
        case OpCode::C_IMOD:
        case OpCode::C_IAND:
        case OpCode::C_IOR:
        case OpCode::C_IXOR:
        case OpCode::C_ISHL:
        case OpCode::C_ISHR: {
          const CTypeKind kind = static_cast<CTypeKind>(inst.a);
          const Value rv = pop();
          const Value lv = pop();
          if (!isNumber(lv) || !isNumber(rv)) {
            runtimeError(inst, "C 整数运算需要数值");
            return InterpretResult::RUNTIME_ERROR;
          }
          const int bits = cTypeBits(kind);
          const uint64_t mask =
              bits >= 64 ? ~0ULL : ((1ULL << bits) - 1ULL);
          const double a = cNormalizeInt(std::get<double>(lv), kind);
          const double b = cNormalizeInt(std::get<double>(rv), kind);
          double result = 0.0;
          switch (inst.op) {
            case OpCode::C_IADD:
              result = cNormalizeInt(a + b, kind);
              break;
            case OpCode::C_ISUB:
              result = cNormalizeInt(a - b, kind);
              break;
            case OpCode::C_IMUL:
              result = cNormalizeInt(a * b, kind);
              break;
            case OpCode::C_IDIV:
              if (cIsUnsigned(kind)) {
                const uint64_t ua = cToBits(a, kind);
                const uint64_t ub = cToBits(b, kind);
                if (ub == 0) {
                  runtimeError(inst, "整数除以零");
                  return InterpretResult::RUNTIME_ERROR;
                }
                result = cFromBits(ua / ub, kind);
              } else {
                const int64_t sa = static_cast<int64_t>(a);
                const int64_t sb = static_cast<int64_t>(b);
                if (sb == 0) {
                  runtimeError(inst, "整数除以零");
                  return InterpretResult::RUNTIME_ERROR;
                }
                result = cNormalizeInt(
                    static_cast<double>(sa / sb), kind);
              }
              break;
            case OpCode::C_IMOD:
              if (cIsUnsigned(kind)) {
                const uint64_t ua = cToBits(a, kind);
                const uint64_t ub = cToBits(b, kind);
                if (ub == 0) {
                  runtimeError(inst, "整数取模除数为零");
                  return InterpretResult::RUNTIME_ERROR;
                }
                result = cFromBits(ua % ub, kind);
              } else {
                const int64_t sa = static_cast<int64_t>(a);
                const int64_t sb = static_cast<int64_t>(b);
                if (sb == 0) {
                  runtimeError(inst, "整数取模除数为零");
                  return InterpretResult::RUNTIME_ERROR;
                }
                result = cNormalizeInt(
                    static_cast<double>(sa % sb), kind);
              }
              break;
            case OpCode::C_IAND:
              result = cFromBits(cToBits(a, kind) & cToBits(b, kind), kind);
              break;
            case OpCode::C_IOR:
              result = cFromBits(cToBits(a, kind) | cToBits(b, kind), kind);
              break;
            case OpCode::C_IXOR:
              result = cFromBits(cToBits(a, kind) ^ cToBits(b, kind), kind);
              break;
            case OpCode::C_ISHL: {
              const uint64_t count =
                  static_cast<uint64_t>(cToBits(b, kind)) &
                  static_cast<uint64_t>(bits - 1);
              result = cFromBits(
                  (cToBits(a, kind) << count) & mask, kind);
              break;
            }
            case OpCode::C_ISHR: {
              const uint64_t count =
                  static_cast<uint64_t>(cToBits(b, kind)) &
                  static_cast<uint64_t>(bits - 1);
              if (cIsUnsigned(kind)) {
                result = cFromBits(cToBits(a, kind) >> count, kind);
              } else {
                int64_t sv = static_cast<int64_t>(a);
                result = cFromBits(
                    static_cast<uint64_t>(sv >> count) & mask, kind);
              }
              break;
            }
            default:
              break;
          }
          push(makeNumber(result));
          break;
        }
        case OpCode::C_ENTER_GLOBALS:
          globalMemBase_ = allocMem(static_cast<std::size_t>(inst.a));
          break;
        case OpCode::C_GLOBAL_ADDR:
          push(makeNumber(static_cast<double>(
              globalMemBase_ + static_cast<uint64_t>(inst.a))));
          break;
        case OpCode::C_ENTER_FRAME:
          frame.memMark = memTop_;
          frame.memBase = allocMem(static_cast<std::size_t>(inst.a));
          break;
        case OpCode::C_LEAVE_FRAME:
          memTop_ = frame.memMark;
          break;
        case OpCode::C_LOCAL_ADDR:
          push(makeNumber(static_cast<double>(
              frame.memBase + static_cast<uint64_t>(inst.a))));
          break;
        case OpCode::C_LOAD: {
          const Value addrVal = pop();
          if (!isNumber(addrVal)) {
            runtimeError(inst, "内存访问地址必须是指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint64_t addr = static_cast<uint64_t>(
              std::trunc(std::get<double>(addrVal)));
          const CTypeKind kind = static_cast<CTypeKind>(inst.a);
          if (kind == CTypeKind::Pointer) {
            if (!memCheck(inst, addr, 8)) return InterpretResult::RUNTIME_ERROR;
            push(makeNumber(static_cast<double>(memReadInt(addr, 8))));
            break;
          }
          if (kind == CTypeKind::Bool) {
            if (!memCheck(inst, addr, 1)) return InterpretResult::RUNTIME_ERROR;
            push(makeBool(memory_[static_cast<std::size_t>(addr)] != 0));
            break;
          }
          if (cIsInteger(kind) || cIsFloat(kind)) {
            bool ok = true;
            const double d = loadNumberScalar(inst, addr, kind, ok);
            if (!ok) return InterpretResult::RUNTIME_ERROR;
            push(makeNumber(d));
            break;
          }
          runtimeError(inst, "非法的内存读取类型");
          return InterpretResult::RUNTIME_ERROR;
        }
        case OpCode::C_STORE: {
          const Value val = pop();
          const Value addrVal = pop();
          if (!isNumber(addrVal)) {
            runtimeError(inst, "内存写入地址必须是指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint64_t addr = static_cast<uint64_t>(
              std::trunc(std::get<double>(addrVal)));
          const CTypeKind kind = static_cast<CTypeKind>(inst.a);
          if (kind == CTypeKind::Pointer) {
            if (!isNumber(val)) {
              runtimeError(inst, "无法将非指针值写入指针对象");
              return InterpretResult::RUNTIME_ERROR;
            }
            const uint64_t raw = static_cast<uint64_t>(
                std::trunc(std::get<double>(val)));
            if (!memCheck(inst, addr, 8)) return InterpretResult::RUNTIME_ERROR;
            memWriteInt(addr, raw, 8);
            push(makeNumber(static_cast<double>(raw)));
            break;
          }
          if (kind == CTypeKind::Bool) {
            bool b = false;
            if (isBool(val)) {
              b = std::get<bool>(val);
            } else if (isNumber(val)) {
              b = std::get<double>(val) != 0.0;
            } else if (isNil(val)) {
              b = false;
            } else {
              runtimeError(inst, "无法转换为 bool");
              return InterpretResult::RUNTIME_ERROR;
            }
            if (!memCheck(inst, addr, 1)) return InterpretResult::RUNTIME_ERROR;
            memory_[static_cast<std::size_t>(addr)] = b ? 1 : 0;
            push(makeBool(b));
            break;
          }
          if (cIsInteger(kind) || cIsFloat(kind)) {
            double d = 0.0;
            if (isNumber(val)) {
              d = std::get<double>(val);
            } else if (isBool(val)) {
              d = std::get<bool>(val) ? 1.0 : 0.0;
            } else if (isNil(val)) {
              d = 0.0;
            } else {
              runtimeError(inst, "无法把非数值写入 C 数值类型");
              return InterpretResult::RUNTIME_ERROR;
            }
            double stored = d;
            if (kind == CTypeKind::Float) {
              stored = static_cast<double>(static_cast<float>(d));
            } else if (cIsInteger(kind)) {
              stored = cNormalizeInt(d, kind);
            }
            if (!storeNumberScalar(inst, addr, kind, d)) {
              return InterpretResult::RUNTIME_ERROR;
            }
            push(makeNumber(stored));
            break;
          }
          runtimeError(inst, "非法的内存写入类型");
          return InterpretResult::RUNTIME_ERROR;
        }
        case OpCode::C_MEMZERO: {
          const Value addrVal = pop();
          if (!isNumber(addrVal)) {
            runtimeError(inst, "memset 地址必须是指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint64_t addr = static_cast<uint64_t>(
              std::trunc(std::get<double>(addrVal)));
          const int size = inst.a;
          if (size > 0) {
            if (!memCheck(inst, addr, static_cast<std::size_t>(size))) {
              return InterpretResult::RUNTIME_ERROR;
            }
            std::memset(memory_.data() + addr, 0, static_cast<std::size_t>(size));
          }
          break;
        }
        case OpCode::C_COPY: {
          const Value srcVal = pop();
          const Value destVal = pop();
          if (!isNumber(srcVal) || !isNumber(destVal)) {
            runtimeError(inst, "内存拷贝地址必须是指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint64_t src = static_cast<uint64_t>(
              std::trunc(std::get<double>(srcVal)));
          const uint64_t dest = static_cast<uint64_t>(
              std::trunc(std::get<double>(destVal)));
          const int size = inst.a;
          if (size > 0) {
            if (!memCheck(inst, src, static_cast<std::size_t>(size)) ||
                !memCheck(inst, dest, static_cast<std::size_t>(size))) {
              return InterpretResult::RUNTIME_ERROR;
            }
            std::memmove(memory_.data() + dest, memory_.data() + src,
                         static_cast<std::size_t>(size));
          }
          push(makeNumber(static_cast<double>(dest)));
          break;
        }
        case OpCode::C_PADDR: {
          const Value ptrVal = pop();
          if (!isNumber(ptrVal)) {
            runtimeError(inst, "地址偏移需要指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const int64_t addr =
              static_cast<int64_t>(std::trunc(std::get<double>(ptrVal)));
          push(makeNumber(static_cast<double>(
              static_cast<uint64_t>(addr + inst.a))));
          break;
        }
        case OpCode::C_PADD:
        case OpCode::C_PSUB: {
          const Value offVal = pop();
          const Value ptrVal = pop();
          double off = 0.0;
          if (isNumber(offVal)) {
            off = std::get<double>(offVal);
          } else if (isBool(offVal)) {
            off = std::get<bool>(offVal) ? 1.0 : 0.0;
          } else {
            runtimeError(inst, "指针偏移量必须是整数");
            return InterpretResult::RUNTIME_ERROR;
          }
          if (!isNumber(ptrVal)) {
            runtimeError(inst, "指针算术需要指针操作数");
            return InterpretResult::RUNTIME_ERROR;
          }
          const int64_t base =
              static_cast<int64_t>(std::trunc(std::get<double>(ptrVal)));
          const int64_t idx = static_cast<int64_t>(std::trunc(off));
          const int64_t delta = idx * static_cast<int64_t>(inst.a);
          const int64_t res =
              inst.op == OpCode::C_PADD ? base + delta : base - delta;
          push(makeNumber(static_cast<double>(static_cast<uint64_t>(res))));
          break;
        }
        case OpCode::C_PDIFF: {
          const Value bVal = pop();
          const Value aVal = pop();
          if (!isNumber(aVal) || !isNumber(bVal)) {
            runtimeError(inst, "指针相减需要两个指针");
            return InterpretResult::RUNTIME_ERROR;
          }
          const int64_t a =
              static_cast<int64_t>(std::trunc(std::get<double>(aVal)));
          const int64_t b =
              static_cast<int64_t>(std::trunc(std::get<double>(bVal)));
          const int64_t sz = inst.a > 0 ? inst.a : 1;
          push(makeNumber(static_cast<double>((a - b) / sz)));
          break;
        }
        case OpCode::C_INCDEC: {
          const Value addrVal = pop();
          if (!isNumber(addrVal)) {
            runtimeError(inst, "++/-- 需要左值地址");
            return InterpretResult::RUNTIME_ERROR;
          }
          const uint64_t addr = static_cast<uint64_t>(
              std::trunc(std::get<double>(addrVal)));
          const CTypeKind kind = static_cast<CTypeKind>(inst.a);
          const int packed = inst.b;
          const int elemSize = packed >> 2;
          const bool inc = (packed & 1) != 0;
          const bool prefix = (packed & 2) != 0;
          if (kind == CTypeKind::Pointer) {
            if (!memCheck(inst, addr, 8)) return InterpretResult::RUNTIME_ERROR;
            const uint64_t old = memReadInt(addr, 8);
            const uint64_t nv = inc
                                    ? old + static_cast<uint64_t>(elemSize)
                                    : old - static_cast<uint64_t>(elemSize);
            memWriteInt(addr, nv, 8);
            push(makeNumber(static_cast<double>(prefix ? nv : old)));
            break;
          }
          if (kind == CTypeKind::Bool) {
            if (!memCheck(inst, addr, 1)) return InterpretResult::RUNTIME_ERROR;
            const bool old = memory_[static_cast<std::size_t>(addr)] != 0;
            const bool nv = inc;
            memory_[static_cast<std::size_t>(addr)] = nv ? 1 : 0;
            push(makeBool(prefix ? nv : old));
            break;
          }
          if (cIsInteger(kind) || cIsFloat(kind)) {
            bool ok = true;
            const double old = loadNumberScalar(inst, addr, kind, ok);
            if (!ok) return InterpretResult::RUNTIME_ERROR;
            double nv = old + (inc ? 1.0 : -1.0);
            if (kind == CTypeKind::Float) {
              nv = static_cast<double>(static_cast<float>(nv));
            } else if (kind != CTypeKind::Double &&
                       kind != CTypeKind::LongDouble) {
              nv = cNormalizeInt(nv, kind);
            }
            if (!storeNumberScalar(inst, addr, kind, nv)) {
              return InterpretResult::RUNTIME_ERROR;
            }
            push(makeNumber(prefix ? nv : old));
            break;
          }
          runtimeError(inst, "++/-- 不支持该类型");
          return InterpretResult::RUNTIME_ERROR;
        }
        case OpCode::C_STR: {
          const std::string& s =
              std::get<std::string>(chunk.constants[static_cast<std::size_t>(inst.a)]);
          auto it = strAddrs_.find(s);
          uint64_t addr = 0;
          if (it == strAddrs_.end()) {
            addr = allocMem(s.size() + 1);
            std::memcpy(memory_.data() + addr, s.c_str(), s.size() + 1);
            strAddrs_[s] = addr;
          } else {
            addr = it->second;
          }
          push(makeNumber(static_cast<double>(addr)));
          break;
        }
        case OpCode::DUP:
          push(stack_.back());
          break;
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

  // ---------- C 线性内存模型 ----------

  uint64_t allocMem(std::size_t size) {
    const std::size_t aligned = (size + 7) & ~std::size_t(7);
    if (memTop_ + aligned > memory_.size()) {
      memory_.resize(memTop_ + aligned + 4096, 0);
    }
    const uint64_t addr = memTop_;
    if (aligned > 0) {
      std::memset(memory_.data() + addr, 0, aligned);
    }
    memTop_ += aligned;
    return addr;
  }

  bool memCheck(const Instruction& inst, uint64_t addr, std::size_t len) {
    if (addr == 0 && len > 0) {
      runtimeError(inst, "空指针访问");
      return false;
    }
    if (len > memory_.size() || addr > memory_.size() - len) {
      runtimeError(inst, "非法内存访问");
      return false;
    }
    return true;
  }

  uint64_t memReadInt(uint64_t addr, int bytes) const {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) {
      v |= static_cast<uint64_t>(memory_[static_cast<std::size_t>(addr) +
                                         static_cast<std::size_t>(i)])
           << (8 * i);
    }
    return v;
  }

  void memWriteInt(uint64_t addr, uint64_t bits, int bytes) {
    for (int i = 0; i < bytes; ++i) {
      memory_[static_cast<std::size_t>(addr) + static_cast<std::size_t>(i)] =
          static_cast<uint8_t>((bits >> (8 * i)) & 0xffu);
    }
  }

  bool readCString(uint64_t addr, std::string& out) const {
    out.clear();
    if (addr == 0) {
      out = "(null)";
      return true;
    }
    if (addr >= memory_.size()) return false;
    std::size_t i = static_cast<std::size_t>(addr);
    while (i < memory_.size() && memory_[i] != 0) {
      out.push_back(static_cast<char>(memory_[i++]));
    }
    return true;
  }

  double loadNumberScalar(const Instruction& inst, uint64_t addr,
                          CTypeKind kind, bool& ok) {
    ok = true;
    if (cIsInteger(kind) && kind != CTypeKind::Bool) {
      const int bytes = cTypeBits(kind) / 8 > 0 ? cTypeBits(kind) / 8 : 1;
      if (!memCheck(inst, addr, static_cast<std::size_t>(bytes))) {
        ok = false;
        return 0.0;
      }
      return cFromBits(memReadInt(addr, bytes), kind);
    }
    if (kind == CTypeKind::Float) {
      if (!memCheck(inst, addr, 4)) {
        ok = false;
        return 0.0;
      }
      const uint32_t bits = static_cast<uint32_t>(memReadInt(addr, 4));
      float f = 0.0f;
      std::memcpy(&f, &bits, 4);
      return static_cast<double>(f);
    }
    if (kind == CTypeKind::Double || kind == CTypeKind::LongDouble) {
      if (!memCheck(inst, addr, 8)) {
        ok = false;
        return 0.0;
      }
      const uint64_t bits = memReadInt(addr, 8);
      double d = 0.0;
      std::memcpy(&d, &bits, 8);
      return d;
    }
    ok = false;
    return 0.0;
  }

  bool storeNumberScalar(const Instruction& inst, uint64_t addr, CTypeKind kind,
                         double d) {
    if (cIsInteger(kind) && kind != CTypeKind::Bool) {
      const int bytes = cTypeBits(kind) / 8 > 0 ? cTypeBits(kind) / 8 : 1;
      if (!memCheck(inst, addr, static_cast<std::size_t>(bytes))) return false;
      memWriteInt(addr, cToBits(d, kind), bytes);
      return true;
    }
    if (kind == CTypeKind::Float) {
      if (!memCheck(inst, addr, 4)) return false;
      const float f = static_cast<float>(d);
      uint32_t bits = 0;
      std::memcpy(&bits, &f, 4);
      memWriteInt(addr, bits, 4);
      return true;
    }
    if (kind == CTypeKind::Double || kind == CTypeKind::LongDouble) {
      if (!memCheck(inst, addr, 8)) return false;
      uint64_t bits = 0;
      std::memcpy(&bits, &d, 8);
      memWriteInt(addr, bits, 8);
      return true;
    }
    runtimeError(inst, "不支持写入该标量类型");
    return false;
  }

  bool castCValue(const Instruction& inst, const Value& v, CTypeKind from,
                  CTypeKind to, Value& out) {
    if (to == CTypeKind::Unknown) {
      out = v;
      return true;
    }
    if (to == CTypeKind::Void) {
      out = makeNil();
      return true;
    }
    auto numericValue = [&](double& d) -> bool {
      if (from == CTypeKind::Pointer) {
        if (!isNumber(v)) return false;
        d = std::trunc(std::get<double>(v));
        return true;
      }
      if (isNumber(v)) {
        d = std::get<double>(v);
        return true;
      }
      if (isBool(v)) {
        d = std::get<bool>(v) ? 1.0 : 0.0;
        return true;
      }
      if (isNil(v)) {
        d = 0.0;
        return true;
      }
      return false;
    };
    if (to == CTypeKind::Pointer) {
      if (from == CTypeKind::Pointer) {
        if (!isNumber(v)) {
          runtimeError(inst, "无效的指针值");
          return false;
        }
        out = v;
        return true;
      }
      double d = 0.0;
      if (!numericValue(d)) {
        runtimeError(inst, "无法转换为指针类型");
        return false;
      }
      out = makeNumber(std::trunc(d));
      return true;
    }
    if (to == CTypeKind::Bool) {
      if (from == CTypeKind::Pointer) {
        if (!isNumber(v)) {
          runtimeError(inst, "无效的指针值");
          return false;
        }
        out = makeBool(std::trunc(std::get<double>(v)) != 0.0);
        return true;
      }
      if (isBool(v)) {
        out = v;
        return true;
      }
      if (isNumber(v)) {
        out = makeBool(std::get<double>(v) != 0.0);
        return true;
      }
      if (isNil(v)) {
        out = makeBool(false);
        return true;
      }
      runtimeError(inst, "无法转换为 bool");
      return false;
    }
    double d = 0.0;
    if (!numericValue(d)) {
      runtimeError(inst, "无法把非数值转换为 C 数值类型");
      return false;
    }
    if (to == CTypeKind::Float) {
      out = makeNumber(static_cast<double>(static_cast<float>(d)));
      return true;
    }
    if (to == CTypeKind::Double || to == CTypeKind::LongDouble) {
      out = makeNumber(d);
      return true;
    }
    if (cIsInteger(to)) {
      out = makeNumber(cNormalizeInt(d, to));
      return true;
    }
    out = v;
    return true;
  }

  bool formatPrintf(const Instruction& inst, const std::string& fmt,
                    const std::vector<Value>& args, std::string& out,
                    std::string& err) {
    (void)inst;
    std::size_t argIndex = 0;
    std::size_t i = 0;
    while (i < fmt.size()) {
      if (fmt[i] != '%') {
        out.push_back(fmt[i++]);
        continue;
      }
      if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
        out.push_back('%');
        i += 2;
        continue;
      }
      std::size_t j = i + 1;
      std::string spec = "%";
      while (j < fmt.size() &&
             (fmt[j] == '-' || fmt[j] == '+' || fmt[j] == ' ' ||
              fmt[j] == '#' || fmt[j] == '0')) {
        spec.push_back(fmt[j++]);
      }
      if (j < fmt.size() && fmt[j] == '*') {
        err = "printf 不支持动态宽度 *";
        return false;
      }
      while (j < fmt.size() && std::isdigit(static_cast<unsigned char>(fmt[j]))) {
        spec.push_back(fmt[j++]);
      }
      if (j < fmt.size() && fmt[j] == '.') {
        spec.push_back(fmt[j++]);
        if (j < fmt.size() && fmt[j] == '*') {
          err = "printf 不支持动态精度 *";
          return false;
        }
        while (j < fmt.size() &&
               std::isdigit(static_cast<unsigned char>(fmt[j]))) {
          spec.push_back(fmt[j++]);
        }
      }
      while (j < fmt.size() &&
             (fmt[j] == 'h' || fmt[j] == 'l' || fmt[j] == 'j' ||
              fmt[j] == 'z' || fmt[j] == 't' || fmt[j] == 'L')) {
        ++j;  // 忽略长度修饰符，按值的实际类型格式化
      }
      if (j >= fmt.size()) {
        err = "printf 格式串不完整";
        return false;
      }
      const char conv = fmt[j++];
      if (argIndex >= args.size()) {
        err = "printf 参数个数不足";
        return false;
      }
      const Value& arg = args[argIndex++];

      auto argNumber = [&](double& value) -> bool {
        if (isNumber(arg)) {
          value = std::get<double>(arg);
          return true;
        }
        if (isBool(arg)) {
          value = std::get<bool>(arg) ? 1.0 : 0.0;
          return true;
        }
        return false;
      };

      switch (conv) {
        case 'd':
        case 'i': {
          double dv = 0.0;
          if (!argNumber(dv)) {
            err = "printf %d 需要 number";
            return false;
          }
          const long long v = static_cast<long long>(std::trunc(dv));
          out += formatWith(spec + "lld", v);
          break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
          double dv = 0.0;
          if (!argNumber(dv)) {
            err = std::string("printf %") + conv + " 需要 number";
            return false;
          }
          const unsigned long long v =
              static_cast<unsigned long long>(
                  static_cast<long long>(std::trunc(dv)));
          out += formatWith(spec + "ll" + conv, v);
          break;
        }
        case 'f':
        case 'F':
        case 'e':
        case 'E':
        case 'g':
        case 'G':
        case 'a':
        case 'A': {
          double dv = 0.0;
          if (!argNumber(dv)) {
            err = std::string("printf %") + conv + " 需要 number";
            return false;
          }
          out += formatWith(spec + conv, dv);
          break;
        }
        case 's': {
          std::string text;
          if (module_.isC) {
            if (!isNumber(arg)) {
              err = "printf %s 需要 char* 指针";
              return false;
            }
            const uint64_t addr = static_cast<uint64_t>(
                std::trunc(std::get<double>(arg)));
            if (!readCString(addr, text)) {
              err = "printf %s 指针无效";
              return false;
            }
          } else if (isString(arg)) {
            text = std::get<std::string>(arg);
          } else if (isBool(arg)) {
            text = std::get<bool>(arg) ? "true" : "false";
          } else if (isNil(arg)) {
            text = "nil";
          } else {
            text = toString(arg);
          }
          out += formatWith(spec + "s", text.c_str());
          break;
        }
        case 'p': {
          unsigned long long addr = 0;
          if (isNumber(arg)) {
            addr = static_cast<unsigned long long>(
                std::trunc(std::get<double>(arg)));
          } else if (isBool(arg)) {
            addr = std::get<bool>(arg) ? 1ULL : 0ULL;
          } else {
            err = "printf %p 需要指针";
            return false;
          }
          out += "0x";
          out += formatWith(spec + "llx", addr);
          break;
        }
        case 'c': {
          char ch = '\0';
          if (isNumber(arg)) {
            ch = static_cast<char>(static_cast<int>(std::trunc(std::get<double>(arg))));
          } else if (isString(arg) && !std::get<std::string>(arg).empty()) {
            ch = std::get<std::string>(arg)[0];
          } else {
            err = "printf %c 需要 number 或非空 string";
            return false;
          }
          out += formatWith(spec + "c", ch);
          break;
        }
        default:
          err = std::string("printf 不支持格式 %") + conv;
          return false;
      }
      i = j;
    }
    return true;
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
  std::vector<uint8_t> memory_;
  uint64_t memTop_ = 8;
  uint64_t globalMemBase_ = 0;
  std::unordered_map<std::string, uint64_t> strAddrs_;
};

}  // namespace

InterpretResult run(const Module& module, DiagnosticSink& diags) {
  VM vm(module, diags);
  return vm.run();
}

}  // namespace mini
