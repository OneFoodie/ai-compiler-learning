#include "mini/x64_codegen.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace mini {

namespace {

constexpr uint64_t kNil = 0x7FF8000000000000ULL;
constexpr uint64_t kFalse = 0x7FF8000000000001ULL;
constexpr uint64_t kTrue = 0x7FF8000000000002ULL;

std::string hex64(uint64_t v) {
  char buf[32];
  std::snprintf(buf, sizeof(buf), "0x%016llx",
                static_cast<unsigned long long>(v));
  return std::string(buf);
}

uint64_t doubleBits(double d) {
  uint64_t u = 0;
  std::memcpy(&u, &d, sizeof(u));
  return u;
}

void emitPushRax(std::ostringstream& out) {
  out << "  mov qword ptr [r15], rax\n";
  out << "  add r15, 8\n";
}

void emitBinaryCall(std::ostringstream& out, const char* helper,
                    const Instruction& inst) {
  out << "  mov rcx, qword ptr [r15 - 16]\n";
  out << "  mov rdx, qword ptr [r15 - 8]\n";
  out << "  mov r8d, " << inst.line << "\n";
  out << "  mov r9d, " << inst.col << "\n";
  out << "  call " << helper << "\n";
  out << "  sub r15, 8\n";
  out << "  mov qword ptr [r15 - 8], rax\n";
}

void emitUnaryCall(std::ostringstream& out, const char* helper,
                   const Instruction& inst) {
  out << "  mov rcx, qword ptr [r15 - 8]\n";
  out << "  mov edx, " << inst.line << "\n";
  out << "  mov r8d, " << inst.col << "\n";
  out << "  call " << helper << "\n";
  out << "  mov qword ptr [r15 - 8], rax\n";
}

}  // namespace

