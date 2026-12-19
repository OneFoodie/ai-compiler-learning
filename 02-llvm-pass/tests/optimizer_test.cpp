#include <sstream>
#include <string>

#include "ir_optimizer.h"
#include "llvm_emitter.h"
#include "mini/diagnostic.h"
#include "mini/lexer.h"
#include "mini/parser.h"
#include "mini/resolver.h"
#include "test_framework.h"

namespace {

std::string emitIr(const std::string& source) {
  mini::DiagnosticSink diags;
  const auto tokens = mini::tokenize(source, diags);
  if (diags.hasErrors()) return "";
  const auto program = mini::parse(tokens, diags);
  if (!program || diags.hasErrors()) return "";
  mini::resolve(*program, diags);
  if (diags.hasErrors()) return "";
  return mini::emitLlvmIr(*program, diags);
}

bool contains(const std::string& text, const std::string& needle) {
  return text.find(needle) != std::string::npos;
}

std::size_t countOccurrences(const std::string& text,
                             const std::string& needle) {
  std::size_t count = 0;
  for (std::size_t pos = 0;
       (pos = text.find(needle, pos)) != std::string::npos;
       pos += needle.size()) {
    ++count;
  }
  return count;
}

}  // namespace

TEST(opt_folds_constants_and_forwards_globals) {
  const std::string before = emitIr(
      "let a = 1 + 2 * 3;\n"
      "let b = a * 10;\n"
      "print a + b;\n");
  CHECK_TRUE(before.size() > 0);
  CHECK_TRUE(contains(before, "fmul"));
  CHECK_TRUE(contains(before, "fadd"));

  const auto result = mini::optimizeLlvmIr(before);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.promoted >= 2);
  CHECK_TRUE(result.folded > 0);
  CHECK_FALSE(contains(result.ir, "fmul"));
  CHECK_FALSE(contains(result.ir, "fadd"));
  CHECK_FALSE(contains(result.ir, "load double"));
  CHECK_FALSE(contains(result.ir, "store double"));
  CHECK_FALSE(contains(result.ir, "@g."));
  CHECK_TRUE(contains(result.ir,
                      "call i32 (ptr, ...) @printf(ptr @fmt_num, double 77.0)"));
}

TEST(opt_folds_fneg_comparisons_and_bool_select) {
  const auto selectResult = mini::optimizeLlvmIr(emitIr("print true;"));
  CHECK_TRUE(selectResult.ir.size() > 0);
  CHECK_TRUE(selectResult.folded > 0);
  CHECK_FALSE(contains(selectResult.ir, "select i1"));
  CHECK_TRUE(contains(selectResult.ir, "ptr @str_true"));

  const auto falseResult = mini::optimizeLlvmIr(emitIr("print false;"));
  CHECK_TRUE(contains(falseResult.ir, "ptr @str_false"));

  const auto cmpResult = mini::optimizeLlvmIr(emitIr("print 1 < 2;"));
  CHECK_TRUE(cmpResult.ir.size() > 0);
  CHECK_FALSE(contains(cmpResult.ir, "fcmp"));
  CHECK_TRUE(contains(cmpResult.ir, "ptr @str_true"));

  const auto negResult = mini::optimizeLlvmIr(emitIr("print -5 + 2;"));
  CHECK_TRUE(negResult.ir.size() > 0);
  CHECK_FALSE(contains(negResult.ir, "fneg"));
  CHECK_TRUE(contains(negResult.ir, "double -3.0"));
}

TEST(opt_simplifies_constant_branches) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "if (false) { print 1; }\n"
      "print 2;\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.folded > 0);
  CHECK_FALSE(contains(result.ir, "br i1 false"));
  CHECK_FALSE(contains(result.ir, "double 1.0"));
  CHECK_TRUE(contains(result.ir, "double 2.0"));
}

