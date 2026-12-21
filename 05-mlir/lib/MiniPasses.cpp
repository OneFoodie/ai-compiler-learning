#include "mini/Passes.h"

#include "mini/Dialect.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/Linalg/IR/Linalg.h"
#include "mlir/Dialect/Linalg/Transforms/Transforms.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/Dialect/Tensor/IR/Tensor.h"
#include "mlir/Dialect/Vector/IR/VectorOps.h"
#include "mlir/IR/AffineMap.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassRegistry.h"
#include "mlir/Transforms/DialectConversion.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/STLExtras.h"

#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <utility>

using namespace mlir;
namespace mini_dialect = ::mlir::mini;

namespace mini {
namespace {

//===----------------------------------------------------------------------===//
// 公共工具
//===----------------------------------------------------------------------===//

std::optional<int32_t> getConstInt(Value value) {
  if (auto constant = value.getDefiningOp<mini_dialect::ConstantOp>())
    return static_cast<int32_t>(constant.getValueAttr().getInt());
  if (auto constant = value.getDefiningOp<arith::ConstantOp>()) {
    if (auto integer = dyn_cast<IntegerAttr>(constant.getValue()))
      return static_cast<int32_t>(integer.getInt());
  }
  return std::nullopt;
}

mini_dialect::ConstantOp makeMiniConstant(PatternRewriter &rewriter, Location loc,
                                  int32_t value) {
  return mini_dialect::ConstantOp::create(rewriter, loc, value);
}

//===----------------------------------------------------------------------===//
// 模式重写：常量折叠 + 代数化简
//===----------------------------------------------------------------------===//

using BinaryFoldFn =
    std::function<std::optional<int32_t>(int32_t, int32_t)>;

template <typename OpTy>
class FoldBinaryConstPattern : public OpRewritePattern<OpTy> {
public:
  FoldBinaryConstPattern(MLIRContext *context, BinaryFoldFn fn)
      : OpRewritePattern<OpTy>(context), fn(std::move(fn)) {}

  LogicalResult matchAndRewrite(OpTy op,
                                PatternRewriter &rewriter) const override {
    auto lhs = getConstInt(op.getLhs());
    auto rhs = getConstInt(op.getRhs());
    if (!lhs || !rhs) return failure();

    std::optional<int32_t> folded = fn(*lhs, *rhs);
    if (!folded) return failure();

    auto constant = makeMiniConstant(rewriter, op.getLoc(), *folded);
    rewriter.replaceOp(op, constant.getResult());
    return success();
  }

private:
  BinaryFoldFn fn;
};

class AddZeroPattern : public OpRewritePattern<mini_dialect::AddOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::AddOp op,
                                PatternRewriter &rewriter) const override {
    if (auto rhs = getConstInt(op.getRhs()); rhs && *rhs == 0) {
      rewriter.replaceOp(op, op.getLhs());
      return success();
    }
    if (auto lhs = getConstInt(op.getLhs()); lhs && *lhs == 0) {
      rewriter.replaceOp(op, op.getRhs());
      return success();
    }
    return failure();
  }
};

class SubZeroPattern : public OpRewritePattern<mini_dialect::SubOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::SubOp op,
                                PatternRewriter &rewriter) const override {
    if (auto rhs = getConstInt(op.getRhs()); rhs && *rhs == 0) {
      rewriter.replaceOp(op, op.getLhs());
      return success();
    }
    return failure();
  }
};

class SubSelfPattern : public OpRewritePattern<mini_dialect::SubOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::SubOp op,
                                PatternRewriter &rewriter) const override {
    if (op.getLhs() != op.getRhs()) return failure();
    auto zero = makeMiniConstant(rewriter, op.getLoc(), 0);
    rewriter.replaceOp(op, zero.getResult());
    return success();
  }
};

class MulZeroPattern : public OpRewritePattern<mini_dialect::MulOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::MulOp op,
                                PatternRewriter &rewriter) const override {
    auto lhs = getConstInt(op.getLhs());
    auto rhs = getConstInt(op.getRhs());
    if ((lhs && *lhs == 0) || (rhs && *rhs == 0)) {
      auto zero = makeMiniConstant(rewriter, op.getLoc(), 0);
      rewriter.replaceOp(op, zero.getResult());
      return success();
    }
    return failure();
  }
};

class MulOnePattern : public OpRewritePattern<mini_dialect::MulOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::MulOp op,
                                PatternRewriter &rewriter) const override {
    if (auto rhs = getConstInt(op.getRhs()); rhs && *rhs == 1) {
      rewriter.replaceOp(op, op.getLhs());
      return success();
    }
    if (auto lhs = getConstInt(op.getLhs()); lhs && *lhs == 1) {
      rewriter.replaceOp(op, op.getRhs());
      return success();
    }
    return failure();
  }
};

class DivOnePattern : public OpRewritePattern<mini_dialect::DivOp> {
public:
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::DivOp op,
                                PatternRewriter &rewriter) const override {
    if (auto rhs = getConstInt(op.getRhs()); rhs && *rhs == 1) {
      rewriter.replaceOp(op, op.getLhs());
      return success();
    }
    return failure();
  }
};

//===----------------------------------------------------------------------===//
// mini-const-prop：常量折叠 + 常量传播 + 代数化简
//===----------------------------------------------------------------------===//