std::string generateX64Assembly(const Module& module) {
  std::ostringstream text;
  std::ostringstream rodata;
  std::vector<std::string> stringLabels;

  auto addStringLiteral = [&](const std::string& s) -> std::string {
    const std::string label = ".Lmini_str_" + std::to_string(stringLabels.size());
    stringLabels.push_back(label);
    rodata << label << ":\n";
    rodata << "  .byte ";
    for (unsigned char c : s) {
      rodata << static_cast<unsigned>(c) << ", ";
    }
    rodata << "0\n";
    return label;
  };

  auto emitConst = [&](const Value& v) {
    if (const auto* n = std::get_if<double>(&v)) {
      text << "  movabs rax, " << hex64(doubleBits(*n)) << "\n";
      emitPushRax(text);
    } else if (const auto* b = std::get_if<bool>(&v)) {
      text << "  movabs rax, " << hex64(*b ? kTrue : kFalse) << "\n";
      emitPushRax(text);
    } else if (const auto* s = std::get_if<std::string>(&v)) {
      const std::string label = addStringLiteral(*s);
      text << "  lea rcx, [rip + " << label << "]\n";
      text << "  call mini_rt_str_lit\n";
      emitPushRax(text);
    } else {
      text << "  movabs rax, " << hex64(kNil) << "\n";
      emitPushRax(text);
    }
  };

  auto emitChunk = [&](const Chunk& chunk, const std::string& tag,
                       bool isMain) {
    for (std::size_t pc = 0; pc < chunk.code.size(); ++pc) {
      const Instruction& inst = chunk.code[pc];
      text << ".L" << tag << "_" << pc << ":\n";
      const std::string errLabel =
          ".L" + tag + "_jt_" + std::to_string(pc);
      const std::string trueLabel =
          ".L" + tag + "_jok_" + std::to_string(pc);
      const std::string slowLabel =
          ".L" + tag + "_slow_" + std::to_string(pc);
      const std::string doneLabel =
          ".L" + tag + "_done_" + std::to_string(pc);

      // 数值二元快路径：r10/r11 保存操作数，非数值（NaN-box 哨兵）跳到慢路径 helper。
      auto emitNumPairCheck = [&]() {
        text << "  mov r10, qword ptr [r15 - 16]\n";
        text << "  mov r11, qword ptr [r15 - 8]\n";
        text << "  movabs r9, " << hex64(0x7FF8000000000000ULL) << "\n";
        text << "  mov rax, r10\n";
        text << "  and rax, r9\n";
        text << "  cmp rax, r9\n";
        text << "  je " << slowLabel << "\n";
        text << "  mov rax, r11\n";
        text << "  and rax, r9\n";
        text << "  cmp rax, r9\n";
        text << "  je " << slowLabel << "\n";
      };

      auto emitBoxBoolFromAl = [&]() {
        text << "  test al, al\n";
        text << "  movabs rcx, " << hex64(kFalse) << "\n";
        text << "  movabs rdx, " << hex64(kTrue) << "\n";
        text << "  cmovne rcx, rdx\n";
        text << "  mov rax, rcx\n";
      };

      auto emitFloatBinary = [&](const char* helper, const char* sseOp,
                                 bool checkZero) {
        emitNumPairCheck();
        text << "  movq xmm0, r10\n";
        text << "  movq xmm1, r11\n";
        if (checkZero) {
          text << "  xorpd xmm2, xmm2\n";
          text << "  ucomisd xmm1, xmm2\n";
          text << "  je " << slowLabel << "\n";
        }
        text << "  " << sseOp << " xmm0, xmm1\n";
        text << "  movq rax, xmm0\n";
        text << "  sub r15, 8\n";
        text << "  mov qword ptr [r15 - 8], rax\n";
        text << "  jmp " << doneLabel << "\n";
        text << slowLabel << ":\n";
        emitBinaryCall(text, helper, inst);
        text << doneLabel << ":\n";
      };

      auto emitFloatCompare = [&](const char* helper, bool swapOperands,
                                  const char* setcc) {
        emitNumPairCheck();
        text << "  movq xmm0, r10\n";
        text << "  movq xmm1, r11\n";
        if (swapOperands) {
          text << "  ucomisd xmm1, xmm0\n";
        } else {
          text << "  ucomisd xmm0, xmm1\n";
        }
        text << "  " << setcc << " al\n";
        emitBoxBoolFromAl();
        text << "  sub r15, 8\n";
        text << "  mov qword ptr [r15 - 8], rax\n";
        text << "  jmp " << doneLabel << "\n";
        text << slowLabel << ":\n";
        emitBinaryCall(text, helper, inst);
        text << doneLabel << ":\n";
      };

      auto emitBitwiseBinary = [&](const char* helper, const char* aluOp,
                                   bool isShift) {
        emitNumPairCheck();
        text << "  movq xmm0, r10\n";
        text << "  cvttsd2si rax, xmm0\n";
        text << "  mov rcx, 2147483647\n";
        text << "  cmp rax, rcx\n";
        text << "  jg " << slowLabel << "\n";
        text << "  mov rcx, -2147483648\n";
        text << "  cmp rax, rcx\n";
        text << "  jl " << slowLabel << "\n";
        text << "  movq xmm1, r11\n";
        text << "  cvttsd2si rdx, xmm1\n";
        text << "  mov rcx, 2147483647\n";
        text << "  cmp rdx, rcx\n";
        text << "  jg " << slowLabel << "\n";
        text << "  mov rcx, -2147483648\n";
        text << "  cmp rdx, rcx\n";
        text << "  jl " << slowLabel << "\n";
        if (isShift) {
          text << "  mov ecx, edx\n";
          text << "  and ecx, 31\n";
          text << "  " << aluOp << " eax, cl\n";
        } else {
          text << "  " << aluOp << " eax, edx\n";
        }
        text << "  cvtsi2sd xmm0, eax\n";
        text << "  movq rax, xmm0\n";
        text << "  sub r15, 8\n";
        text << "  mov qword ptr [r15 - 8], rax\n";
        text << "  jmp " << doneLabel << "\n";
        text << slowLabel << ":\n";
        emitBinaryCall(text, helper, inst);
        text << doneLabel << ":\n";
      };

      switch (inst.op) {
        case OpCode::CONSTANT:
          emitConst(chunk.constants[static_cast<std::size_t>(inst.a)]);
          break;
        case OpCode::NIL:
          text << "  movabs rax, " << hex64(kNil) << "\n";
          emitPushRax(text);
          break;
        case OpCode::TRUE:
          text << "  movabs rax, " << hex64(kTrue) << "\n";
          emitPushRax(text);
          break;
        case OpCode::FALSE:
          text << "  movabs rax, " << hex64(kFalse) << "\n";
          emitPushRax(text);
          break;
        case OpCode::GET_LOCAL: {
          const int off = inst.a * 8;
          text << "  mov rax, qword ptr [r14 + " << off << "]\n";
          emitPushRax(text);
          break;
        }
        case OpCode::SET_LOCAL: {
          const int off = inst.a * 8;
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  mov qword ptr [r14 + " << off << "], rax\n";
          break;
        }
        case OpCode::GET_GLOBAL: {
          const int off = inst.a * 8;
          text << "  lea rcx, [rip + mini_globals]\n";
          text << "  mov rax, qword ptr [rcx + " << off << "]\n";
          emitPushRax(text);
          break;
        }
        case OpCode::SET_GLOBAL: {
          const int off = inst.a * 8;
          text << "  lea rcx, [rip + mini_globals]\n";
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  mov qword ptr [rcx + " << off << "], rax\n";
          break;
        }
        case OpCode::ADD:
          emitFloatBinary("mini_rt_add", "addsd", false);
          break;
        case OpCode::SUBTRACT:
          emitFloatBinary("mini_rt_sub", "subsd", false);
          break;
        case OpCode::MULTIPLY:
          emitFloatBinary("mini_rt_mul", "mulsd", false);
          break;
        case OpCode::DIVIDE:
          emitFloatBinary("mini_rt_div", "divsd", true);
          break;
        case OpCode::MODULO:
          emitBinaryCall(text, "mini_rt_mod", inst);
          break;
        case OpCode::NEGATE:
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  movabs r9, " << hex64(0x7FF8000000000000ULL) << "\n";
          text << "  mov rcx, rax\n";
          text << "  and rcx, r9\n";
          text << "  cmp rcx, r9\n";
          text << "  je " << slowLabel << "\n";
          text << "  movabs rcx, 0x8000000000000000\n";
          text << "  xor rax, rcx\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          text << "  jmp " << doneLabel << "\n";
          text << slowLabel << ":\n";
          emitUnaryCall(text, "mini_rt_neg", inst);
          text << doneLabel << ":\n";
          break;
        case OpCode::NOT: {
          const std::string notTrueLabel =
              ".L" + tag + "_not_true_" + std::to_string(pc);
          const std::string notStoreLabel =
              ".L" + tag + "_not_store_" + std::to_string(pc);
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  movabs rcx, " << hex64(kFalse) << "\n";
          text << "  movabs rdx, " << hex64(kTrue) << "\n";
          text << "  cmp rax, rdx\n";
          text << "  je " << notTrueLabel << "\n";
          text << "  cmp rax, rcx\n";
          text << "  jne " << slowLabel << "\n";
          text << "  mov rax, rdx\n";
          text << "  jmp " << notStoreLabel << "\n";
          text << notTrueLabel << ":\n";
          text << "  mov rax, rcx\n";
          text << notStoreLabel << ":\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          text << "  jmp " << doneLabel << "\n";
          text << slowLabel << ":\n";
          emitUnaryCall(text, "mini_rt_not", inst);
          text << doneLabel << ":\n";
          break;
        }
        case OpCode::BITWISE_NOT:
          text << "  mov r10, qword ptr [r15 - 8]\n";
          text << "  movabs r9, " << hex64(0x7FF8000000000000ULL) << "\n";
          text << "  mov rax, r10\n";
          text << "  and rax, r9\n";
          text << "  cmp rax, r9\n";
          text << "  je " << slowLabel << "\n";
          text << "  movq xmm0, r10\n";
          text << "  cvttsd2si rax, xmm0\n";
          text << "  mov rcx, 2147483647\n";
          text << "  cmp rax, rcx\n";
          text << "  jg " << slowLabel << "\n";
          text << "  mov rcx, -2147483648\n";
          text << "  cmp rax, rcx\n";
          text << "  jl " << slowLabel << "\n";
          text << "  not eax\n";
          text << "  cvtsi2sd xmm0, eax\n";
          text << "  movq rax, xmm0\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          text << "  jmp " << doneLabel << "\n";
          text << slowLabel << ":\n";
          emitUnaryCall(text, "mini_rt_bitnot", inst);
          text << doneLabel << ":\n";
          break;
        case OpCode::EQUAL:
          emitNumPairCheck();
          text << "  movq xmm0, r10\n";
          text << "  movq xmm1, r11\n";
          text << "  ucomisd xmm0, xmm1\n";
          text << "  sete al\n";
          text << "  setnp dl\n";
          text << "  and al, dl\n";
          emitBoxBoolFromAl();
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          text << "  jmp " << doneLabel << "\n";
          text << slowLabel << ":\n";
          emitBinaryCall(text, "mini_rt_equal", inst);
          text << doneLabel << ":\n";
          break;
        case OpCode::GREATER:
          emitFloatCompare("mini_rt_greater", false, "seta");
          break;
        case OpCode::GREATER_EQUAL:
          emitFloatCompare("mini_rt_greater_equal", false, "setae");
          break;
        case OpCode::LESS:
          emitFloatCompare("mini_rt_less", true, "seta");
          break;
        case OpCode::LESS_EQUAL:
          emitFloatCompare("mini_rt_less_equal", true, "setae");
          break;
        case OpCode::BITWISE_AND:
          emitBitwiseBinary("mini_rt_bitand", "and", false);
          break;
        case OpCode::BITWISE_OR:
          emitBitwiseBinary("mini_rt_bitor", "or", false);
          break;
        case OpCode::BITWISE_XOR:
          emitBitwiseBinary("mini_rt_bitxor", "xor", false);
          break;
        case OpCode::SHIFT_LEFT:
          emitBitwiseBinary("mini_rt_shl", "shl", true);
          break;
        case OpCode::SHIFT_RIGHT:
          emitBitwiseBinary("mini_rt_shr", "sar", true);
          break;
        case OpCode::JUMP:
          text << "  jmp .L" << tag << "_" << inst.a << "\n";
          break;
        case OpCode::JUMP_IF_FALSE:
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  sub r15, 8\n";
          text << "  movabs rcx, " << hex64(kTrue) << "\n";
          text << "  cmp rax, rcx\n";
          text << "  je " << trueLabel << "\n";
          text << "  movabs rcx, " << hex64(kFalse) << "\n";
          text << "  cmp rax, rcx\n";
          text << "  jne " << errLabel << "\n";
          text << "  jmp .L" << tag << "_" << inst.a << "\n";
          text << errLabel << ":\n";
          text << "  mov ecx, " << inst.line << "\n";
          text << "  mov edx, " << inst.col << "\n";
          text << "  call mini_rt_bool_error\n";
          text << trueLabel << ":\n";
          break;
        case OpCode::CALL: {
          const int fnIndex = inst.a;
          const int argc = inst.b;
          if (fnIndex < 0 ||
              static_cast<std::size_t>(fnIndex) >= module.functions.size()) {
            text << "  mov ecx, " << inst.line << "\n";
            text << "  mov edx, " << inst.col << "\n";
            text << "  call mini_rt_bad_call\n";
            break;
          }
          const Function& fn =
              module.functions[static_cast<std::size_t>(fnIndex)];
          if (argc > 0) {
            text << "  mov rax, r15\n";
            text << "  sub rax, " << argc * 8 << "\n";
          } else {
            text << "  mov rax, r15\n";
          }
          if (fn.localCount > argc) {
            text << "  movabs rcx, " << hex64(kNil) << "\n";
            for (int k = argc; k < fn.localCount; ++k) {
              text << "  mov qword ptr [rax + " << k * 8 << "], rcx\n";
            }
          }
          text << "  push r14\n";
          text << "  sub rsp, 8\n";
          text << "  mov r14, rax\n";
          if (fn.localCount > 0) {
            text << "  lea r15, [rax + " << fn.localCount * 8 << "]\n";
          } else {
            text << "  mov r15, rax\n";
          }
          text << "  call mini_fn_" << fnIndex << "\n";
          text << "  add rsp, 8\n";
          text << "  pop r14\n";
          break;
        }
        case OpCode::RETURN:
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  mov qword ptr [r14], rax\n";
          text << "  lea r15, [r14 + 8]\n";
          text << "  mov rsp, rbp\n";
          text << "  pop rbp\n";
          text << "  ret\n";
          break;
        case OpCode::PRINT:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  sub r15, 8\n";
          text << "  call mini_rt_print\n";
          break;
        case OpCode::PRINTF: {
          const int argc = inst.b;
          const int total = (argc + 1) * 8;
          text << "  mov rcx, qword ptr [r15 - " << total << "]\n";
          if (argc > 0) {
            text << "  lea rdx, [r15 - " << argc * 8 << "]\n";
          } else {
            text << "  lea rdx, [r15]\n";
          }
          text << "  mov r8d, " << argc << "\n";
          text << "  mov r9d, " << (module.isC ? 1 : 0) << "\n";
          text << "  call mini_rt_printf\n";
          text << "  sub r15, " << total << "\n";
          break;
        }
        case OpCode::C_CAST:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  mov edx, " << inst.b << "\n";
          text << "  mov r8d, " << inst.a << "\n";
          text << "  call mini_rt_c_cast\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_TRUTHY:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  call mini_rt_c_truthy\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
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
          int opId = 0;
          switch (inst.op) {
            case OpCode::C_IADD: opId = 0; break;
            case OpCode::C_ISUB: opId = 1; break;
            case OpCode::C_IMUL: opId = 2; break;
            case OpCode::C_IDIV: opId = 3; break;
            case OpCode::C_IMOD: opId = 4; break;
            case OpCode::C_IAND: opId = 5; break;
            case OpCode::C_IOR: opId = 6; break;
            case OpCode::C_IXOR: opId = 7; break;
            case OpCode::C_ISHL: opId = 8; break;
            case OpCode::C_ISHR: opId = 9; break;
            default: break;
          }
          text << "  mov r8, qword ptr [r15 - 16]\n";
          text << "  mov r9, qword ptr [r15 - 8]\n";
          text << "  mov ecx, " << opId << "\n";
          text << "  mov edx, " << inst.a << "\n";
          text << "  call mini_rt_c_ibin\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        }
        case OpCode::C_INEG:
        case OpCode::C_INOT: {
          const int opId = inst.op == OpCode::C_INEG ? 0 : 1;
          text << "  mov r8, qword ptr [r15 - 8]\n";
          text << "  mov ecx, " << opId << "\n";
          text << "  mov edx, " << inst.a << "\n";
          text << "  call mini_rt_c_iun\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        }
        case OpCode::C_ICMP:
          text << "  mov r8, qword ptr [r15 - 16]\n";
          text << "  mov r9, qword ptr [r15 - 8]\n";
          text << "  mov ecx, " << inst.a << "\n";
          text << "  mov edx, " << inst.b << "\n";
          text << "  call mini_rt_c_icmp\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_ENTER_GLOBALS:
          text << "  mov ecx, " << inst.a << "\n";
          text << "  call mini_rt_c_globals_enter\n";
          break;
        case OpCode::C_GLOBAL_ADDR:
          text << "  mov rax, qword ptr [rip + mini_c_globals_base]\n";
          if (inst.a != 0) text << "  add rax, " << inst.a << "\n";
          emitPushRax(text);
          break;
        case OpCode::C_ENTER_FRAME:
          text << "  mov ecx, " << inst.a << "\n";
          text << "  call mini_rt_c_frame_enter\n";
          text << "  mov qword ptr [rbp - 8], rax\n";
          break;
        case OpCode::C_LEAVE_FRAME:
          text << "  call mini_rt_c_frame_leave\n";
          break;
        case OpCode::C_LOCAL_ADDR:
          text << "  mov rax, qword ptr [rbp - 8]\n";
          if (inst.a != 0) text << "  add rax, " << inst.a << "\n";
          emitPushRax(text);
          break;
        case OpCode::C_LOAD:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  mov edx, " << inst.a << "\n";
          text << "  call mini_rt_c_load\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_STORE:
          text << "  mov rcx, qword ptr [r15 - 16]\n";
          text << "  mov rdx, qword ptr [r15 - 8]\n";
          text << "  mov r8d, " << inst.a << "\n";
          text << "  call mini_rt_c_store\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_MEMZERO:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  sub r15, 8\n";
          text << "  mov edx, " << inst.a << "\n";
          text << "  call mini_rt_c_memzero\n";
          break;
        case OpCode::C_COPY:
          text << "  mov rcx, qword ptr [r15 - 16]\n";
          text << "  mov rdx, qword ptr [r15 - 8]\n";
          text << "  mov r8d, " << inst.a << "\n";
          text << "  call mini_rt_c_copy\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_PADDR:
          text << "  mov rax, qword ptr [r15 - 8]\n";
          if (inst.a != 0) text << "  add rax, " << inst.a << "\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_PADD:
        case OpCode::C_PSUB:
          text << "  mov rcx, qword ptr [r15 - 16]\n";
          text << "  mov rdx, qword ptr [r15 - 8]\n";
          text << "  mov r8d, " << inst.a << "\n";
          text << "  mov r9d, " << (inst.op == OpCode::C_PSUB ? 1 : 0) << "\n";
          text << "  call mini_rt_c_padd\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_PDIFF:
          text << "  mov rcx, qword ptr [r15 - 16]\n";
          text << "  mov rdx, qword ptr [r15 - 8]\n";
          text << "  mov r8d, " << inst.a << "\n";
          text << "  call mini_rt_c_pdiff\n";
          text << "  sub r15, 8\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_INCDEC:
          text << "  mov rcx, qword ptr [r15 - 8]\n";
          text << "  mov edx, " << inst.a << "\n";
          text << "  mov r8d, " << inst.b << "\n";
          text << "  call mini_rt_c_incdec\n";
          text << "  mov qword ptr [r15 - 8], rax\n";
          break;
        case OpCode::C_STR: {
          const std::string& s =
              std::get<std::string>(chunk.constants[static_cast<std::size_t>(inst.a)]);
          const std::string label = addStringLiteral(s);
          text << "  lea rax, [rip + " << label << "]\n";
          emitPushRax(text);
          break;
        }
        case OpCode::DUP:
          text << "  mov rax, qword ptr [r15 - 8]\n";
          text << "  mov qword ptr [r15], rax\n";
          text << "  add r15, 8\n";
          break;
        case OpCode::POP:
          text << "  sub r15, 8\n";
          break;
      }
    }
    // 指令末尾标签：允许 JUMP 跳出到 chunk 末尾（例如 while 作为最后一条语句）
    text << ".L" << tag << "_" << chunk.code.size() << ":\n";
    text << "  mov rsp, rbp\n";
    text << "  pop rbp\n";
    text << "  ret\n";
    (void)isMain;
  };

  // ---------- 函数定义 ----------
  for (std::size_t i = 0; i < module.functions.size(); ++i) {
    text << "mini_fn_" << i << ":\n";
    text << "  push rbp\n";
    text << "  mov rbp, rsp\n";
    text << "  sub rsp, 48\n";
    emitChunk(module.functions[i].chunk, "fn" + std::to_string(i), false);
  }

  text << "mini_main:\n";
  text << "  push rbp\n";
  text << "  mov rbp, rsp\n";
  text << "  sub rsp, 48\n";
  emitChunk(module.main, "main", true);

  // ---------- C 入口 main：初始化 VM 栈 / 局部槽位 / 全局变量 ----------
  text << ".globl main\n";
  text << "main:\n";
  text << "  push rbp\n";
  text << "  mov rbp, rsp\n";
  text << "  push r14\n";
  text << "  push r15\n";
  text << "  sub rsp, 48\n";
  text << "  lea r14, [rip + mini_vm_stack]\n";
  text << "  mov r15, r14\n";
  if (module.localCount > 0) {
    text << "  movabs rcx, " << hex64(kNil) << "\n";
    text << "  mov eax, " << module.localCount << "\n";
    text << ".Lmini_init_loop:\n";
    text << "  test eax, eax\n";
    text << "  jz .Lmini_init_done\n";
    text << "  mov qword ptr [r15], rcx\n";
    text << "  add r15, 8\n";
    text << "  dec eax\n";
    text << "  jmp .Lmini_init_loop\n";
    text << ".Lmini_init_done:\n";
  }
  text << "  call mini_main\n";
  text << "  xor eax, eax\n";
  text << "  add rsp, 48\n";
  text << "  pop r15\n";
  text << "  pop r14\n";
  text << "  mov rsp, rbp\n";
  text << "  pop rbp\n";
  text << "  ret\n";

  // ---------- 数据段 ----------
  std::ostringstream out;
  out << "# Generated by 01-mini-compiler x64 backend (Intel syntax, Windows x64 ABI)\n";
  out << "# Value encoding: Number = raw IEEE-754 double bits\n";
  out << "#   Nil=0x7ff8000000000000 False=0x7ff8000000000001 True=0x7ff8000000000002\n";
  out << "#   String=0x7ff9<<48 | pointer\n";
  out << ".intel_syntax noprefix\n";
  out << ".text\n";
  out << text.str();

  out << "\n.data\n";
  out << ".balign 8\n";
  out << "mini_globals:\n";
  if (module.globalCount > 0) {
    for (int i = 0; i < module.globalCount; ++i)
      out << "  .quad " << hex64(kNil) << "\n";
  } else {
    out << "  .quad 0\n";
  }

  out << "\n.bss\n";
  out << ".balign 16\n";
  out << "mini_vm_stack:\n";
  out << "  .zero 524288\n";  // 65536 个 8 字节值槽

  if (!stringLabels.empty()) {
    out << "\n.section .rdata,\"dr\"\n";
    out << rodata.str();
  }
  return out.str();
}

}  // namespace mini