TEST(opt_dce_removes_unused_pure_instructions) {
  const std::string before = emitIr(
      "42 * 2;\n"
      "print 1;\n");
  CHECK_TRUE(contains(before, "fmul"));

  const mini::OptimizeOptions dceOnly = [] {
    mini::OptimizeOptions o;
    o.mem2reg = false;
    o.fold = false;
    o.gvn = false;
    o.licm = false;
    o.lsr = false;
    o.dce = true;
    return o;
  }();
  const auto removed = mini::optimizeLlvmIr(before, dceOnly);
  CHECK_TRUE(removed.removed > 0);
  CHECK_FALSE(contains(removed.ir, "fmul"));
  CHECK_TRUE(contains(removed.ir, "double 1.0"));

  const mini::OptimizeOptions noPasses = [] {
    mini::OptimizeOptions o;
    o.mem2reg = false;
    o.fold = false;
    o.gvn = false;
    o.licm = false;
    o.lsr = false;
    o.dce = false;
    return o;
  }();
  const auto untouched = mini::optimizeLlvmIr(before, noPasses);
  CHECK_TRUE(contains(untouched.ir, "fmul"));
}

TEST(opt_mem2reg_promotes_globals_with_phi) {
  const std::string before = emitIr(
      "let i = 0;\n"
      "let sum = 0;\n"
      "while (i < 5) {\n"
      "  i = i + 1;\n"
      "  if (i % 2 == 0) { sum = sum + i; }\n"
      "}\n"
      "print sum;\n");
  CHECK_TRUE(contains(before, "load double, ptr @g."));
  mini::OptimizeOptions options;
  options.unroll = false;  // 隔离测试 mem2reg，不让循环展开把 phi 常量折叠掉
  const auto result = mini::optimizeLlvmIr(before, options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.promoted >= 2);
  CHECK_EQ(result.unrolledLoops, 0);
  CHECK_FALSE(contains(result.ir, "@g."));
  CHECK_FALSE(contains(result.ir, "load double"));
  CHECK_FALSE(contains(result.ir, "store double"));
  CHECK_TRUE(contains(result.ir, "phi double"));
}

TEST(opt_mem2reg_promotes_function_allocas) {
  mini::OptimizeOptions options;
  options.inlineCalls = false;  // 隔离观察 mem2reg 对函数 alloca 的提升
  options.unroll = false;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn add(a, b) { let c = a + b; return c * 2; }\n"
      "print add(1, 2);\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.promoted >= 3);
  CHECK_FALSE(contains(result.ir, "alloca"));
  CHECK_FALSE(contains(result.ir, "load double"));
  CHECK_FALSE(contains(result.ir, "store double"));
  CHECK_TRUE(contains(result.ir, "define double @fn.add"));
}

TEST(opt_cross_block_constant_propagation) {
  mini::OptimizeOptions options;
  options.unroll = false;  // 保持循环，只验证跨块常量传播
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let base = 2 + 3;\n"
      "let i = 0;\n"
      "while (i < 2) {\n"
      "  print base * 2;\n"
      "  i = i + 1;\n"
      "}\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.promoted >= 2);
  CHECK_TRUE(contains(result.ir,
                      "call i32 (ptr, ...) @printf(ptr @fmt_num, double 10.0)"));
  CHECK_FALSE(contains(result.ir, "fmul"));
}

TEST(opt_unroll_loop_to_constants) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let sum = 0;\n"
      "let i = 0;\n"
      "while (i < 5) {\n"
      "  i = i + 1;\n"
      "  if (i % 2 == 0) { sum = sum + i; }\n"
      "}\n"
      "print sum;\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.unrolledLoops >= 1);
  CHECK_EQ(result.unrolledIterations, 5);
  CHECK_TRUE(contains(result.ir, "double 6.0"));
  CHECK_FALSE(contains(result.ir, "phi"));
  CHECK_FALSE(contains(result.ir, "while."));
}