struct MiniConstPropPass
    : public PassWrapper<MiniConstPropPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniConstPropPass)

  StringRef getArgument() const final { return "mini-const-prop"; }
  StringRef getDescription() const final {
    return "Fold/canonicalize mini arithmetic constants and identities";
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<AddZeroPattern, SubZeroPattern, SubSelfPattern,
                 MulZeroPattern, MulOnePattern, DivOnePattern>(&getContext());

    patterns.add<FoldBinaryConstPattern<mini_dialect::AddOp>>(
        &getContext(),
        [](int32_t lhs, int32_t rhs) -> std::optional<int32_t> {
          return static_cast<int32_t>(static_cast<uint32_t>(lhs) +
                                      static_cast<uint32_t>(rhs));
        });
    patterns.add<FoldBinaryConstPattern<mini_dialect::SubOp>>(
        &getContext(),
        [](int32_t lhs, int32_t rhs) -> std::optional<int32_t> {
          return static_cast<int32_t>(static_cast<uint32_t>(lhs) -
                                      static_cast<uint32_t>(rhs));
        });
    patterns.add<FoldBinaryConstPattern<mini_dialect::MulOp>>(
        &getContext(),
        [](int32_t lhs, int32_t rhs) -> std::optional<int32_t> {
          return static_cast<int32_t>(static_cast<uint32_t>(lhs) *
                                      static_cast<uint32_t>(rhs));
        });
    patterns.add<FoldBinaryConstPattern<mini_dialect::DivOp>>(
        &getContext(),
        [](int32_t lhs, int32_t rhs) -> std::optional<int32_t> {
          if (rhs == 0) return std::nullopt;
          if (lhs == std::numeric_limits<int32_t>::min() && rhs == -1)
            return lhs;
          return lhs / rhs;
        });

    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

//===----------------------------------------------------------------------===//
// mini-cse：块内 CSE（支持 add/mul 交换律与常量去重）
//===----------------------------------------------------------------------===//

bool sameOperands(Value a1, Value b1, Value a2, Value b2, bool commutative) {
  if (a1 == a2 && b1 == b2) return true;
  return commutative && a1 == b2 && b1 == a2;
}

std::optional<Value> findEquivalent(Operation *op,
                                    const SmallVector<Operation *> &prior) {
  if (auto constant = dyn_cast<mini_dialect::ConstantOp>(op)) {
    int64_t value = constant.getValueAttr().getInt();
    for (Operation *other : prior) {
      if (auto otherConst = dyn_cast<mini_dialect::ConstantOp>(other))
        if (otherConst.getValueAttr().getInt() == value)
          return otherConst.getResult();
    }
    return std::nullopt;
  }

  bool commutative = isa<mini_dialect::AddOp, mini_dialect::MulOp>(op);
  Value lhs, rhs;
  if (auto add = dyn_cast<mini_dialect::AddOp>(op)) {
    lhs = add.getLhs();
    rhs = add.getRhs();
  } else if (auto mul = dyn_cast<mini_dialect::MulOp>(op)) {
    lhs = mul.getLhs();
    rhs = mul.getRhs();
  } else if (auto sub = dyn_cast<mini_dialect::SubOp>(op)) {
    lhs = sub.getLhs();
    rhs = sub.getRhs();
  } else if (auto div = dyn_cast<mini_dialect::DivOp>(op)) {
    lhs = div.getLhs();
    rhs = div.getRhs();
  } else {
    return std::nullopt;
  }

  for (Operation *other : prior) {
    if (other->getName() != op->getName()) continue;
    Value otherLhs, otherRhs;
    if (other->getNumOperands() != 2) continue;
    otherLhs = other->getOperand(0);
    otherRhs = other->getOperand(1);
    if (other->getResult(0).getType() != op->getResult(0).getType()) continue;
    if (sameOperands(lhs, rhs, otherLhs, otherRhs, commutative))
      return other->getResult(0);
  }
  return std::nullopt;
}

bool isCSECandidate(Operation *op) {
  return isa<mini_dialect::ConstantOp, mini_dialect::AddOp, mini_dialect::SubOp, mini_dialect::MulOp,
             mini_dialect::DivOp>(op);
}

struct MiniCSEPass : public PassWrapper<MiniCSEPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniCSEPass)

  StringRef getArgument() const final { return "mini-cse"; }
  StringRef getDescription() const final {
    return "Eliminate duplicate mini arithmetic/constant ops in each block";
  }

  void processRegion(Region &region) {
    for (Block &block : region) {
      SmallVector<Operation *> prior;
      for (Operation &op : llvm::make_early_inc_range(block)) {
        for (Region &nested : op.getRegions()) processRegion(nested);

        if (!isCSECandidate(&op)) continue;
        if (auto existing = findEquivalent(&op, prior)) {
          op.getResult(0).replaceAllUsesWith(*existing);
          op.erase();
          continue;
        }
        prior.push_back(&op);
      }
    }
  }

  void runOnOperation() override {
    processRegion(getOperation()->getRegion(0));
  }
};

//===----------------------------------------------------------------------===//
// mini-dce：删除无副作用且结果未使用的指令
//===----------------------------------------------------------------------===//

struct MiniDCEPass : public PassWrapper<MiniDCEPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniDCEPass)

  StringRef getArgument() const final { return "mini-dce"; }
  StringRef getDescription() const final {
    return "Eliminate trivially dead operations";
  }

  void runOnOperation() override {
    bool changed = true;
    ModuleOp module = getOperation();
    while (changed) {
      changed = false;
      SmallVector<Operation *> dead;
      module.walk([&](Operation *op) {
        if (op == module.getOperation()) return;
        if (isa<func::FuncOp>(op)) return;
        if (op->getNumResults() == 0) return;
        if (isOpTriviallyDead(op)) dead.push_back(op);
      });
      for (Operation *op : dead) {
        if (op && isOpTriviallyDead(op)) {
          op->erase();
          changed = true;
        }
      }
    }
  }
};

//===----------------------------------------------------------------------===//
// mini-lower-to-arith：mini 算术 -> arith dialect，保留 mini.print
//===----------------------------------------------------------------------===//

struct ConstantLowering : public OpRewritePattern<mini_dialect::ConstantOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::ConstantOp op,
                                PatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::ConstantOp>(
        op, op.getResult().getType(), op.getValueAttr());
    return success();
  }
};

