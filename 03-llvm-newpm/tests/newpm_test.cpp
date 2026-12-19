#include <memory>
#include <string>

#include "llvm/AsmParser/Parser.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instruction.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/SourceMgr.h"
#include "llvm/Support/raw_ostream.h"
#include "mini_passes.h"
#include "test_framework.h"

namespace {

struct Runner {
  llvm::LLVMContext Ctx;
  std::unique_ptr<llvm::Module> M;
  mini::PassStats Stats;
  bool Ok = false;
  std::string Error;

  Runner(const std::string &IR, const std::string &Pipeline) {
    llvm::SMDiagnostic Err;
    M = llvm::parseAssemblyString(IR, Err, Ctx);
    if (!M) {
      llvm::raw_string_ostream OS(Error);
      Err.print("newpm_test", OS);
      OS.flush();
      return;
    }
    if (llvm::Error E = mini::runMiniPipeline(*M, Pipeline, &Stats)) {
      Error = llvm::toString(std::move(E));
      return;
    }
    llvm::raw_string_ostream OS(Error);
    if (llvm::verifyModule(*M, &OS)) {
      OS.flush();
      return;
    }
    Error.clear();
    Ok = true;
  }

  std::string print() const {
    std::string Out;
    llvm::raw_string_ostream OS(Out);
    M->print(OS, nullptr);
    OS.flush();
    return Out;
  }
};

bool contains(const std::string &Text, const std::string &Needle) {
  return Text.find(Needle) != std::string::npos;
}

std::size_t countLinesWith(const std::string &Text, const std::string &Needle) {
  std::size_t Count = 0;
  std::size_t Start = 0;
  while (Start <= Text.size()) {
    std::size_t End = Text.find('\n', Start);
    if (End == std::string::npos) End = Text.size();
    if (Text.substr(Start, End - Start).find(Needle) != std::string::npos)
      ++Count;
    if (End == Text.size()) break;
    Start = End + 1;
  }
  return Count;
}

// 返回包含指定 opcode 的第一个基本块名；找不到返回空串
std::string blockContainingOpcode(llvm::Function *F, unsigned Opcode) {
  if (!F) return "";
  for (llvm::BasicBlock &BB : *F) {
    for (llvm::Instruction &I : BB) {
      if (I.getOpcode() == Opcode) return BB.getName().str();
    }
  }
  return "";
}

}  // namespace

