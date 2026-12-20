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
  PRINTF,         // b = 参数个数；栈上依次为 format 和 args
  // ---- C 标量类型语义指令 ----
  C_CAST,         // a = 目标 CTypeKind
  C_TRUTHY,       // a = 源 CTypeKind；弹出值并压入 bool
  C_IADD,         // a = CTypeKind（整数类型）
  C_ISUB,
  C_IMUL,
  C_IDIV,
  C_IMOD,
  C_IAND,
  C_IOR,
  C_IXOR,
  C_ISHL,
  C_ISHR,
  C_INEG,
  C_INOT,
  C_ICMP,         // a = 比较码(0=,1=!=,2=<,3=<=,4=>,5=>=)，b = CTypeKind
  // ---- C 内存 / 指针 / 聚合类型指令 ----
  C_ENTER_GLOBALS,  // a = 全局区字节数；分配全局对象区
  C_GLOBAL_ADDR,    // a = 偏移；压入全局对象地址
  C_ENTER_FRAME,    // a = 字节数；分配当前函数局部对象帧
  C_LEAVE_FRAME,    // 释放当前函数局部帧
  C_LOCAL_ADDR,     // a = 偏移；压入局部对象地址
  C_LOAD,           // a = CTypeKind；弹出地址压入值
  C_STORE,          // a = CTypeKind；栈 [addr, value] -> 写入并留下 value
  C_MEMZERO,        // a = 字节数；弹出地址并清零
  C_COPY,           // a = 字节数；栈 [dest, src] -> 拷贝并留下 dest 地址
  C_PADDR,          // a = 字节偏移；栈顶地址加常量偏移
  C_PADD,           // a = 元素大小；指针 + 整数下标
  C_PSUB,           // a = 元素大小；指针 - 整数下标
  C_PDIFF,          // a = 元素大小；指针 - 指针 -> 整数
  C_INCDEC,         // a = CTypeKind，b = (元素大小<<2)|(inc<<0)|(prefix<<1)
  C_STR,            // a = 常量下标（字符串字面量 -> char* 指针）
  DUP,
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
  bool isC = false;  // C 前端：启用 C 内存模型与字符串指针语义
};

// 生成可读的反汇编文本，用于调试与 golden test
std::string disassemble(const Module& module);

}  // namespace mini