struct AddLowering : public OpRewritePattern<mini_dialect::AddOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::AddOp op,
                                PatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::AddIOp>(op, op.getLhs(), op.getRhs());
    return success();
  }
};

struct SubLowering : public OpRewritePattern<mini_dialect::SubOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::SubOp op,
                                PatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::SubIOp>(op, op.getLhs(), op.getRhs());
    return success();
  }
};

struct MulLowering : public OpRewritePattern<mini_dialect::MulOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::MulOp op,
                                PatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::MulIOp>(op, op.getLhs(), op.getRhs());
    return success();
  }
};

struct DivLowering : public OpRewritePattern<mini_dialect::DivOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::DivOp op,
                                PatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::DivSIOp>(op, op.getLhs(), op.getRhs());
    return success();
  }
};

struct MiniLowerToArithPass
    : public PassWrapper<MiniLowerToArithPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniLowerToArithPass)

  StringRef getArgument() const final { return "mini-lower-to-arith"; }
  StringRef getDescription() const final {
    return "Lower mini arithmetic operations to the arith dialect";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect>();
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<ConstantLowering, AddLowering, SubLowering, MulLowering,
                 DivLowering>(&getContext());

    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

//===----------------------------------------------------------------------===//
// mini-lower-print：mini.print -> 外部运行时函数 func.call @mini_print_i32
//===----------------------------------------------------------------------===//

struct MiniLowerPrintPass
    : public PassWrapper<MiniLowerPrintPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniLowerPrintPass)

  StringRef getArgument() const final { return "mini-lower-print"; }
  StringRef getDescription() const final {
    return "Lower mini.print to func.call @mini_print_i32(i32)";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<func::FuncDialect>();
  }

  void runOnOperation() override {
    ModuleOp module = getOperation();
    SmallVector<mini_dialect::PrintOp> prints;
    module.walk([&](mini_dialect::PrintOp op) { prints.push_back(op); });
    if (prints.empty()) return;

    if (!module.lookupSymbol<func::FuncOp>("mini_print_i32")) {
      OpBuilder builder(&getContext());
      builder.setInsertionPointToEnd(module.getBody());
      auto funcType = builder.getFunctionType({builder.getI32Type()}, {});
      auto decl = func::FuncOp::create(builder, module.getLoc(),
                                       "mini_print_i32", funcType);
      decl.setPrivate();
    }

    for (auto print : prints) {
      OpBuilder builder(print);
      func::CallOp::create(
          builder, print.getLoc(), TypeRange{},
          SymbolRefAttr::get(&getContext(), "mini_print_i32"),
          ValueRange{print.getInput()});
      print.erase();
    }
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-fuse：融合 matmul + bias_add + relu / bias_add + relu
//===----------------------------------------------------------------------===//

struct MatmulBiasReluFusionPattern
    : public OpRewritePattern<mini_dialect::ReluOp> {
  MatmulBiasReluFusionPattern(MLIRContext *context)
      : OpRewritePattern(context, PatternBenefit(2)) {}

  LogicalResult matchAndRewrite(mini_dialect::ReluOp op,
                                PatternRewriter &rewriter) const override {
    auto biasAdd = op.getInput().getDefiningOp<mini_dialect::BiasAddOp>();
    if (!biasAdd) return failure();
    if (!biasAdd->getResult(0).hasOneUse()) return failure();

    auto matmul = biasAdd.getInput().getDefiningOp<mini_dialect::MatmulOp>();
    if (!matmul) return failure();
    if (!matmul->getResult(0).hasOneUse()) return failure();

    auto fused = mini_dialect::FusedMatmulBiasReluOp::create(
        rewriter, op.getLoc(), op.getResult().getType(), matmul.getLhs(),
        matmul.getRhs(), biasAdd.getBias());
    rewriter.replaceOp(op, fused.getResult());
    rewriter.eraseOp(biasAdd);
    rewriter.eraseOp(matmul);
    return success();
  }
};

struct BiasReluFusionPattern
    : public OpRewritePattern<mini_dialect::ReluOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(mini_dialect::ReluOp op,
                                PatternRewriter &rewriter) const override {
    auto biasAdd = op.getInput().getDefiningOp<mini_dialect::BiasAddOp>();
    if (!biasAdd) return failure();
    if (!biasAdd->getResult(0).hasOneUse()) return failure();

    auto fused = mini_dialect::FusedBiasReluOp::create(
        rewriter, op.getLoc(), op.getResult().getType(), biasAdd.getInput(),
        biasAdd.getBias());
    rewriter.replaceOp(op, fused.getResult());
    rewriter.eraseOp(biasAdd);
    return success();
  }
};