TEST(opt_unroll_skips_when_trip_count_unknown) {
  mini::OptimizeOptions options;
  options.inlineCalls = false;  // 不内联，保留参数 n 导致循环不可数
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn spin(n) { let i = 0; while (i < n) { i = i + 1; } return i; }\n"
      "print spin(5);\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_EQ(result.unrolledLoops, 0);
  CHECK_TRUE(contains(result.ir, "br i1"));
}

TEST(opt_inlines_non_recursive_functions_and_folds) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn square(v) { return v * v; }\n"
      "print square(3) + square(4);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.inlinedCalls >= 2);
  CHECK_TRUE(contains(result.ir, "double 25.0"));
  CHECK_FALSE(contains(result.ir, "call double @fn."));
  CHECK_FALSE(contains(result.ir, "define double @fn."));
}

TEST(opt_inlines_multi_return_function) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn sign(x) { if (x > 0) { return 1; } else { return -1; } }\n"
      "print sign(2);\n"
      "print sign(-2);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.inlinedCalls >= 2);
  CHECK_TRUE(contains(result.ir, "double 1.0"));
  CHECK_TRUE(contains(result.ir, "double -1.0"));
  CHECK_FALSE(contains(result.ir, "call double @fn."));
}

TEST(opt_skips_inlining_recursive_functions) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn fib(n) { if (n < 2) { return n; } return fib(n - 1) + fib(n - 2); }\n"
      "print fib(4);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_EQ(result.inlinedCalls, 0);
  CHECK_TRUE(contains(result.ir, "call double @fn.fib"));
  CHECK_TRUE(contains(result.ir, "define double @fn.fib"));
}