TEST(gvn_merges_dominated_duplicate_and_commutative) {
  Runner R(
      "define double @f(double %x) {\n"
      "entry:\n"
      "  %a = fadd double %x, 1.000000e+00\n"
      "  %b = fadd double 1.000000e+00, %x\n"
      "  %c = fmul double %a, %b\n"
      "  ret double %c\n"
      "}\n",
      "function(mini-gvn)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.gvnRedundant, 1u);
  const std::string IR = R.print();
  CHECK_EQ(countLinesWith(IR, "fadd"), 1u);
  CHECK_TRUE(contains(IR, "fmul double %a, %a"));
}

TEST(gvn_respects_dominance) {
  Runner R(
      "define double @f(i1 %c, double %x) {\n"
      "entry:\n"
      "  br i1 %c, label %left, label %right\n"
      "left:\n"
      "  %l = fadd double %x, 1.000000e+00\n"
      "  br label %merge\n"
      "right:\n"
      "  %r = fadd double %x, 1.000000e+00\n"
      "  br label %merge\n"
      "merge:\n"
      "  %m = phi double [ %l, %left ], [ %r, %right ]\n"
      "  ret double %m\n"
      "}\n",
      "function(mini-gvn)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.gvnRedundant, 0u);
  CHECK_EQ(countLinesWith(R.print(), "fadd"), 2u);
}

TEST(gvn_does_not_merge_different_fast_math_flags) {
  Runner R(
      "define double @g(double %x, double %y) {\n"
      "entry:\n"
      "  %a = fadd double %x, %y\n"
      "  %b = fadd fast double %x, %y\n"
      "  %c = fsub double %a, %b\n"
      "  ret double %c\n"
      "}\n",
      "function(mini-gvn)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.gvnRedundant, 0u);
  CHECK_EQ(countLinesWith(R.print(), "fadd"), 2u);
}

TEST(gvn_canonicalizes_fcmp_predicate) {
  Runner R(
      "define i1 @cmp(double %x, double %y) {\n"
      "entry:\n"
      "  %a = fcmp ogt double %x, %y\n"
      "  %b = fcmp olt double %y, %x\n"
      "  %c = and i1 %a, %b\n"
      "  ret i1 %c\n"
      "}\n",
      "function(mini-gvn)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.gvnRedundant, 1u);
  CHECK_EQ(countLinesWith(R.print(), "fcmp"), 1u);
}

TEST(fold_folds_constants_and_chain) {
  Runner R(
      "define double @fold() {\n"
      "entry:\n"
      "  %a = fadd double 1.000000e+00, 2.000000e+00\n"
      "  %b = fmul double %a, 4.000000e+00\n"
      "  ret double %b\n"
      "}\n",
      "function(mini-fold)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.folded, 2u);
  const std::string IR = R.print();
  CHECK_EQ(countLinesWith(IR, "fadd"), 0u);
  CHECK_EQ(countLinesWith(IR, "fmul"), 0u);
  CHECK_TRUE(contains(IR, "ret double"));
}

TEST(dce_removes_dead_chain_and_keeps_side_effects) {
  Runner R(
      "declare i32 @printf(ptr, ...)\n"
      "@g = global i32 0\n"
      "define i32 @dce(i32 %x) {\n"
      "entry:\n"
      "  %dead1 = add i32 %x, 1\n"
      "  %dead2 = mul i32 %dead1, 2\n"
      "  %live = add i32 %x, 3\n"
      "  store i32 %live, ptr @g\n"
      "  %c = call i32 (ptr, ...) @printf(ptr null)\n"
      "  ret i32 0\n"
      "}\n",
      "function(mini-dce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.dceRemoved, 2u);
  const std::string IR = R.print();
  CHECK_EQ(countLinesWith(IR, "mul"), 0u);
  CHECK_EQ(countLinesWith(IR, "add"), 1u);
  CHECK_EQ(countLinesWith(IR, "store"), 1u);
  CHECK_EQ(countLinesWith(IR, "call"), 1u);
}

TEST(licm_hoists_invariant_chain_into_preheader) {
  Runner R(
      "define double @licm(double %x, double %y, i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %t = fmul double %x, 3.000000e+00\n"
      "  %t2 = fadd double %t, %y\n"
      "  %acc.next = fadd double %acc, %t2\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.licmHoisted, 2u);
  llvm::Function *F = R.M->getFunction("licm");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::FMul) == "entry");
  CHECK_TRUE(contains(R.print(), "entry:"));
}

TEST(licm_inserts_dedicated_preheader_for_conditional_entry) {
  Runner R(
      "define double @cond(double %x, i1 %flag) {\n"
      "entry:\n"
      "  br i1 %flag, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %t = fmul double %x, 2.000000e+00\n"
      "  %acc.next = fadd double %acc, %t\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, 3\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  %r = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  ret double %r\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.licmHoisted, 1u);
  llvm::Function *F = R.M->getFunction("cond");
  CHECK_TRUE(F != nullptr);
  CHECK_EQ(F->size(), 4u);
  const std::string Block = blockContainingOpcode(F, llvm::Instruction::FMul);
  CHECK_TRUE(Block != "loop");
  CHECK_TRUE(Block != "entry");
  CHECK_TRUE(Block != "exit");
}

TEST(licm_hoists_load_when_no_aliasing_store_in_loop) {
  Runner R(
      "@g = global double 1.000000e+00\n"
      "@h = global double 2.000000e+00\n"
      "define double @load_hoist(i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %v = load double, ptr @g\n"
      "  store double 3.000000e+00, ptr @h\n"
      "  %acc.next = fadd double %acc, %v\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.licmHoisted, 1u);
  llvm::Function *F = R.M->getFunction("load_hoist");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::Load) == "entry");
}

TEST(licm_does_not_hoist_load_with_may_alias_store) {
  Runner R(
      "@g = global double 1.000000e+00\n"
      "define double @load_may_alias(ptr %p, i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %v = load double, ptr @g\n"
      "  store double 3.000000e+00, ptr %p\n"
      "  %acc.next = fadd double %acc, %v\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.licmHoisted, 0u);
  llvm::Function *F = R.M->getFunction("load_may_alias");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::Load) == "loop");
}

TEST(licm_hoists_nested_invariant_across_loops) {
  Runner R(
      "define double @nested(double %x, i32 %n, i32 %m) {\n"
      "entry:\n"
      "  br label %outer\n"
      "outer:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %inner.exit ]\n"
      "  br label %inner\n"
      "inner:\n"
      "  %j = phi i32 [ 0, %outer ], [ %j.next, %inner ]\n"
      "  %acc = phi double [ 0.000000e+00, %outer ], [ %acc.next, %inner ]\n"
      "  %t = fmul double %x, 3.000000e+00\n"
      "  %acc.next = fadd double %acc, %t\n"
      "  %j.next = add i32 %j, 1\n"
      "  %c1 = icmp slt i32 %j.next, %m\n"
      "  br i1 %c1, label %inner, label %inner.exit\n"
      "inner.exit:\n"
      "  %i.next = add i32 %i, 1\n"
      "  %c2 = icmp slt i32 %i.next, %n\n"
      "  br i1 %c2, label %outer, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  // 同一条 fmul 先提到内层 preheader，再提到外层 preheader，计 2 次外提
  CHECK_EQ(R.Stats.licmHoisted, 2u);
  llvm::Function *F = R.M->getFunction("nested");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::FMul) == "entry");
}

TEST(pipeline_integrates_gvn_licm_fold_dce) {
  Runner R(
      "define double @work(double %x, i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %k1 = fmul double %x, 2.000000e+00\n"
      "  %k2 = fmul double 2.000000e+00, %x\n"
      "  %acc.next = fadd double %acc, %k1\n"
      "  %junk = fadd double %k2, 3.000000e+00\n"
      "  %i.next = add i32 %i, 1\n"
      "  %c = icmp slt i32 %i.next, %n\n"
      "  br i1 %c, label %loop, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-gvn,mini-licm,mini-fold,mini-dce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.gvnRedundant, 1u);
  CHECK_EQ(R.Stats.licmHoisted, 2u);
  CHECK_EQ(R.Stats.dceRemoved, 1u);
  llvm::Function *F = R.M->getFunction("work");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::FMul) == "entry");
  CHECK_FALSE(contains(R.print(), "junk"));
}

TEST(pipeline_composes_with_builtin_llvm_passes) {
  Runner R(
      "define double @builtin() {\n"
      "entry:\n"
      "  %a = fadd double 1.500000e+00, 2.000000e+00\n"
      "  ret double %a\n"
      "}\n",
      "function(instcombine,mini-dce)");
  CHECK_TRUE(R.Ok);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "fadd"));
  CHECK_TRUE(contains(IR, "3.500000e+00"));
}