struct MiniFusePass
    : public PassWrapper<MiniFusePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniFusePass)

  StringRef getArgument() const final { return "mini-fuse"; }
  StringRef getDescription() const final {
    return "Fuse mini.matmul + mini.bias_add + mini.relu or mini.bias_add + "
           "mini.relu into fused mini ops";
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<MatmulBiasReluFusionPattern, BiasReluFusionPattern>(
        &getContext());
    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-quant-propagate：融合 quantize -> qmatmul -> dequantize
//===----------------------------------------------------------------------===//

struct QuantizedLinearFusionPattern
    : public OpRewritePattern<mini_dialect::DequantizeOp> {
  using OpRewritePattern::OpRewritePattern;

  LogicalResult matchAndRewrite(mini_dialect::DequantizeOp op,
                                PatternRewriter &rewriter) const override {
    auto qmatmul = op.getInput().getDefiningOp<mini_dialect::QMatmulOp>();
    if (!qmatmul) return failure();
    if (!qmatmul->getResult(0).hasOneUse()) return failure();

    auto quantize = qmatmul.getLhs().getDefiningOp<mini_dialect::QuantizeOp>();
    if (!quantize) return failure();
    if (!quantize->getResult(0).hasOneUse()) return failure();

    // 量化参数必须一致：quantize 产生 i8 时使用的 zero_point 应与
    // qmatmul 左输入 zero_point 相同，否则无法安全合并。
    if (quantize.getZeroPointAttr().getInt() !=
        qmatmul.getLhsZeroPointAttr().getInt())
      return failure();

    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    auto fused = mini_dialect::QuantizedLinearOp::create(
        rewriter, op.getLoc(), resultType, quantize.getInput(),
        qmatmul.getRhs(), quantize.getScaleAttr(),
        quantize.getZeroPointAttr(), qmatmul.getRhsZeroPointAttr(),
        op.getScaleAttr(), op.getZeroPointAttr());
    rewriter.replaceOp(op, fused.getResult());
    rewriter.eraseOp(qmatmul);
    rewriter.eraseOp(quantize);
    return success();
  }
};

struct MiniQuantPropagatePass
    : public PassWrapper<MiniQuantPropagatePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniQuantPropagatePass)

  StringRef getArgument() const final { return "mini-quant-propagate"; }
  StringRef getDescription() const final {
    return "Propagate quantization attributes and fuse quantize -> qmatmul -> "
           "dequantize into mini.quantized_linear";
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<QuantizedLinearFusionPattern>(&getContext());
    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-linalg-fuse：基于上游 Linalg 融合模式合并 elementwise generic
//===----------------------------------------------------------------------===//

struct MiniLinalgFusePass
    : public PassWrapper<MiniLinalgFusePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniLinalgFusePass)

  StringRef getArgument() const final { return "mini-linalg-fuse"; }
  StringRef getDescription() const final {
    return "Fuse adjacent elementwise linalg.generic operations on tensors";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect, linalg::LinalgDialect,
                    tensor::TensorDialect>();
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    linalg::populateElementwiseOpsFusionPatterns(
        patterns, [](OpOperand *) { return true; });
    linalg::populateEraseUnusedOperandsAndResultsPatterns(patterns);
    linalg::populateEraseUnnecessaryInputsPatterns(patterns);
    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-tile：对 linalg.matmul / linalg.generic 做固定 1x1x... 分块
//===----------------------------------------------------------------------===//

struct MiniTilePass
    : public PassWrapper<MiniTilePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniTilePass)

  StringRef getArgument() const final { return "mini-tile"; }
  StringRef getDescription() const final {
    return "Tile linalg.matmul and linalg.generic ops with fixed unit tile "
           "sizes for demonstration";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect, scf::SCFDialect,
                    linalg::LinalgDialect, tensor::TensorDialect>();
  }

  void runOnOperation() override {
    SmallVector<Operation *> candidates;
    getOperation().walk([&](Operation *op) {
      if (!isa<linalg::MatmulOp, linalg::GenericOp>(op)) return;
      if (cast<linalg::LinalgOp>(op).getNumLoops() < 2) return;
      candidates.push_back(op);
    });

    IRRewriter rewriter(&getContext());
    for (Operation *op : candidates) {
      if (!op->getBlock()) continue;
      auto linalgOp = cast<linalg::LinalgOp>(op);
      linalg::LinalgTilingOptions options;
      SmallVector<int64_t> tileSizes(linalgOp.getNumLoops(), 1);
      options.setTileSizes(tileSizes);

      FailureOr<linalg::TiledLinalgOp> tiled =
          linalg::tileLinalgOp(rewriter, linalgOp, options);
      if (failed(tiled)) continue;

      if (!tiled->tensorResults.empty())
        rewriter.replaceOp(op, ValueRange(tiled->tensorResults));
      else
        rewriter.eraseOp(op);
    }
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-vectorize：尝试用 Linalg vectorizer 向量化 linalg op
//===----------------------------------------------------------------------===//

struct MiniVectorizePass
    : public PassWrapper<MiniVectorizePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniVectorizePass)

  StringRef getArgument() const final { return "mini-vectorize"; }
  StringRef getDescription() const final {
    return "Attempt to vectorize linalg.matmul / linalg.generic using the "
           "MLIR Linalg vectorizer";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect, linalg::LinalgDialect,
                    tensor::TensorDialect, vector::VectorDialect>();
  }

  void runOnOperation() override {
    SmallVector<Operation *> candidates;
    getOperation().walk([&](Operation *op) {
      if (!isa<linalg::MatmulOp, linalg::GenericOp>(op)) return;
      if (!linalg::hasVectorizationImpl(op)) return;
      candidates.push_back(op);
    });

    IRRewriter rewriter(&getContext());
    for (Operation *op : candidates) {
      if (!op->getBlock()) continue;
      FailureOr<linalg::VectorizationResult> result =
          linalg::vectorize(rewriter, op, /*inputVectorSizes=*/{});
      if (failed(result)) continue;
      if (!result->replacements.empty())
        rewriter.replaceOp(op, result->replacements);
      else
        rewriter.eraseOp(op);
    }
  }
};

//===----------------------------------------------------------------------===//
// P3-6 mini-buffer-reuse：基于块内 liveness 的 memref.alloc 复用
//===----------------------------------------------------------------------===//