TEST(opt_gvn_cse_removes_duplicate_expressions) {
  mini::OptimizeOptions options;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.dce = false;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn f(x) {\n"
      "  let y = x * 2 + x * 2;\n"
      "  if (x > 0) { return x * 2 + y; }\n"
      "  return y + x * 2;\n"
      "}\n"
      "print f(3);\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.gvnRedundant >= 3);
  CHECK_EQ(countOccurrences(result.ir, "fmul"), static_cast<std::size_t>(1));
}

TEST(opt_gvn_commutative_operands_canonicalized) {
  mini::OptimizeOptions options;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.dce = false;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn g(x) {\n"
      "  let a = x + 1;\n"
      "  let b = 1 + x;\n"
      "  return a + b;\n"
      "}\n"
      "print g(2);\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.gvnRedundant >= 1);
  CHECK_EQ(countOccurrences(result.ir, "fadd"), static_cast<std::size_t>(2));
}

TEST(opt_licm_hoists_loop_invariant_computation) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn work(n, base) {\n"
      "  if (n < 0) { return work(n + 1, base); }\n"
      "  let total = 0;\n"
      "  let i = 0;\n"
      "  while (i < 100) {\n"
      "    let offset = base * 3 + 7;\n"
      "    total = total + offset + i * offset;\n"
      "    i = i + 1;\n"
      "  }\n"
      "  return total;\n"
      "}\n"
      "print work(0, 5);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_EQ(result.inlinedCalls, 0);  // 递归函数不内联
  CHECK_TRUE(result.licmHoisted >= 2);
  const std::size_t fmulPos = result.ir.find("fmul");
  const std::size_t loopPos = result.ir.find("while.cond.");
  CHECK_TRUE(fmulPos != std::string::npos);
  CHECK_TRUE(loopPos != std::string::npos);
  CHECK_TRUE(fmulPos < loopPos);  // base * 3 外提到了循环 preheader
}

TEST(opt_licm_creates_preheader_for_multiple_outside_preds) {
  const std::string ir =
      "define double @fn.test(double %arg0) {\n"
      "entry:\n"
      "  %t0 = fcmp olt double %arg0, 0.0\n"
      "  br i1 %t0, label %left, label %right\n"
      "left:\n"
      "  br label %header\n"
      "right:\n"
      "  br label %header\n"
      "header:\n"
      "  %i = phi double [ 0.0, %left ], [ 1.0, %right ], [ %inext, %latch ]\n"
      "  %acc = phi double [ 0.0, %left ], [ 10.0, %right ], [ %accnext, %latch ]\n"
      "  %cond = fcmp olt double %i, 100.0\n"
      "  br i1 %cond, label %body, label %exit\n"
      "body:\n"
      "  %inv = fmul double %arg0, 3.0\n"
      "  %accnext = fadd double %acc, %inv\n"
      "  br label %latch\n"
      "latch:\n"
      "  %inext = fadd double %i, 1.0\n"
      "  br label %header\n"
      "exit:\n"
      "  ret double %acc\n"
      "}\n";
  mini::OptimizeOptions options;
  options.mem2reg = false;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.gvn = false;
  options.lsr = false;
  options.dce = false;
  const auto result = mini::optimizeLlvmIr(ir, options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.licmHoisted >= 1);
  CHECK_TRUE(contains(result.ir, "preheader.licm"));
  const std::size_t prePos = result.ir.find("preheader.licm");
  const std::size_t fmulPos = result.ir.find("fmul");
  CHECK_TRUE(fmulPos != std::string::npos);
  CHECK_TRUE(prePos < fmulPos);  // 新 preheader 中合并 phi 并外提 fmul
}

TEST(opt_licm_hoists_invariant_load_without_side_effects) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let g = 10;\n"
      "fn addg(x) { return x + g; }\n"
      "let total = 0;\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  total = total + g;\n"
      "  i = i + 1;\n"
      "}\n"
      "print addg(total);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.licmHoisted >= 1);
  const std::size_t loadPos = result.ir.find("load double, ptr @g.");
  const std::size_t loopPos = result.ir.find("while.cond.");
  CHECK_TRUE(loadPos != std::string::npos);
  CHECK_TRUE(loopPos != std::string::npos);
  CHECK_TRUE(loadPos < loopPos);  // 循环内无 store/call，不变 load 提到循环前
}

TEST(opt_licm_nested_loops_hoist_to_outer_preheader) {
  mini::OptimizeOptions options;
  options.inlineCalls = false;
  options.unroll = false;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn nest(base) {\n"
      "  let i = 0;\n"
      "  let total = 0;\n"
      "  while (i < 100) {\n"
      "    let j = 0;\n"
      "    while (j < 100) {\n"
      "      let k = base * 5 + 3;\n"
      "      total = total + k + i + j;\n"
      "      j = j + 1;\n"
      "    }\n"
      "    i = i + 1;\n"
      "  }\n"
      "  return total;\n"
      "}\n"
      "print nest(2);\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.licmHoisted >= 2);
  const std::size_t fmulPos = result.ir.find("fmul");
  const std::size_t outerLoopPos = result.ir.find("while.cond.");
  CHECK_TRUE(fmulPos != std::string::npos);
  CHECK_TRUE(outerLoopPos != std::string::npos);
  CHECK_TRUE(fmulPos < outerLoopPos);  // 从内层跨层外提到外层 preheader
}

TEST(opt_loop_access_analysis_reports_read_only_parallelizable) {
  mini::OptimizeOptions options;
  options.licm = false;  // 保留循环内 load 供分析
  options.analyzeLoopAccess = true;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let a = 5;\n"
      "fn geta() { return a; }\n"
      "let total = 0;\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  total = total + a;\n"
      "  i = i + 1;\n"
      "}\n"
      "print geta() + total;\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(contains(result.loopAccess, "function @main"));
  CHECK_TRUE(contains(result.loopAccess, "loop header=while.cond."));
  CHECK_TRUE(contains(result.loopAccess, "loads : @g."));
  CHECK_TRUE(contains(result.loopAccess, "stores: (none)"));
  CHECK_TRUE(contains(result.loopAccess,
                      "dependence: none (read-only memory)"));
  CHECK_TRUE(contains(result.loopAccess, "parallelizable: yes"));
}

TEST(opt_loop_access_analysis_reports_write_dependence) {
  mini::OptimizeOptions options;
  options.analyzeLoopAccess = true;
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let g = 0;\n"
      "fn readg() { return g; }\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  g = g + 1;\n"
      "  i = i + 1;\n"
      "}\n"
      "print readg();\n"), options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(contains(result.loopAccess, "loads : @g."));
  CHECK_TRUE(contains(result.loopAccess, "stores: @g."));
  CHECK_TRUE(contains(result.loopAccess, "RAW/WAR"));
  CHECK_TRUE(contains(result.loopAccess, "parallelizable: no"));
}

TEST(opt_licm_uses_alias_info_to_hoist_non_aliasing_load) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let a = 5;\n"
      "let b = 0;\n"
      "fn geta() { return a; }\n"
      "fn getb() { return b; }\n"
      "let total = 0;\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  b = b + 1;\n"
      "  total = total + a;\n"
      "  i = i + 1;\n"
      "}\n"
      "print geta() + getb() + total;\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.licmHoisted >= 1);
  const std::size_t loadAMoved = result.ir.find("load double, ptr @g.0");
  const std::size_t loopPos = result.ir.find("while.cond.");
  CHECK_TRUE(loadAMoved != std::string::npos);
  CHECK_TRUE(loopPos != std::string::npos);
  CHECK_TRUE(loadAMoved < loopPos);  // @a 与循环内 store @b 不可别名，可外提
}