TEST(pipeline_rejects_unknown_pass) {
  Runner R("define void @f() {\nentry:\n  ret void\n}\n",
           "function(not-a-real-pass)");
  CHECK_FALSE(R.Ok);
  CHECK_FALSE(R.Error.empty());
}

TEST(sccp_folds_constant_chain) {
  Runner R(
      "define i32 @chain() {\n"
      "entry:\n"
      "  %a = add i32 1, 2\n"
      "  %b = mul i32 %a, 4\n"
      "  ret i32 %b\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 2u);
  CHECK_EQ(R.Stats.sccpBranches, 0u);
  const std::string IR = R.print();
  CHECK_EQ(countLinesWith(IR, "add"), 0u);
  CHECK_EQ(countLinesWith(IR, "mul"), 0u);
  CHECK_TRUE(contains(IR, "ret i32 12"));
}

TEST(sccp_prunes_constant_branch_and_phi) {
  Runner R(
      "define i32 @choose() {\n"
      "entry:\n"
      "  br i1 true, label %left, label %right\n"
      "left:\n"
      "  br label %merge\n"
      "right:\n"
      "  br label %merge\n"
      "merge:\n"
      "  %p = phi i32 [ 10, %left ], [ 20, %right ]\n"
      "  ret i32 %p\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 1u);
  CHECK_EQ(R.Stats.sccpBranches, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "br i1"));
  CHECK_FALSE(contains(IR, "phi"));
  CHECK_TRUE(contains(IR, "ret i32 10"));
}

TEST(sccp_keeps_mutable_loop_phi) {
  Runner R(
      "define i32 @loop(i32 %n) {\n"
      "entry:\n"
      "  br label %header\n"
      "header:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %header ]\n"
      "  %acc = phi i32 [ 0, %entry ], [ %acc.next, %header ]\n"
      "  %acc.next = add i32 %acc, %i\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cmp = icmp slt i32 %i.next, %n\n"
      "  br i1 %cmp, label %header, label %exit\n"
      "exit:\n"
      "  ret i32 %acc.next\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 0u);
  CHECK_EQ(R.Stats.sccpBranches, 0u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "phi i32"));
  CHECK_TRUE(contains(IR, "icmp slt"));
  CHECK_TRUE(contains(IR, "ret i32 %acc.next"));
}

TEST(sccp_folds_select_and_identical_arms) {
  Runner ConstCond(
      "define i32 @sel() {\n"
      "entry:\n"
      "  %c = icmp eq i32 1, 1\n"
      "  %s = select i1 %c, i32 10, i32 20\n"
      "  %r = add i32 %s, 5\n"
      "  ret i32 %r\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(ConstCond.Ok);
  CHECK_EQ(ConstCond.Stats.sccpConsts, 3u);
  CHECK_TRUE(contains(ConstCond.print(), "ret i32 15"));

  Runner SameArms(
      "define i32 @sel_same(i1 %c) {\n"
      "entry:\n"
      "  %s = select i1 %c, i32 7, i32 7\n"
      "  ret i32 %s\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(SameArms.Ok);
  CHECK_EQ(SameArms.Stats.sccpConsts, 1u);
  CHECK_TRUE(contains(SameArms.print(), "ret i32 7"));
}

TEST(sccp_branch_on_argument_keeps_both_edges) {
  Runner R(
      "define i32 @over(i32 %x) {\n"
      "entry:\n"
      "  %c = icmp sgt i32 %x, 0\n"
      "  br i1 %c, label %pos, label %neg\n"
      "pos:\n"
      "  %a = add i32 1, 2\n"
      "  br label %merge\n"
      "neg:\n"
      "  %b = mul i32 3, 4\n"
      "  br label %merge\n"
      "merge:\n"
      "  %p = phi i32 [ %a, %pos ], [ %b, %neg ]\n"
      "  ret i32 %p\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 2u);
  CHECK_EQ(R.Stats.sccpBranches, 0u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "br i1"));
  CHECK_TRUE(contains(IR, "ret i32 %p"));
  CHECK_TRUE(contains(IR, "[ 3, %pos ]"));
  CHECK_TRUE(contains(IR, "[ 12, %neg ]"));
  CHECK_EQ(countLinesWith(IR, "add i32 1"), 0u);
  CHECK_EQ(countLinesWith(IR, "mul i32 3"), 0u);
}

TEST(adce_removes_dead_cyc_phi_and_mul) {
  Runner R(
      "define i32 @dead_cycle(i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi i32 [ 1, %entry ], [ %acc.next, %loop ]\n"
      "  %acc.next = mul i32 %acc, %i\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret i32 0\n"
      "}\n",
      "function(mini-adce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.adceRemoved, 2u);
  CHECK_EQ(R.Stats.adceBranches, 0u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "mul"));
  CHECK_FALSE(contains(IR, "%acc"));
  CHECK_TRUE(contains(IR, "icmp slt"));
  CHECK_TRUE(contains(IR, "ret i32 0"));
}

TEST(adce_rewrites_dead_conditional_branch) {
  Runner R(
      "define i32 @dead_branch(i32 %x) {\n"
      "entry:\n"
      "  %c = icmp sgt i32 %x, 0\n"
      "  br i1 %c, label %left, label %right\n"
      "left:\n"
      "  %a = add i32 %x, 1\n"
      "  br label %merge\n"
      "right:\n"
      "  %b = add i32 %x, 2\n"
      "  br label %merge\n"
      "merge:\n"
      "  %p = phi i32 [ %a, %left ], [ %b, %right ]\n"
      "  ret i32 0\n"
      "}\n",
      "function(mini-adce)");
  CHECK_TRUE(R.Ok);
  // %c / %a 由 ADCE 删除；merge 的 phi 在清理不可达块时被单入简化掉，不计入 adceRemoved
  CHECK_EQ(R.Stats.adceRemoved, 2u);
  CHECK_EQ(R.Stats.adceBranches, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "br i1"));
  CHECK_FALSE(contains(IR, "phi"));
  CHECK_FALSE(contains(IR, "icmp"));
  CHECK_FALSE(contains(IR, "right:"));
  CHECK_TRUE(contains(IR, "ret i32 0"));
}

TEST(adce_keeps_side_effects_and_live_operands) {
  Runner R(
      "declare i32 @printf(ptr, ...)\n"
      "@g = global i32 0\n"
      "define i32 @keep(i32 %x) {\n"
      "entry:\n"
      "  %live = add i32 %x, 1\n"
      "  store i32 %live, ptr @g\n"
      "  %dead = mul i32 %x, 2\n"
      "  %c = call i32 (ptr, ...) @printf(ptr null)\n"
      "  ret i32 0\n"
      "}\n",
      "function(mini-adce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.adceRemoved, 1u);
  CHECK_EQ(R.Stats.adceBranches, 0u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "mul"));
  CHECK_TRUE(contains(IR, "store"));
  CHECK_TRUE(contains(IR, "call"));
  CHECK_TRUE(contains(IR, "add i32 %x, 1"));
}

TEST(adce_keeps_infinite_loop_terminator) {
  Runner R(
      "define void @spin() {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %dead = add i32 1, 2\n"
      "  br label %loop\n"
      "}\n",
      "function(mini-adce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.adceRemoved, 1u);
  CHECK_EQ(R.Stats.adceBranches, 0u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "add"));
  CHECK_TRUE(contains(IR, "loop:"));
  CHECK_TRUE(contains(IR, "br label %loop"));
}

TEST(pipeline_integrates_sccp_and_adce) {
  Runner R(
      "define i32 @both(i32 %n) {\n"
      "entry:\n"
      "  %c = icmp eq i32 1, 1\n"
      "  br i1 %c, label %real, label %dead\n"
      "real:\n"
      "  %a = add i32 %n, 2\n"
      "  %dead2 = add i32 %n, 5\n"
      "  br label %exit\n"
      "dead:\n"
      "  %b = mul i32 9, 9\n"
      "  br label %exit\n"
      "exit:\n"
      "  %p = phi i32 [ %a, %real ], [ %b, %dead ]\n"
      "  ret i32 %p\n"
      "}\n",
      "function(mini-sccp,mini-adce)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 1u);
  CHECK_EQ(R.Stats.sccpBranches, 1u);
  CHECK_EQ(R.Stats.adceRemoved, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "br i1"));
  CHECK_FALSE(contains(IR, "dead:"));
  CHECK_FALSE(contains(IR, "dead2"));
  CHECK_FALSE(contains(IR, "phi"));
  // 死块清理时 phi 被单入简化为 %a，因此返回 %a
  CHECK_TRUE(contains(IR, "ret i32 %a"));
}

TEST(vectorize_elementwise_loop_with_remainder) {
  Runner R(
      "@va = global [8 x double] zeroinitializer\n"
      "@vb = global [8 x double] zeroinitializer\n"
      "@vc = global [8 x double] zeroinitializer\n"
      "define void @vec_add(i64 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i64 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %pa = getelementptr [8 x double], ptr @va, i64 0, i64 %i\n"
      "  %pb = getelementptr [8 x double], ptr @vb, i64 0, i64 %i\n"
      "  %pc = getelementptr [8 x double], ptr @vc, i64 0, i64 %i\n"
      "  %a = load double, ptr %pa, align 8\n"
      "  %b = load double, ptr %pb, align 8\n"
      "  %sum = fadd double %a, %b\n"
      "  store double %sum, ptr %pc, align 8\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-loop-vectorize)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.vectorizedLoops, 1u);
  CHECK_EQ(R.Stats.vectorizedInsts, 4u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "load <4 x double>"));
  CHECK_TRUE(contains(IR, "fadd <4 x double>"));
  CHECK_TRUE(contains(IR, "store <4 x double>"));
  CHECK_TRUE(contains(IR, "vec.loop"));
  CHECK_TRUE(contains(IR, "rem.loop"));
  CHECK_TRUE(contains(IR, "rem.body"));
  // 余数循环仍保留标量 load
  CHECK_EQ(countLinesWith(IR, "load double"), 2u);
}

TEST(vectorize_rejects_short_dependence_distance) {
  Runner R(
      "@a = global [8 x double] zeroinitializer\n"
      "define void @dep(i64 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i64 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %prev = add i64 %i, -1\n"
      "  %pprev = getelementptr [8 x double], ptr @a, i64 0, i64 %prev\n"
      "  %pcur = getelementptr [8 x double], ptr @a, i64 0, i64 %i\n"
      "  %v = load double, ptr %pprev, align 8\n"
      "  %r = fadd double %v, 1.000000e+00\n"
      "  store double %r, ptr %pcur, align 8\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-loop-vectorize)");
  CHECK_TRUE(R.Ok);
  // load a[i-1] 与 store a[i] 依赖距离为 1（< 向量宽度 4），禁止向量化
  CHECK_EQ(R.Stats.vectorizedLoops, 0u);
  CHECK_EQ(R.Stats.vectorizedInsts, 0u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "<4 x double>"));
  CHECK_TRUE(contains(IR, "load double"));
}

TEST(vectorize_accepts_dependence_distance_equal_to_width) {
  Runner R(
      "@a = global [16 x double] zeroinitializer\n"
      "define void @dep4(i64 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i64 %n, 4\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i64 [ 4, %entry ], [ %i.next, %loop ]\n"
      "  %prev = add i64 %i, -4\n"
      "  %pprev = getelementptr [16 x double], ptr @a, i64 0, i64 %prev\n"
      "  %pcur = getelementptr [16 x double], ptr @a, i64 0, i64 %i\n"
      "  %v = load double, ptr %pprev, align 8\n"
      "  %r = fadd double %v, 1.000000e+00\n"
      "  store double %r, ptr %pcur, align 8\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-loop-vectorize)");
  CHECK_TRUE(R.Ok);
  // 依赖距离 = 4 == 向量宽度，跨迭代访存落在不同向量组，允许向量化
  CHECK_EQ(R.Stats.vectorizedLoops, 1u);
  CHECK_EQ(R.Stats.vectorizedInsts, 3u);
  CHECK_TRUE(contains(R.print(), "load <4 x double>"));
}

TEST(vectorize_rejects_loop_carried_reduction) {
  Runner R(
      "@a = global [8 x double] zeroinitializer\n"
      "define double @reduction(i64 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i64 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %p = getelementptr [8 x double], ptr @a, i64 0, i64 %i\n"
      "  %v = load double, ptr %p, align 8\n"
      "  %acc.next = fadd double %acc, %v\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  %res = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  ret double %res\n"
      "}\n",
      "function(mini-loop-vectorize)");
  CHECK_TRUE(R.Ok);
  // 带归约 phi 的循环不是元素级独立循环，拒绝向量化
  CHECK_EQ(R.Stats.vectorizedLoops, 0u);
  CHECK_FALSE(contains(R.print(), "<4 x double>"));
}

TEST(vectorize_rejects_may_alias_pointer_args) {
  Runner R(
      "define void @alias(ptr %a, ptr %b, i64 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i64 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %pa = getelementptr double, ptr %a, i64 %i\n"
      "  %pb = getelementptr double, ptr %b, i64 %i\n"
      "  %v = load double, ptr %pa, align 8\n"
      "  %r = fadd double %v, 1.000000e+00\n"
      "  store double %r, ptr %pb, align 8\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-loop-vectorize)");
  CHECK_TRUE(R.Ok);
  // 两个指针参数未标 noalias，AA 认为可能别名，拒绝向量化
  CHECK_EQ(R.Stats.vectorizedLoops, 0u);
  CHECK_FALSE(contains(R.print(), "<4 x double>"));
}

TEST(mem2reg_promotes_alloca_with_branch_phi) {
  Runner R(
      "define i32 @promote(i1 %cond, i32 %a, i32 %b) {\n"
      "entry:\n"
      "  %x = alloca i32, align 4\n"
      "  store i32 %a, ptr %x, align 4\n"
      "  br i1 %cond, label %then, label %else\n"
      "then:\n"
      "  store i32 %b, ptr %x, align 4\n"
      "  br label %merge\n"
      "else:\n"
      "  br label %merge\n"
      "merge:\n"
      "  %v = load i32, ptr %x, align 4\n"
      "  ret i32 %v\n"
      "}\n",
      "function(mini-mem2reg)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.mem2regPromoted, 1u);
  CHECK_EQ(R.Stats.mem2regPhis, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "alloca"));
  CHECK_FALSE(contains(IR, "load i32"));
  CHECK_FALSE(contains(IR, "store i32"));
  CHECK_TRUE(contains(IR, "phi i32"));
  CHECK_TRUE(contains(IR, "ret i32 %x.m2r"));
}

TEST(mem2reg_skips_address_taken_alloca) {
  Runner R(
      "declare void @sink(ptr)\n"
      "define void @escape() {\n"
      "entry:\n"
      "  %x = alloca i32, align 4\n"
      "  store i32 7, ptr %x, align 4\n"
      "  call void @sink(ptr %x)\n"
      "  ret void\n"
      "}\n",
      "function(mini-mem2reg)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.mem2regPromoted, 0u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "alloca"));
  CHECK_TRUE(contains(IR, "store i32 7"));
}

TEST(inline_inlines_leaf_call) {
  Runner R(
      "define i32 @add(i32 %a, i32 %b) {\n"
      "entry:\n"
      "  %s = add i32 %a, %b\n"
      "  ret i32 %s\n"
      "}\n"
      "define i32 @caller(i32 %x) {\n"
      "entry:\n"
      "  %r = call i32 @add(i32 %x, i32 3)\n"
      "  %z = mul i32 %r, 2\n"
      "  ret i32 %z\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "call i32 @add"));
  CHECK_TRUE(contains(IR, "add i32 %x, 3"));
  CHECK_TRUE(contains(IR, "mul i32"));
  CHECK_TRUE(contains(IR, "define i32 @add"));
}

TEST(inline_handles_multiple_returns_and_branches) {
  Runner R(
      "define i32 @absdiff(i32 %a, i32 %b) {\n"
      "entry:\n"
      "  %cmp = icmp sgt i32 %a, %b\n"
      "  br i1 %cmp, label %then, label %else\n"
      "then:\n"
      "  %d1 = sub i32 %a, %b\n"
      "  ret i32 %d1\n"
      "else:\n"
      "  %d2 = sub i32 %b, %a\n"
      "  ret i32 %d2\n"
      "}\n"
      "define i32 @caller(i32 %x, i32 %y) {\n"
      "entry:\n"
      "  %r = call i32 @absdiff(i32 %x, i32 %y)\n"
      "  ret i32 %r\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "call i32 @absdiff"));
  CHECK_TRUE(contains(IR, "phi i32"));
  CHECK_TRUE(contains(IR, "sub i32 %x, %y"));
  CHECK_TRUE(contains(IR, "sub i32 %y, %x"));
}

TEST(inline_updates_successor_phis) {
  Runner R(
      "define i32 @inc(i32 %a) {\n"
      "entry:\n"
      "  %r = add i32 %a, 1\n"
      "  ret i32 %r\n"
      "}\n"
      "define i32 @f(i1 %c, i32 %x) {\n"
      "entry:\n"
      "  br i1 %c, label %left, label %right\n"
      "left:\n"
      "  %l = call i32 @inc(i32 %x)\n"
      "  br label %merge\n"
      "right:\n"
      "  %r = add i32 %x, 2\n"
      "  br label %merge\n"
      "merge:\n"
      "  %p = phi i32 [ %l, %left ], [ %r, %right ]\n"
      "  ret i32 %p\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "call i32 @inc"));
  CHECK_TRUE(contains(IR, "phi i32"));
  CHECK_TRUE(contains(IR, "left.cont"));
}

TEST(inline_skips_recursive_call) {
  Runner R(
      "define i32 @fact(i32 %n) {\n"
      "entry:\n"
      "  %c = icmp sle i32 %n, 1\n"
      "  br i1 %c, label %base, label %rec\n"
      "base:\n"
      "  ret i32 1\n"
      "rec:\n"
      "  %m = sub i32 %n, 1\n"
      "  %r = call i32 @fact(i32 %m)\n"
      "  %p = mul i32 %n, %r\n"
      "  ret i32 %p\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 0u);
  CHECK_TRUE(contains(R.print(), "call i32 @fact"));
}

TEST(lsr_replaces_mul_by_derived_induction) {
  Runner R(
      "define i32 @sum(i32 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i32 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi i32 [ 0, %entry ], [ %acc.next, %loop ]\n"
      "  %k = mul i32 %i, 3\n"
      "  %acc.next = add i32 %acc, %k\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  %res = phi i32 [ 0, %entry ], [ %acc.next, %loop ]\n"
      "  ret i32 %res\n"
      "}\n",
      "function(mini-lsr)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.lsrReduced, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "mul"));
  CHECK_TRUE(contains(IR, "lsr.i"));
  CHECK_TRUE(contains(IR, "add i32"));
}

TEST(lsr_handles_shl_with_nonunit_loop_step) {
  Runner R(
      "define i32 @shl_loop(i32 %n) {\n"
      "entry:\n"
      "  %guard = icmp sgt i32 %n, 0\n"
      "  br i1 %guard, label %loop, label %exit\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi i32 [ 0, %entry ], [ %acc.next, %loop ]\n"
      "  %k = shl i32 %i, 2\n"
      "  %acc.next = add i32 %acc, %k\n"
      "  %i.next = add i32 %i, 2\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  %res = phi i32 [ 0, %entry ], [ %acc.next, %loop ]\n"
      "  ret i32 %res\n"
      "}\n",
      "function(mini-lsr)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.lsrReduced, 1u);
  const std::string IR = R.print();
  CHECK_EQ(countLinesWith(IR, "shl i32"), 0u);
  CHECK_TRUE(contains(IR, "lsr.i"));
  CHECK_TRUE(contains(IR, "add i32"));
}

TEST(unroll_fully_unrolls_constant_loop) {
  Runner R(
      "@a = global [4 x i32] zeroinitializer\n"
      "define void @fill() {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %p = getelementptr [4 x i32], ptr @a, i64 0, i64 %i\n"
      "  store i32 7, ptr %p, align 4\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, 4\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-unroll)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.unrolledLoops, 1u);
  CHECK_EQ(R.Stats.unrolledIterations, 4u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "br i1"));
  CHECK_FALSE(contains(IR, "phi"));
  CHECK_TRUE(contains(IR, "loop.unrolled"));
  CHECK_EQ(countLinesWith(IR, "store i32 7"), 4u);
  CHECK_TRUE(contains(IR, "br label %exit"));
}

TEST(unroll_skips_large_trip_count) {
  Runner R(
      "@a = global [128 x i32] zeroinitializer\n"
      "define void @fill() {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i64 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %p = getelementptr [128 x i32], ptr @a, i64 0, i64 %i\n"
      "  store i32 7, ptr %p, align 4\n"
      "  %i.next = add i64 %i, 1\n"
      "  %cond = icmp slt i64 %i.next, 100\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret void\n"
      "}\n",
      "function(mini-unroll)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.unrolledLoops, 0u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "br i1"));
  CHECK_TRUE(contains(IR, "phi i64"));
}

TEST(global_to_ssa_promotes_main_globals) {
  Runner R(
      "@g = global i32 5\n"
      "define i32 @main() {\n"
      "entry:\n"
      "  %a = load i32, ptr @g, align 4\n"
      "  %b = add i32 %a, 1\n"
      "  store i32 %b, ptr @g, align 4\n"
      "  %c = load i32, ptr @g, align 4\n"
      "  ret i32 %c\n"
      "}\n",
      "mini-global-to-ssa");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.globalsPromoted, 1u);
  CHECK_EQ(R.Stats.mem2regPromoted, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "load i32"));
  CHECK_FALSE(contains(IR, "store i32"));
  CHECK_TRUE(contains(IR, "add i32 5, 1"));
  CHECK_TRUE(contains(IR, "ret i32"));
}

TEST(global_to_ssa_skips_shared_globals) {
  Runner R(
      "@g = global i32 0\n"
      "define void @set() {\n"
      "entry:\n"
      "  store i32 1, ptr @g, align 4\n"
      "  ret void\n"
      "}\n"
      "define i32 @main() {\n"
      "entry:\n"
      "  call void @set()\n"
      "  %v = load i32, ptr @g, align 4\n"
      "  ret i32 %v\n"
      "}\n",
      "mini-global-to-ssa");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.globalsPromoted, 0u);
  const std::string IR = R.print();
  CHECK_TRUE(contains(IR, "load i32"));
  CHECK_TRUE(contains(IR, "store i32"));
}

TEST(mem2reg_scalarizes_constant_index_array_and_struct_allocas) {
  Runner R(
      "define i32 @arr() {\n"
      "entry:\n"
      "  %a = alloca [2 x i32], align 4\n"
      "  %p0 = getelementptr [2 x i32], ptr %a, i64 0, i64 0\n"
      "  store i32 3, ptr %p0, align 4\n"
      "  %p1 = getelementptr [2 x i32], ptr %a, i64 0, i64 1\n"
      "  store i32 4, ptr %p1, align 4\n"
      "  %v0 = load i32, ptr %p0, align 4\n"
      "  %v1 = load i32, ptr %p1, align 4\n"
      "  %s = add i32 %v0, %v1\n"
      "  ret i32 %s\n"
      "}\n"
      "define i32 @st() {\n"
      "entry:\n"
      "  %s = alloca { i32, i32 }, align 4\n"
      "  %q0 = getelementptr { i32, i32 }, ptr %s, i64 0, i32 0\n"
      "  %q1 = getelementptr { i32, i32 }, ptr %s, i64 0, i32 1\n"
      "  store i32 10, ptr %q0, align 4\n"
      "  store i32 20, ptr %q1, align 4\n"
      "  %a = load i32, ptr %q0, align 4\n"
      "  %b = load i32, ptr %q1, align 4\n"
      "  %r = add i32 %a, %b\n"
      "  ret i32 %r\n"
      "}\n",
      "function(mini-mem2reg)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.mem2regPromoted, 4u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "alloca"));
  CHECK_FALSE(contains(IR, "getelementptr"));
  CHECK_FALSE(contains(IR, "load i32"));
  CHECK_FALSE(contains(IR, "store i32"));
  CHECK_TRUE(contains(IR, "add i32 3, 4"));
  CHECK_TRUE(contains(IR, "add i32 10, 20"));
}

TEST(inline_inlines_nonleaf_call_chain) {
  Runner R(
      "define i32 @mul2(i32 %x) {\n"
      "entry:\n"
      "  %r = mul i32 %x, 2\n"
      "  ret i32 %r\n"
      "}\n"
      "define i32 @add1(i32 %x) {\n"
      "entry:\n"
      "  %r = call i32 @mul2(i32 %x)\n"
      "  %s = add i32 %r, 1\n"
      "  ret i32 %s\n"
      "}\n"
      "define i32 @caller(i32 %x) {\n"
      "entry:\n"
      "  %r = call i32 @add1(i32 %x)\n"
      "  ret i32 %r\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_TRUE(R.Stats.inlinedCalls >= 2u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "call i32 @add1"));
  CHECK_FALSE(contains(IR, "call i32 @mul2"));
  CHECK_TRUE(contains(IR, "mul i32 %x, 2"));
  CHECK_TRUE(contains(IR, "add i32"));
}

TEST(global_to_ssa_promotes_pointer_global) {
  Runner R(
      "@ptr = global ptr null\n"
      "define i32 @main() {\n"
      "entry:\n"
      "  %v = load ptr, ptr @ptr, align 8\n"
      "  %c = icmp eq ptr %v, null\n"
      "  %r = select i1 %c, i32 1, i32 0\n"
      "  ret i32 %r\n"
      "}\n",
      "mini-global-to-ssa");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.globalsPromoted, 1u);
  CHECK_EQ(R.Stats.mem2regPromoted, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "load ptr"));
  CHECK_FALSE(contains(IR, "store ptr"));
}

TEST(sccp_folds_load_from_constant_global) {
  Runner R(
      "@c = constant i32 42\n"
      "define i32 @f() {\n"
      "entry:\n"
      "  %v = load i32, ptr @c, align 4\n"
      "  %r = add i32 %v, 1\n"
      "  ret i32 %r\n"
      "}\n",
      "function(mini-sccp)");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.sccpConsts, 2u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "load i32"));
  CHECK_FALSE(contains(IR, "add i32"));
  CHECK_TRUE(contains(IR, "ret i32 43"));
}

TEST(inline_callee_with_static_alloca_and_switch) {
  Runner R(
      "define i32 @pick(i32 %x) {\n"
      "entry:\n"
      "  %tmp = alloca i32, align 4\n"
      "  store i32 %x, ptr %tmp, align 4\n"
      "  %v = load i32, ptr %tmp, align 4\n"
      "  switch i32 %v, label %def [ i32 1, label %one ]\n"
      "one:\n"
      "  ret i32 10\n"
      "def:\n"
      "  ret i32 20\n"
      "}\n"
      "define i32 @use(i32 %x) {\n"
      "entry:\n"
      "  %r = call i32 @pick(i32 %x)\n"
      "  ret i32 %r\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "call i32 @pick"));
  CHECK_TRUE(contains(IR, "switch i32"));
  CHECK_TRUE(contains(IR, "alloca i32"));
  CHECK_TRUE(contains(IR, "phi i32"));
}

TEST(inline_removes_unused_internal_callee) {
  Runner R(
      "define internal i32 @leaf(i32 %x) {\n"
      "entry:\n"
      "  %r = add i32 %x, 1\n"
      "  ret i32 %r\n"
      "}\n"
      "define i32 @caller(i32 %x) {\n"
      "entry:\n"
      "  %r = call i32 @leaf(i32 %x)\n"
      "  ret i32 %r\n"
      "}\n",
      "mini-inline");
  CHECK_TRUE(R.Ok);
  CHECK_EQ(R.Stats.inlinedCalls, 1u);
  const std::string IR = R.print();
  CHECK_FALSE(contains(IR, "define internal"));
  CHECK_TRUE(contains(IR, "add i32 %x, 1"));
}

TEST(licm_hoists_load_from_global_array_gep) {
  Runner R(
      "@arr = global [4 x double] zeroinitializer\n"
      "@h = global double 0.000000e+00\n"
      "define double @load_arr(i32 %n) {\n"
      "entry:\n"
      "  br label %loop\n"
      "loop:\n"
      "  %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]\n"
      "  %acc = phi double [ 0.000000e+00, %entry ], [ %acc.next, %loop ]\n"
      "  %p = getelementptr [4 x double], ptr @arr, i64 0, i64 1\n"
      "  %v = load double, ptr %p, align 8\n"
      "  store double 1.000000e+00, ptr @h, align 8\n"
      "  %acc.next = fadd double %acc, %v\n"
      "  %i.next = add i32 %i, 1\n"
      "  %cond = icmp slt i32 %i.next, %n\n"
      "  br i1 %cond, label %loop, label %exit\n"
      "exit:\n"
      "  ret double %acc.next\n"
      "}\n",
      "function(mini-licm)");
  CHECK_TRUE(R.Ok);
  CHECK_TRUE(R.Stats.licmHoisted >= 2u);
  llvm::Function *F = R.M->getFunction("load_arr");
  CHECK_TRUE(F != nullptr);
  CHECK_TRUE(blockContainingOpcode(F, llvm::Instruction::Load) == "entry");
}