struct MiniBufferReusePass
    : public PassWrapper<MiniBufferReusePass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniBufferReusePass)

  StringRef getArgument() const final { return "mini-buffer-reuse"; }
  StringRef getDescription() const final {
    return "Reuse dead memref.alloc buffers in the same block based on "
           "liveness analysis";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<memref::MemRefDialect>();
  }

  void runOnOperation() override {
    ModuleOp module = getOperation();
    for (func::FuncOp func : module.getOps<func::FuncOp>()) {
      for (Block &block : func.getBody()) {
        SmallVector<memref::AllocOp> allocs;
        DenseMap<Operation *, unsigned> order;
        SmallVector<Operation *> ops;
        for (Operation &op : block) {
          order[&op] = ops.size();
          ops.push_back(&op);
        }
        for (Operation *op : ops) {
          if (auto alloc = dyn_cast<memref::AllocOp>(op)) allocs.push_back(alloc);
        }
        if (allocs.size() < 2) continue;

        DenseSet<Value> allocValues;
        for (memref::AllocOp alloc : allocs)
          allocValues.insert(alloc.getResult());

        DenseSet<Value> deallocated;
        DenseMap<Value, unsigned> lastUse;
        for (Operation *top : ops) {
          unsigned idx = order[top];
          top->walk([&](Operation *nested) {
            if (auto dealloc = dyn_cast<memref::DeallocOp>(nested))
              deallocated.insert(dealloc.getMemref());
            for (Value operand : nested->getOperands()) {
              if (allocValues.contains(operand))
                lastUse[operand] = std::max(lastUse.lookup(operand), idx);
            }
          });
        }

        SmallVector<memref::AllocOp> pool;
        for (memref::AllocOp current : allocs) {
          if (!current->getBlock()) continue;
          if (deallocated.contains(current.getResult())) continue;

          unsigned currentIndex = order.lookup(current.getOperation());
          memref::AllocOp replacement;
          for (memref::AllocOp candidate : pool) {
            if (!candidate->getBlock()) continue;
            if (candidate.getType() != current.getType()) continue;
            if (candidate->getAttr("alignment") != current->getAttr("alignment"))
              continue;
            auto it = lastUse.find(candidate.getResult());
            if (it == lastUse.end() || it->second >= currentIndex) continue;
            replacement = candidate;
            break;
          }

          if (!replacement) {
            pool.push_back(current);
            continue;
          }

          unsigned currentLastUse =
              lastUse.contains(current.getResult())
                  ? lastUse.lookup(current.getResult())
                  : currentIndex;
          lastUse[replacement.getResult()] =
              std::max(lastUse.lookup(replacement.getResult()), currentLastUse);
          current.getResult().replaceAllUsesWith(replacement.getResult());
          current.erase();
        }
      }
    }
  }
};

//===----------------------------------------------------------------------===//
// mini-lower-tensor：AI ops -> linalg / tensor（shape/dtype 在 verifier 已校验）
//===----------------------------------------------------------------------===//

Value makeF32Constant(OpBuilder &builder, Location loc, float value) {
  return arith::ConstantOp::create(builder, loc, builder.getF32Type(),
                                   builder.getF32FloatAttr(value));
}

Value makeI32Constant(OpBuilder &builder, Location loc, int32_t value) {
  return arith::ConstantOp::create(builder, loc, builder.getI32Type(),
                                   builder.getI32IntegerAttr(value));
}

Value makeEmptyTensor(OpBuilder &builder, Location loc,
                      RankedTensorType type) {
  return tensor::EmptyOp::create(builder, loc, type.getShape(),
                                 type.getElementType());
}

Value lowerMatmulToLinalg(OpBuilder &builder, Location loc, Value lhs,
                          Value rhs, RankedTensorType resultType) {
  Type elemType = resultType.getElementType();
  Value empty = makeEmptyTensor(builder, loc, resultType);
  Value zero = arith::ConstantOp::create(builder, loc, elemType,
                                         builder.getFloatAttr(elemType, 0.0));
  Value init = linalg::FillOp::create(builder, loc, ValueRange{zero},
                                      ValueRange{empty})
                   .getResult(0);
  auto matmul = linalg::MatmulOp::create(
      builder, loc, resultType, ValueRange{lhs, rhs}, ValueRange{init});
  return matmul.getResult(0);
}

Value lowerBiasReluToLinalg(OpBuilder &builder, Location loc, Value input,
                            Value bias, RankedTensorType resultType) {
  MLIRContext *context = builder.getContext();
  Type elemType = resultType.getElementType();
  Value empty = makeEmptyTensor(builder, loc, resultType);
  Value zero = arith::ConstantOp::create(builder, loc, elemType,
                                         builder.getFloatAttr(elemType, 0.0));
  AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
  AffineMap biasMap =
      AffineMap::get(2, 0, {getAffineDimExpr(1, context)}, context);
  SmallVector<AffineMap, 3> indexingMaps{identity, biasMap, identity};
  SmallVector<utils::IteratorType, 2> iteratorTypes(
      2, utils::IteratorType::parallel);

  auto generic = linalg::GenericOp::create(
      builder, loc, resultType, ValueRange{input, bias}, ValueRange{empty},
      indexingMaps, iteratorTypes,
      [zero](OpBuilder &b, Location l, ValueRange args) {
        Value sum = arith::AddFOp::create(b, l, args[0], args[1]);
        Value relu = arith::MaxNumFOp::create(b, l, sum, zero);
        linalg::YieldOp::create(b, l, relu);
      });
  return generic.getResult(0);
}