TEST(opt_licm_splits_conditional_preheader_edge) {
  const std::string ir =
      "define double @fn.cond(double %arg0) {\n"
      "entry:\n"
      "  %c = fcmp olt double %arg0, 0.0\n"
      "  br i1 %c, label %header, label %exit\n"
      "header:\n"
      "  %i = phi double [ 0.0, %entry ], [ %inext, %latch ]\n"
      "  %acc = phi double [ 0.0, %entry ], [ %accnext, %latch ]\n"
      "  %cond = fcmp olt double %i, 100.0\n"
      "  br i1 %cond, label %body, label %exit2\n"
      "body:\n"
      "  %inv = fmul double %arg0, 3.0\n"
      "  %accnext = fadd double %acc, %inv\n"
      "  br label %latch\n"
      "latch:\n"
      "  %inext = fadd double %i, 1.0\n"
      "  br label %header\n"
      "exit:\n"
      "  ret double 0.0\n"
      "exit2:\n"
      "  ret double %acc\n"
      "}\n";
  mini::OptimizeOptions options;
  options.mem2reg = false;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.gvn = false;
  options.lsr = false;
  options.dce = false;
  const auto result = mini::optimizeLlvmIr(ir, options);
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.licmHoisted >= 1);
  CHECK_TRUE(contains(result.ir, "preheader.licm"));
  CHECK_TRUE(contains(result.ir, "label %preheader.licm"));
  const std::size_t prePos = result.ir.find("preheader.licm");
  const std::size_t fmulPos = result.ir.find("fmul");
  CHECK_TRUE(fmulPos != std::string::npos);
  CHECK_TRUE(prePos < fmulPos);
}

TEST(opt_pipeline_integrates_licm_gvn_lsr_inline) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let g = 7;\n"
      "let h = 0;\n"
      "fn helper(x) { return x * 2 + 1; }\n"
      "fn work(n, base) {\n"
      "  if (n < 0) { return work(n + 1, base); }\n"
      "  let total = 0;\n"
      "  let i = 0;\n"
      "  while (i < 100) {\n"
      "    let k = base * 3 + 7;\n"
      "    let k2 = base * 3 + 7;\n"
      "    h = h + 1;\n"
      "    total = total + k + k2 + i * k + g;\n"
      "    i = i + 1;\n"
      "  }\n"
      "  return total;\n"
      "}\n"
      "print helper(3) + g + h + work(0, 5);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.inlinedCalls >= 1);   // helper 内联
  CHECK_TRUE(result.gvnRedundant >= 1);   // k / k2 公共子表达式
  CHECK_TRUE(result.licmHoisted >= 1);    // 不变量 + load g 外提
  CHECK_TRUE(result.lsrReduced >= 1);     // i * k 强度削减
  CHECK_FALSE(contains(result.ir, "define double @fn.helper"));
}

