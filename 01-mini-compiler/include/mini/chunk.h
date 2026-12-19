#pragma once

#include <string>
#include <vector>

#include "mini/value.h"

namespace mini {

enum class OpCode {
  CONSTANT,       // a = 常量下标
  NIL,
  TRUE,
  FALSE,
  GET_LOCAL,      // a = 局部槽位
  SET_LOCAL,      // a = 局部槽位；用栈顶值写入（栈顶保留）
  GET_GLOBAL,     // a = 全局下标
  SET_GLOBAL,     // a = 全局下标；用栈顶值写入（栈顶保留）
  ADD,
  SUBTRACT,
  MULTIPLY,
  DIVIDE,
  MODULO,
  NEGATE,
  NOT,
  BITWISE_NOT,
  EQUAL,
  GREATER,
  GREATER_EQUAL,
  LESS,
  LESS_EQUAL,
  BITWISE_AND,
  BITWISE_OR,
  BITWISE_XOR,
  SHIFT_LEFT,
  SHIFT_RIGHT,
  JUMP,           // a = 目标指令下标
  JUMP_IF_FALSE,  // a = 目标指令下标；弹出栈顶 bool
  CALL,           // a = 函数下标，b = 实参个数（后续里程碑使用）
  RETURN,         // 后续里程碑使用
  PRINT,
  POP
};

const char* opCodeName(OpCode op);

struct Instruction {
  OpCode op = OpCode::NIL;
  int a = 0;
  int b = 0;
  int line = 0;
  int col = 0;
};

struct Chunk {
  std::vector<Instruction> code;
  std::vector<Value> constants;

  int addConstant(Value v);
  // 返回新指令的下标，便于跳转回填
  int emit(OpCode op, int line, int col, int a = 0, int b = 0);
};

struct Function {
  std::string name;
  int arity = 0;
  int localCount = 0;
  Chunk chunk;
};

struct Module {
  std::vector<Function> functions;  // 下标即函数索引
  Chunk main;
  int globalCount = 0;
  int localCount = 0;
  std::vector<std::string> globals;
};

// 生成可读的反汇编文本，用于调试与 golden test
std::string disassemble(const Module& module);

}  // namespace mini
