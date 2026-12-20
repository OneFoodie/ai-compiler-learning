#include "mini/chunk.h"

#include <cstddef>
#include <iomanip>
#include <sstream>

namespace mini {

const char* opCodeName(OpCode op) {
  switch (op) {
    case OpCode::CONSTANT: return "CONSTANT";
    case OpCode::NIL: return "NIL";
    case OpCode::TRUE: return "TRUE";
    case OpCode::FALSE: return "FALSE";
    case OpCode::GET_LOCAL: return "GET_LOCAL";
    case OpCode::SET_LOCAL: return "SET_LOCAL";
    case OpCode::GET_GLOBAL: return "GET_GLOBAL";
    case OpCode::SET_GLOBAL: return "SET_GLOBAL";
    case OpCode::ADD: return "ADD";
    case OpCode::SUBTRACT: return "SUBTRACT";
    case OpCode::MULTIPLY: return "MULTIPLY";
    case OpCode::DIVIDE: return "DIVIDE";
    case OpCode::MODULO: return "MODULO";
    case OpCode::NEGATE: return "NEGATE";
    case OpCode::NOT: return "NOT";
    case OpCode::BITWISE_NOT: return "BITWISE_NOT";
    case OpCode::EQUAL: return "EQUAL";
    case OpCode::GREATER: return "GREATER";
    case OpCode::GREATER_EQUAL: return "GREATER_EQUAL";
    case OpCode::LESS: return "LESS";
    case OpCode::LESS_EQUAL: return "LESS_EQUAL";
    case OpCode::BITWISE_AND: return "BITWISE_AND";
    case OpCode::BITWISE_OR: return "BITWISE_OR";
    case OpCode::BITWISE_XOR: return "BITWISE_XOR";
    case OpCode::SHIFT_LEFT: return "SHIFT_LEFT";
    case OpCode::SHIFT_RIGHT: return "SHIFT_RIGHT";
    case OpCode::JUMP: return "JUMP";
    case OpCode::JUMP_IF_FALSE: return "JUMP_IF_FALSE";
    case OpCode::CALL: return "CALL";
    case OpCode::RETURN: return "RETURN";
    case OpCode::PRINT: return "PRINT";
    case OpCode::PRINTF: return "PRINTF";
    case OpCode::C_CAST: return "C_CAST";
    case OpCode::C_TRUTHY: return "C_TRUTHY";
    case OpCode::C_IADD: return "C_IADD";
    case OpCode::C_ISUB: return "C_ISUB";
    case OpCode::C_IMUL: return "C_IMUL";
    case OpCode::C_IDIV: return "C_IDIV";
    case OpCode::C_IMOD: return "C_IMOD";
    case OpCode::C_IAND: return "C_IAND";
    case OpCode::C_IOR: return "C_IOR";
    case OpCode::C_IXOR: return "C_IXOR";
    case OpCode::C_ISHL: return "C_ISHL";
    case OpCode::C_ISHR: return "C_ISHR";
    case OpCode::C_INEG: return "C_INEG";
    case OpCode::C_INOT: return "C_INOT";
    case OpCode::C_ICMP: return "C_ICMP";
    case OpCode::C_ENTER_GLOBALS: return "C_ENTER_GLOBALS";
    case OpCode::C_GLOBAL_ADDR: return "C_GLOBAL_ADDR";
    case OpCode::C_ENTER_FRAME: return "C_ENTER_FRAME";
    case OpCode::C_LEAVE_FRAME: return "C_LEAVE_FRAME";
    case OpCode::C_LOCAL_ADDR: return "C_LOCAL_ADDR";
    case OpCode::C_LOAD: return "C_LOAD";
    case OpCode::C_STORE: return "C_STORE";
    case OpCode::C_MEMZERO: return "C_MEMZERO";
    case OpCode::C_COPY: return "C_COPY";
    case OpCode::C_PADDR: return "C_PADDR";
    case OpCode::C_PADD: return "C_PADD";
    case OpCode::C_PSUB: return "C_PSUB";
    case OpCode::C_PDIFF: return "C_PDIFF";
    case OpCode::C_INCDEC: return "C_INCDEC";
    case OpCode::C_STR: return "C_STR";
    case OpCode::DUP: return "DUP";
    case OpCode::POP: return "POP";
    default: return "UNKNOWN";
  }
}

int Chunk::addConstant(Value v) {
  constants.push_back(std::move(v));
  return static_cast<int>(constants.size()) - 1;
}

int Chunk::emit(OpCode op, int line, int col, int a, int b) {
  Instruction inst;
  inst.op = op;
  inst.a = a;
  inst.b = b;
  inst.line = line;
  inst.col = col;
  code.push_back(inst);
  return static_cast<int>(code.size()) - 1;
}

namespace {

void disassembleChunk(std::ostringstream& out, const Chunk& chunk,
                      const Module& module, const std::string& title) {
  out << "== " << title << " ==\n";
  for (std::size_t i = 0; i < chunk.code.size(); ++i) {
    const Instruction& inst = chunk.code[i];
    std::ostringstream index;
    index << std::setw(4) << std::setfill('0') << i;
    out << index.str() << " " << opCodeName(inst.op);

    switch (inst.op) {
      case OpCode::CONSTANT:
        out << " " << inst.a;
        if (inst.a >= 0 &&
            inst.a < static_cast<int>(chunk.constants.size())) {
          out << " ; "
              << toString(chunk.constants[static_cast<std::size_t>(inst.a)]);
        }
        break;
      case OpCode::GET_LOCAL:
      case OpCode::SET_LOCAL:
      case OpCode::JUMP:
      case OpCode::JUMP_IF_FALSE:
        out << " " << inst.a;
        break;
      case OpCode::GET_GLOBAL:
      case OpCode::SET_GLOBAL:
        out << " " << inst.a;
        if (inst.a >= 0 && inst.a < static_cast<int>(module.globals.size())) {
          out << " ; " << module.globals[static_cast<std::size_t>(inst.a)];
        }
        break;
      case OpCode::CALL:
        out << " " << inst.a << " " << inst.b;
        if (inst.a >= 0 && inst.a < static_cast<int>(module.functions.size())) {
          out << " ; "
              << module.functions[static_cast<std::size_t>(inst.a)].name;
        }
        break;
      case OpCode::PRINTF:
        out << " " << inst.b;
        break;
      case OpCode::C_CAST:
        out << " " << inst.a << " " << inst.b;
        break;
      case OpCode::C_TRUTHY:
      case OpCode::C_IADD:
      case OpCode::C_ISUB:
      case OpCode::C_IMUL:
      case OpCode::C_IDIV:
      case OpCode::C_IMOD:
      case OpCode::C_IAND:
      case OpCode::C_IOR:
      case OpCode::C_IXOR:
      case OpCode::C_ISHL:
      case OpCode::C_ISHR:
      case OpCode::C_INEG:
      case OpCode::C_INOT:
      case OpCode::C_ENTER_GLOBALS:
      case OpCode::C_GLOBAL_ADDR:
      case OpCode::C_ENTER_FRAME:
      case OpCode::C_LOCAL_ADDR:
      case OpCode::C_LOAD:
      case OpCode::C_STORE:
      case OpCode::C_MEMZERO:
      case OpCode::C_COPY:
      case OpCode::C_PADDR:
      case OpCode::C_PADD:
      case OpCode::C_PSUB:
      case OpCode::C_PDIFF:
      case OpCode::C_STR:
        out << " " << inst.a;
        break;
      case OpCode::C_INCDEC:
      case OpCode::C_ICMP:
        out << " " << inst.a << " " << inst.b;
        break;
      default:
        break;
    }
    out << " @ " << inst.line << ":" << inst.col << "\n";
  }
}

}  // namespace

std::string disassemble(const Module& module) {
  std::ostringstream out;
  disassembleChunk(out, module.main, module, "main");
  for (const auto& fn : module.functions) {
    disassembleChunk(out, fn.chunk, module, "fn " + fn.name);
  }
  return out.str();
}

}  // namespace mini