Value lowerQuantizeToLinalg(OpBuilder &builder, Location loc, Value input,
                            RankedTensorType resultType, float scaleValue,
                            int32_t zeroPoint) {
  MLIRContext *context = builder.getContext();
  Value scale = makeF32Constant(builder, loc, scaleValue);
  Value zp = makeI32Constant(builder, loc, zeroPoint);
  Value minValue = makeI32Constant(builder, loc, -128);
  Value maxValue = makeI32Constant(builder, loc, 127);
  Value empty = makeEmptyTensor(builder, loc, resultType);

  AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
  SmallVector<AffineMap, 2> indexingMaps{identity, identity};
  SmallVector<utils::IteratorType, 2> iteratorTypes(
      2, utils::IteratorType::parallel);

  auto generic = linalg::GenericOp::create(
      builder, loc, resultType, ValueRange{input}, ValueRange{empty},
      indexingMaps, iteratorTypes,
      [=](OpBuilder &b, Location l, ValueRange args) {
        // q = clamp(roundeven(x / scale) + zero_point, -128, 127)
        Value scaled = arith::DivFOp::create(b, l, args[0], scale);
        Value rounded = math::RoundEvenOp::create(b, l, scaled);
        Value asInt = arith::FPToSIOp::create(b, l, b.getI32Type(), rounded);
        Value shifted = arith::AddIOp::create(b, l, asInt, zp);
        Value clamped = arith::MinSIOp::create(b, l, shifted, maxValue);
        clamped = arith::MaxSIOp::create(b, l, clamped, minValue);
        Value narrowed = arith::TruncIOp::create(b, l, b.getI8Type(), clamped);
        linalg::YieldOp::create(b, l, narrowed);
      });
  return generic.getResult(0);
}

Value lowerDequantizeToLinalg(OpBuilder &builder, Location loc, Value input,
                              RankedTensorType inputType,
                              RankedTensorType resultType, float scaleValue,
                              int32_t zeroPoint) {
  MLIRContext *context = builder.getContext();
  bool inputIsI8 = inputType.getElementType().isInteger(8);
  Value scale = makeF32Constant(builder, loc, scaleValue);
  Value zp = makeI32Constant(builder, loc, zeroPoint);
  Value empty = makeEmptyTensor(builder, loc, resultType);

  AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
  SmallVector<AffineMap, 2> indexingMaps{identity, identity};
  SmallVector<utils::IteratorType, 2> iteratorTypes(
      2, utils::IteratorType::parallel);

  auto generic = linalg::GenericOp::create(
      builder, loc, resultType, ValueRange{input}, ValueRange{empty},
      indexingMaps, iteratorTypes,
      [=](OpBuilder &b, Location l, ValueRange args) {
        // x = (q - zero_point) * scale
        Value widened = args[0];
        if (inputIsI8)
          widened = arith::ExtSIOp::create(b, l, b.getI32Type(), args[0]);
        Value shifted = arith::SubIOp::create(b, l, widened, zp);
        Value asFloat =
            arith::SIToFPOp::create(b, l, b.getF32Type(), shifted);
        Value dequantized = arith::MulFOp::create(b, l, asFloat, scale);
        linalg::YieldOp::create(b, l, dequantized);
      });
  return generic.getResult(0);
}

Value lowerQMatmulToLinalg(OpBuilder &builder, Location loc, Value lhs,
                           Value rhs, RankedTensorType resultType,
                           int32_t lhsZeroPoint, int32_t rhsZeroPoint) {
  Value empty = makeEmptyTensor(builder, loc, resultType);
  Value zero = makeI32Constant(builder, loc, 0);
  Value init = linalg::FillOp::create(builder, loc, ValueRange{zero},
                                      ValueRange{empty})
                   .getResult(0);
  Value lhsZp = makeI32Constant(builder, loc, lhsZeroPoint);
  Value rhsZp = makeI32Constant(builder, loc, rhsZeroPoint);
  auto qmatmul = linalg::QuantizedMatmulOp::create(
      builder, loc, resultType, ValueRange{lhs, rhs, lhsZp, rhsZp},
      ValueRange{init});
  return qmatmul.getResult(0);
}

struct MatmulLowering : public OpRewritePattern<mini_dialect::MatmulOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::MatmulOp op,
                                PatternRewriter &rewriter) const override {
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Value result = lowerMatmulToLinalg(rewriter, op.getLoc(), op.getLhs(),
                                       op.getRhs(), resultType);
    rewriter.replaceOp(op, result);
    return success();
  }
};

struct BiasAddLowering : public OpRewritePattern<mini_dialect::BiasAddOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::BiasAddOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    MLIRContext *context = rewriter.getContext();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());

    Value empty = makeEmptyTensor(rewriter, loc, resultType);
    AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
    AffineMap biasMap =
        AffineMap::get(2, 0, {getAffineDimExpr(1, context)}, context);
    SmallVector<AffineMap, 3> indexingMaps{identity, biasMap, identity};
    SmallVector<utils::IteratorType, 2> iteratorTypes(
        2, utils::IteratorType::parallel);

    auto generic = linalg::GenericOp::create(
        rewriter, loc, resultType,
        ValueRange{op.getInput(), op.getBias()}, ValueRange{empty}, indexingMaps,
        iteratorTypes,
        [](OpBuilder &builder, Location loc, ValueRange args) {
          Value sum = arith::AddFOp::create(builder, loc, args[0], args[1]);
          linalg::YieldOp::create(builder, loc, sum);
        });
    rewriter.replaceOp(op, generic.getResult(0));
    return success();
  }
};

struct ReluLowering : public OpRewritePattern<mini_dialect::ReluOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::ReluOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    MLIRContext *context = rewriter.getContext();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Type elemType = resultType.getElementType();

    Value empty = makeEmptyTensor(rewriter, loc, resultType);
    Value zero = arith::ConstantOp::create(
        rewriter, loc, elemType, rewriter.getFloatAttr(elemType, 0.0));
    AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
    SmallVector<AffineMap, 2> indexingMaps{identity, identity};
    SmallVector<utils::IteratorType, 2> iteratorTypes(
        2, utils::IteratorType::parallel);

    auto generic = linalg::GenericOp::create(
        rewriter, loc, resultType, ValueRange{op.getInput()}, ValueRange{empty},
        indexingMaps, iteratorTypes,
        [zero](OpBuilder &builder, Location loc, ValueRange args) {
          Value relu =
              arith::MaxNumFOp::create(builder, loc, args[0], zero);
          linalg::YieldOp::create(builder, loc, relu);
        });
    rewriter.replaceOp(op, generic.getResult(0));
    return success();
  }
};

