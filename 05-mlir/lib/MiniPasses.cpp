#include "mini/Passes.h"

#include "mini/Dialect.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/Linalg/IR/Linalg.h"
#include "mlir/Dialect/Math/IR/Math.h"
#include "mlir/Dialect/MemRef/IR/MemRef.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/Dialect/Tensor/IR/Tensor.h"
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

struct MatmulLowering : public OpRewritePattern<mini_dialect::MatmulOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::MatmulOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());
    Type elemType = resultType.getElementType();

    Value empty = makeEmptyTensor(rewriter, loc, resultType);
    Value zero = arith::ConstantOp::create(
        rewriter, loc, elemType, rewriter.getFloatAttr(elemType, 0.0));
    Value init = linalg::FillOp::create(rewriter, loc, ValueRange{zero},
                                        ValueRange{empty})
                     .getResult(0);
    auto matmul = linalg::MatmulOp::create(
        rewriter, loc, resultType, ValueRange{op.getLhs(), op.getRhs()},
        ValueRange{init});
    rewriter.replaceOp(op, matmul.getResult(0));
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
    Location loc = op.getLoc();
    MLIRContext *context = rewriter.getContext();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());

    float scaleValue =
        static_cast<float>(op.getScaleAttr().getValueAsDouble());
    int32_t zeroPoint =
        static_cast<int32_t>(op.getZeroPointAttr().getInt());

    Value scale = makeF32Constant(rewriter, loc, scaleValue);
    Value zp = makeI32Constant(rewriter, loc, zeroPoint);
    Value minValue = makeI32Constant(rewriter, loc, -128);
    Value maxValue = makeI32Constant(rewriter, loc, 127);
    Value empty = makeEmptyTensor(rewriter, loc, resultType);

    AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
    SmallVector<AffineMap, 2> indexingMaps{identity, identity};
    SmallVector<utils::IteratorType, 2> iteratorTypes(
        2, utils::IteratorType::parallel);

    auto generic = linalg::GenericOp::create(
        rewriter, loc, resultType, ValueRange{op.getInput()}, ValueRange{empty},
        indexingMaps, iteratorTypes,
        [=](OpBuilder &builder, Location loc, ValueRange args) {
          // q = clamp(roundeven(x / scale) + zero_point, -128, 127)
          Value scaled = arith::DivFOp::create(builder, loc, args[0], scale);
          Value rounded = math::RoundEvenOp::create(builder, loc, scaled);
          Value asInt =
              arith::FPToSIOp::create(builder, loc, builder.getI32Type(), rounded);
          Value shifted = arith::AddIOp::create(builder, loc, asInt, zp);
          Value clamped = arith::MinSIOp::create(builder, loc, shifted, maxValue);
          clamped = arith::MaxSIOp::create(builder, loc, clamped, minValue);
          Value narrowed =
              arith::TruncIOp::create(builder, loc, builder.getI8Type(), clamped);
          linalg::YieldOp::create(builder, loc, narrowed);
        });
    rewriter.replaceOp(op, generic.getResult(0));
    return success();
  }
};

struct DequantizeLowering
    : public OpRewritePattern<mini_dialect::DequantizeOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::DequantizeOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    MLIRContext *context = rewriter.getContext();
    auto inputType = cast<RankedTensorType>(op.getInput().getType());
    auto resultType = cast<RankedTensorType>(op.getResult().getType());

    float scaleValue =
        static_cast<float>(op.getScaleAttr().getValueAsDouble());
    int32_t zeroPoint =
        static_cast<int32_t>(op.getZeroPointAttr().getInt());
    bool inputIsI8 = inputType.getElementType().isInteger(8);

    Value scale = makeF32Constant(rewriter, loc, scaleValue);
    Value zp = makeI32Constant(rewriter, loc, zeroPoint);
    Value empty = makeEmptyTensor(rewriter, loc, resultType);

    AffineMap identity = AffineMap::getMultiDimIdentityMap(2, context);
    SmallVector<AffineMap, 2> indexingMaps{identity, identity};
    SmallVector<utils::IteratorType, 2> iteratorTypes(
        2, utils::IteratorType::parallel);

    auto generic = linalg::GenericOp::create(
        rewriter, loc, resultType, ValueRange{op.getInput()}, ValueRange{empty},
        indexingMaps, iteratorTypes,
        [=](OpBuilder &builder, Location loc, ValueRange args) {
          // x = (q - zero_point) * scale
          Value widened = args[0];
          if (inputIsI8)
            widened = arith::ExtSIOp::create(builder, loc, builder.getI32Type(),
                                             args[0]);
          Value shifted = arith::SubIOp::create(builder, loc, widened, zp);
          Value asFloat = arith::SIToFPOp::create(
              builder, loc, builder.getF32Type(), shifted);
          Value dequantized =
              arith::MulFOp::create(builder, loc, asFloat, scale);
          linalg::YieldOp::create(builder, loc, dequantized);
        });
    rewriter.replaceOp(op, generic.getResult(0));
    return success();
  }
};

struct QMatmulLowering : public OpRewritePattern<mini_dialect::QMatmulOp> {
  using OpRewritePattern::OpRewritePattern;
  LogicalResult matchAndRewrite(mini_dialect::QMatmulOp op,
                                PatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto resultType = cast<RankedTensorType>(op.getResult().getType());

    Value empty = makeEmptyTensor(rewriter, loc, resultType);
    Value zero = makeI32Constant(rewriter, loc, 0);
    Value init = linalg::FillOp::create(rewriter, loc, ValueRange{zero},
                                        ValueRange{empty})
                     .getResult(0);
    Value lhsZp = makeI32Constant(
        rewriter, loc,
        static_cast<int32_t>(op.getLhsZeroPointAttr().getInt()));
    Value rhsZp = makeI32Constant(
        rewriter, loc,
        static_cast<int32_t>(op.getRhsZeroPointAttr().getInt()));

    auto qmatmul = linalg::QuantizedMatmulOp::create(
        rewriter, loc, resultType,
        ValueRange{op.getLhs(), op.getRhs(), lhsZp, rhsZp},
        ValueRange{init});
    rewriter.replaceOp(op, qmatmul.getResult(0));
    return success();
  }
};

struct MiniLowerTensorPass
    : public PassWrapper<MiniLowerTensorPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(MiniLowerTensorPass)

  StringRef getArgument() const final { return "mini-lower-tensor"; }
  StringRef getDescription() const final {
    return "Lower mini tensor/AI ops (matmul/bias_add/relu/quantize/dequantize/"
           "qmatmul) to linalg/tensor dialect";
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    registry.insert<arith::ArithDialect, tensor::TensorDialect,
                    linalg::LinalgDialect, math::MathDialect>();
  }

  void runOnOperation() override {
    RewritePatternSet patterns(&getContext());
    patterns.add<MatmulLowering, BiasAddLowering, ReluLowering,
                 QuantizeLowering, DequantizeLowering, QMatmulLowering>(
        &getContext());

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
  PassRegistration<MiniLowerTensorPass>();
}

}  // namespace mini