TEST(opt_lsr_replaces_induction_multiplication) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let total = 0;\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  total = total + i * 2;\n"
      "  i = i + 1;\n"
      "}\n"
      "print total;\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.lsrReduced >= 1);
  CHECK_EQ(countOccurrences(result.ir, "fmul"), static_cast<std::size_t>(0));
  CHECK_TRUE(contains(result.ir, "phi double"));
}

TEST(opt_nested_loop_unrolls_inner_only) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "let total = 0;\n"
      "let i = 0;\n"
      "while (i < 100) {\n"
      "  let j = 0;\n"
      "  while (j < 4) {\n"
      "    total = total + i + j;\n"
      "    j = j + 1;\n"
      "  }\n"
      "  i = i + 1;\n"
      "}\n"
      "print total;\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.unrolledLoops >= 1);
  CHECK_EQ(result.unrolledIterations, 4);
  CHECK_TRUE(contains(result.ir, "phi double"));
  CHECK_TRUE(contains(result.ir, "br i1"));
}

TEST(opt_folds_functions_without_breaking_cfg) {
  const auto result = mini::optimizeLlvmIr(emitIr(
      "fn add(a, b) { return a + b; }\n"
      "print add(2, 3.5);\n"));
  CHECK_TRUE(result.ir.size() > 0);
  CHECK_TRUE(result.inlinedCalls >= 1);
  CHECK_TRUE(contains(result.ir, "double 5.5"));
  CHECK_FALSE(contains(result.ir, "define double @fn.add"));
}

TEST(opt_liveness_report_on_raw_ir) {
  const std::string ir = emitIr(
      "let x = 1;\n"
      "print x;\n");
  CHECK_TRUE(ir.size() > 0);

  mini::OptimizeOptions options;
  options.mem2reg = false;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.gvn = false;
  options.licm = false;
  options.lsr = false;
  options.dce = false;
  options.analyzeLiveness = true;
  const auto result = mini::optimizeLlvmIr(ir, options);

  CHECK_EQ(result.folded, 0);
  CHECK_EQ(result.removed, 0);
  CHECK_TRUE(contains(result.liveness, "function @main"));
  CHECK_TRUE(contains(result.liveness,
                      "block entry: live_in = { %t0, @g.0 } live_out = { }"));
}

TEST(opt_liveness_report_with_branches_and_phi) {
  const std::string ir = emitIr(
      "fn sign(x) { if (x > 0) { return 1; } else { return -1; } }\n"
      "print sign(2);\n");
  CHECK_TRUE(ir.size() > 0);

  mini::OptimizeOptions options;
  options.mem2reg = false;
  options.inlineCalls = false;
  options.unroll = false;
  options.fold = false;
  options.gvn = false;
  options.licm = false;
  options.lsr = false;
  options.dce = false;
  options.analyzeLiveness = true;
  const auto result = mini::optimizeLlvmIr(ir, options);
  CHECK_TRUE(contains(result.liveness, "function @main"));
  CHECK_TRUE(contains(result.liveness, "function @fn.sign"));
  CHECK_TRUE(contains(result.liveness, "block entry:"));
  CHECK_TRUE(contains(result.liveness, "block if.then."));
  CHECK_TRUE(contains(result.liveness, "block if.else."));
  CHECK_TRUE(contains(result.liveness, "live_in = {"));
  CHECK_TRUE(contains(result.liveness, "live_out = {"));
}