struct QuantizeLowering : public OpRewritePattern<mini_dialect::QuantizeOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::QuantizeOp op,
                                PatternRewriter &rewriter) const override {
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    float scaleValue =
        static_cast<float>(op.getScaleAttr().getValueAsDouble());
    int32_t zeroPoint =
        static_cast<int32_t>(op.getZeroPointAttr().getInt());
    Value result = lowerQuantizeToLinalg(rewriter, op.getLoc(), op.getInput(),
                                         resultType, scaleValue, zeroPoint);
    rewriter.replaceOp(op, result);
    return success();
  }
};

struct DequantizeLowering
    : public OpRewritePattern<mini_dialect::DequantizeOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::DequantizeOp op,
                                PatternRewriter &rewriter) const override {
    auto inputType = cast<RankedTensorType>(op.getInput().getType());
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    float scaleValue =
        static_cast<float>(op.getScaleAttr().getValueAsDouble());
    int32_t zeroPoint =
        static_cast<int32_t>(op.getZeroPointAttr().getInt());
    Value result = lowerDequantizeToLinalg(
        rewriter, op.getLoc(), op.getInput(), inputType, resultType, scaleValue,
        zeroPoint);
    rewriter.replaceOp(op, result);
    return success();
  }
};

struct QMatmulLowering : public OpRewritePattern<mini_dialect::QMatmulOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::QMatmulOp op,
                                PatternRewriter &rewriter) const override {
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Value result = lowerQMatmulToLinalg(
        rewriter, op.getLoc(), op.getLhs(), op.getRhs(), resultType,
        static_cast<int32_t>(op.getLhsZeroPointAttr().getInt()),
        static_cast<int32_t>(op.getRhsZeroPointAttr().getInt()));
    rewriter.replaceOp(op, result);
    return success();
  }
};

//===----------------------------------------------------------------------===//
// P3-6 融合算子的 lowering
//===----------------------------------------------------------------------===//

struct FusedBiasReluLowering
    : public OpRewritePattern<mini_dialect::FusedBiasReluOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::FusedBiasReluOp op,
                                PatternRewriter &rewriter) const override {
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Value result = lowerBiasReluToLinalg(rewriter, op.getLoc(), op.getInput(),
                                         op.getBias(), resultType);
    rewriter.replaceOp(op, result);
    return success();
  }
};

Value lowerFusedMatmulBiasReluToLinalg(OpBuilder &builder, Location loc,
                                       Value lhs, Value rhs, Value bias,
                                       RankedTensorType resultType) {
  MLIRContext *context = builder.getContext();
  auto lhsType = cast<RankedTensorType>(lhs.getType());
  int64_t kDim = lhsType.getShape()[1];
  Type elemType = resultType.getElementType();

  Value empty = makeEmptyTensor(builder, loc, resultType);
  Value zero = arith::ConstantOp::create(builder, loc, elemType,
                                         builder.getFloatAttr(elemType, 0.0));
  Value init = linalg::FillOp::create(builder, loc, ValueRange{zero},
                                      ValueRange{empty})
                   .getResult(0);

  AffineMap lhsMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(0, context), getAffineDimExpr(2, context)}, context);
  AffineMap rhsMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(2, context), getAffineDimExpr(1, context)}, context);
  AffineMap biasMap =
      AffineMap::get(3, 0, {getAffineDimExpr(1, context)}, context);
  AffineMap outMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(0, context), getAffineDimExpr(1, context)}, context);
  SmallVector<AffineMap, 4> indexingMaps{lhsMap, rhsMap, biasMap, outMap};
  SmallVector<utils::IteratorType, 3> iteratorTypes{
      utils::IteratorType::parallel, utils::IteratorType::parallel,
      utils::IteratorType::reduction};

  auto generic = linalg::GenericOp::create(
      builder, loc, resultType, ValueRange{lhs, rhs, bias}, ValueRange{init},
      indexingMaps, iteratorTypes,
      [kDim, elemType](OpBuilder &b, Location l, ValueRange args) {
        // args: lhs, rhs, bias, accumulator(out)
        Value product = arith::MulFOp::create(b, l, args[0], args[1]);
        Value sum = arith::AddFOp::create(b, l, args[3], product);

        // 在 reduction 第一轮加 bias，最后一轮做 relu。
        Value kIndex = linalg::IndexOp::create(b, l, 2);
        Value zeroIndex = arith::ConstantIndexOp::create(b, l, 0);
        Value lastIndex = arith::ConstantIndexOp::create(b, l, kDim - 1);
        Value isFirst = arith::CmpIOp::create(
            b, l, arith::CmpIPredicate::eq, kIndex, zeroIndex);
        Value withBiasCandidate =
            arith::AddFOp::create(b, l, sum, args[2]);
        Value withBias = arith::SelectOp::create(
            b, l, isFirst, withBiasCandidate, sum);

        Value zeroFloat =
            arith::ConstantOp::create(b, l, elemType, b.getFloatAttr(elemType, 0.0));
        Value reluCandidate =
            arith::MaxNumFOp::create(b, l, withBias, zeroFloat);
        Value isLast = arith::CmpIOp::create(
            b, l, arith::CmpIPredicate::eq, kIndex, lastIndex);
        Value finalValue = arith::SelectOp::create(
            b, l, isLast, reluCandidate, withBias);
        linalg::YieldOp::create(b, l, finalValue);
      });
  return generic.getResult(0);
}

struct FusedMatmulBiasReluLowering
    : public OpRewritePattern<mini_dialect::FusedMatmulBiasReluOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::FusedMatmulBiasReluOp op,
                                PatternRewriter &rewriter) const override {
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Value result = lowerFusedMatmulBiasReluToLinalg(
        rewriter, op.getLoc(), op.getLhs(), op.getRhs(), op.getBias(),
        resultType);
    rewriter.replaceOp(op, result);
    return success();
  }
};

Value lowerQuantizedMatmulFusedToLinalg(
    OpBuilder &builder, Location loc, Value input, Value weight,
    RankedTensorType accType, float inputScale, int32_t inputZeroPoint,
    int32_t weightZeroPoint) {
  MLIRContext *context = builder.getContext();
  Value empty = makeEmptyTensor(builder, loc, accType);
  Value zero = makeI32Constant(builder, loc, 0);
  Value init = linalg::FillOp::create(builder, loc, ValueRange{zero},
                                      ValueRange{empty})
                   .getResult(0);
  Value inputScaleVal = makeF32Constant(builder, loc, inputScale);
  Value inputZpVal = makeI32Constant(builder, loc, inputZeroPoint);
  Value weightZpVal = makeI32Constant(builder, loc, weightZeroPoint);
  Value minVal = makeI32Constant(builder, loc, -128);
  Value maxVal = makeI32Constant(builder, loc, 127);

  AffineMap lhsMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(0, context), getAffineDimExpr(2, context)}, context);
  AffineMap rhsMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(2, context), getAffineDimExpr(1, context)}, context);
  AffineMap outMap = AffineMap::get(
      3, 0,
      {getAffineDimExpr(0, context), getAffineDimExpr(1, context)}, context);
  SmallVector<AffineMap, 3> indexingMaps{lhsMap, rhsMap, outMap};
  SmallVector<utils::IteratorType, 3> iteratorTypes{
      utils::IteratorType::parallel, utils::IteratorType::parallel,
      utils::IteratorType::reduction};

  auto generic = linalg::GenericOp::create(
      builder, loc, accType, ValueRange{input, weight}, ValueRange{init},
      indexingMaps, iteratorTypes,
      [=](OpBuilder &b, Location l, ValueRange args) {
        // args: f32 input, i8 weight, i32 accumulator(out)
        Value scaled = arith::DivFOp::create(b, l, args[0], inputScaleVal);
        Value rounded = math::RoundEvenOp::create(b, l, scaled);
        Value asInt =
            arith::FPToSIOp::create(b, l, b.getI32Type(), rounded);
        Value shifted = arith::AddIOp::create(b, l, asInt, inputZpVal);
        Value clamped = arith::MinSIOp::create(b, l, shifted, maxVal);
        clamped = arith::MaxSIOp::create(b, l, clamped, minVal);
        Value qx = arith::SubIOp::create(b, l, clamped, inputZpVal);

        Value weightI32 =
            arith::ExtSIOp::create(b, l, b.getI32Type(), args[1]);
        Value qw = arith::SubIOp::create(b, l, weightI32, weightZpVal);
        Value product = arith::MulIOp::create(b, l, qx, qw);
        Value acc = arith::AddIOp::create(b, l, args[2], product);
        linalg::YieldOp::create(b, l, acc);
      });
  return generic.getResult(0);
}

struct QuantizedLinearLowering
    : public OpRewritePattern<mini_dialect::QuantizedLinearOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::QuantizedLinearOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    auto accType =
        RankedTensorType::get(resultType.getShape(), rewriter.getI32Type());

    float inputScale =
        static_cast<float>(op.getInputScaleAttr().getValueAsDouble());
    int32_t inputZp =
        static_cast<int32_t>(op.getInputZeroPointAttr().getInt());
    int32_t weightZp =
        static_cast<int32_t>(op.getWeightZeroPointAttr().getInt());
    float outputScale =
        static_cast<float>(op.getOutputScaleAttr().getValueAsDouble());
    int32_t outputZp =
        static_cast<int32_t>(op.getOutputZeroPointAttr().getInt());

    Value acc = lowerQuantizedMatmulFusedToLinalg(
        rewriter, loc, op.getInput(), op.getWeight(), accType, inputScale,
        inputZp, weightZp);
    Value result = lowerDequantizeToLinalg(
        rewriter, loc, acc, accType, resultType, outputScale, outputZp);
    rewriter.replaceOp(op, result);
    return success();
  }
};

struct MiniLowerTensorPass
    : public PassWrapper<MiniLowerTensorPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniLowerTensorPass)

  StringRef getArgument() const final { return "mini-lower-tensor"; }
  StringRef getDescription() const final {
    return "Lower mini tensor/AI ops (matmul/bias_add/relu/quantize/dequantize/"
           "qmatmul and P3-6 fused ops) to linalg/tensor dialect";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect, tensor::TensorDialect,
                    linalg::LinalgDialect, math::MathDialect>();
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<MatmulLowering, BiasAddLowering, ReluLowering,
                 QuantizeLowering, DequantizeLowering, QMatmulLowering,
                 FusedBiasReluLowering, FusedMatmulBiasReluLowering,
                 QuantizedLinearLowering>(&getContext());

    if (failed(applyPatternsGreedily(getOperation(), std::move(patterns))))
      signalPassFailure();
  }
};

}  // namespace

void registerMiniPasses() {
  PassRegistration<MiniConstPropPass>();
  PassRegistration<MiniCSEPass>();
  PassRegistration<MiniDCEPass>();
  PassRegistration<MiniLowerToArithPass>();
  PassRegistration<MiniLowerPrintPass>();
  PassRegistration<MiniFusePass>();
  PassRegistration<MiniQuantPropagatePass>();
  PassRegistration<MiniLinalgFusePass>();
  PassRegistration<MiniTilePass>();
  PassRegistration<MiniVectorizePass>();
  PassRegistration<MiniBufferReusePass>();
  PassRegistration<MiniLowerTensorPass>();
}

}  // namespace mini
