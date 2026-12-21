#include "mini/Dialect.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/OpImplementation.h"
#include "mlir/IR/OperationSupport.h"
#include "mlir/Support/LLVM.h"

#include <cstdint>
#include <limits>

using namespace mlir;
using namespace mlir::mini;

#include "mini/MiniOpsDialect.cpp.inc"

Operation *MiniDialect::materializeConstant(OpBuilder &builder, Attribute value,
                                            Type type, Location loc) {
  if (auto intAttr = dyn_cast<IntegerAttr>(value)) {
    if (type.isInteger(32)) {
      return ConstantOp::create(builder, loc,
                                static_cast<int32_t>(intAttr.getInt()));
    }
  }
  return nullptr;
}

static ParseResult parseMiniBinaryOp(OpAsmParser &parser, OperationState &result) {
  SmallVector<OpAsmParser::UnresolvedOperand, 2> operands;
  SMLoc operandsLoc = parser.getCurrentLocation();
  Type type;
  if (parser.parseOperandList(operands, /*requiredOperandCount=*/2) ||
      parser.parseOptionalAttrDict(result.attributes) ||
      parser.parseColonType(type) ||
      parser.resolveOperands(operands, type, operandsLoc, result.operands))
    return failure();
  result.addTypes(type);
  return success();
}

static void printMiniBinaryOp(OpAsmPrinter &printer, Operation *op) {
  printer << " " << op->getOperands() << " : " << op->getResult(0).getType();
}

//===----------------------------------------------------------------------===//
// ConstantOp
//===----------------------------------------------------------------------===//

void ConstantOp::build(OpBuilder &builder, OperationState &state, int32_t value) {
  state.addTypes(builder.getI32Type());
  state.addAttribute("value", builder.getI32IntegerAttr(value));
}

ParseResult ConstantOp::parse(OpAsmParser &parser, OperationState &result) {
  int64_t value = 0;
  Type type;
  if (parser.parseInteger(value) ||
      parser.parseOptionalAttrDict(result.attributes) ||
      parser.parseColonType(type))
    return failure();

  if (!type.isInteger(32))
    return parser.emitError(parser.getNameLoc(), "mini.constant 目前只支持 i32 结果类型");
  if (value < std::numeric_limits<int32_t>::min() ||
      value > std::numeric_limits<int32_t>::max())
    return parser.emitError(parser.getNameLoc(), "常量超出 i32 范围");

  result.addAttribute("value",
                      parser.getBuilder().getI32IntegerAttr(static_cast<int32_t>(value)));
  result.addTypes(type);
  return success();
}

void ConstantOp::print(OpAsmPrinter &printer) {
  printer << " " << getValueAttr().getInt() << " : " << getResult().getType();
}

OpFoldResult ConstantOp::fold(FoldAdaptor adaptor) { return getValueAttr(); }

//===----------------------------------------------------------------------===//
// AddOp
//===----------------------------------------------------------------------===//

void AddOp::build(OpBuilder &builder, OperationState &state, Value lhs, Value rhs) {
  state.addOperands({lhs, rhs});
  state.addTypes(lhs.getType());
}

ParseResult AddOp::parse(OpAsmParser &parser, OperationState &result) {
  return parseMiniBinaryOp(parser, result);
}

void AddOp::print(OpAsmPrinter &printer) { printMiniBinaryOp(printer, *this); }

OpFoldResult AddOp::fold(FoldAdaptor adaptor) {
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (!lhs || !rhs) return {};
  return IntegerAttr::get(getResult().getType(), lhs.getValue() + rhs.getValue());
}

//===----------------------------------------------------------------------===//
// MulOp
//===----------------------------------------------------------------------===//

void MulOp::build(OpBuilder &builder, OperationState &state, Value lhs, Value rhs) {
  state.addOperands({lhs, rhs});
  state.addTypes(lhs.getType());
}

ParseResult MulOp::parse(OpAsmParser &parser, OperationState &result) {
  return parseMiniBinaryOp(parser, result);
}

void MulOp::print(OpAsmPrinter &printer) { printMiniBinaryOp(printer, *this); }

OpFoldResult MulOp::fold(FoldAdaptor adaptor) {
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (!lhs || !rhs) return {};
  return IntegerAttr::get(getResult().getType(), lhs.getValue() * rhs.getValue());
}

//===----------------------------------------------------------------------===//
// SubOp
//===----------------------------------------------------------------------===//

void SubOp::build(OpBuilder &builder, OperationState &state, Value lhs, Value rhs) {
  state.addOperands({lhs, rhs});
  state.addTypes(lhs.getType());
}

ParseResult SubOp::parse(OpAsmParser &parser, OperationState &result) {
  return parseMiniBinaryOp(parser, result);
}

void SubOp::print(OpAsmPrinter &printer) { printMiniBinaryOp(printer, *this); }

OpFoldResult SubOp::fold(FoldAdaptor adaptor) {
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (!lhs || !rhs) return {};
  return IntegerAttr::get(getResult().getType(), lhs.getValue() - rhs.getValue());
}

//===----------------------------------------------------------------------===//
// DivOp
//===----------------------------------------------------------------------===//

void DivOp::build(OpBuilder &builder, OperationState &state, Value lhs, Value rhs) {
  state.addOperands({lhs, rhs});
  state.addTypes(lhs.getType());
}

ParseResult DivOp::parse(OpAsmParser &parser, OperationState &result) {
  return parseMiniBinaryOp(parser, result);
}

void DivOp::print(OpAsmPrinter &printer) { printMiniBinaryOp(printer, *this); }

OpFoldResult DivOp::fold(FoldAdaptor adaptor) {
  auto lhs = dyn_cast_or_null<IntegerAttr>(adaptor.getLhs());
  auto rhs = dyn_cast_or_null<IntegerAttr>(adaptor.getRhs());
  if (!lhs || !rhs || rhs.getValue().isZero()) return {};
  return IntegerAttr::get(getResult().getType(),
                          lhs.getValue().sdiv(rhs.getValue()));
}

//===----------------------------------------------------------------------===//
// P3-5：AI ops 的 shape / dtype 验证
//===----------------------------------------------------------------------===//

static LogicalResult checkStaticTensor(Operation *op, RankedTensorType type,
                                       StringRef what) {
  if (!type.hasStaticShape()) {
    op->emitOpError() << what << " 必须是静态 shape（P3-5 暂不支持动态维度）";
    return failure();
  }
  return success();
}

LogicalResult MatmulOp::verify() {
  auto lhsType = cast<RankedTensorType>(getLhs().getType());
  auto rhsType = cast<RankedTensorType>(getRhs().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, lhsType, "lhs")) ||
      failed(checkStaticTensor(*this, rhsType, "rhs")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (lhsType.getRank() != 2 || rhsType.getRank() != 2) {
    emitOpError("mini.matmul 的 lhs/rhs 必须是二维 tensor");
    return failure();
  }
  if (resultType.getRank() != 2) {
    emitOpError("mini.matmul 的 result 必须是二维 tensor");
    return failure();
  }

  Type elemType = lhsType.getElementType();
  if (!isa<FloatType>(elemType)) {
    emitOpError("mini.matmul 仅支持浮点 dtype");
    return failure();
  }
  if (rhsType.getElementType() != elemType ||
      resultType.getElementType() != elemType) {
    emitOpError("mini.matmul 的 lhs/rhs/result dtype 必须一致");
    return failure();
  }

  ArrayRef<int64_t> lhsShape = lhsType.getShape();
  ArrayRef<int64_t> rhsShape = rhsType.getShape();
  ArrayRef<int64_t> resultShape = resultType.getShape();
  if (lhsShape[1] != rhsShape[0]) {
    emitOpError() << "K 维度不匹配: lhs " << lhsShape[1] << " vs rhs "
                  << rhsShape[0];
    return failure();
  }
  if (lhsShape[0] != resultShape[0] || rhsShape[1] != resultShape[1]) {
    emitOpError() << "结果 shape 应为 " << lhsShape[0] << "x" << rhsShape[1]
                  << "，实际为 " << resultShape[0] << "x" << resultShape[1];
    return failure();
  }
  return success();
}

LogicalResult BiasAddOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto biasType = cast<RankedTensorType>(getBias().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, biasType, "bias")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (inputType.getRank() != 2 || biasType.getRank() != 1) {
    emitOpError("mini.bias_add 要求 input 为二维 tensor、bias 为一维 tensor");
    return failure();
  }
  Type elemType = inputType.getElementType();
  if (!isa<FloatType>(elemType)) {
    emitOpError("mini.bias_add 仅支持浮点 dtype");
    return failure();
  }
  if (biasType.getElementType() != elemType ||
      resultType.getElementType() != elemType) {
    emitOpError("mini.bias_add 的 input/bias/result dtype 必须一致");
    return failure();
  }
  if (biasType.getShape()[0] != inputType.getShape()[1]) {
    emitOpError() << "bias 长度 " << biasType.getShape()[0]
                  << " 与 input 最后一维 " << inputType.getShape()[1]
                  << " 不匹配";
    return failure();
  }
  if (resultType.getShape() != inputType.getShape()) {
    emitOpError("mini.bias_add 的 result shape 必须与 input 相同");
    return failure();
  }
  return success();
}

LogicalResult ReluOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (!isa<FloatType>(inputType.getElementType())) {
    emitOpError("mini.relu 仅支持浮点 dtype");
    return failure();
  }
  if (inputType != resultType) {
    emitOpError("mini.relu 的 result 必须与 input 类型完全相同");
    return failure();
  }
  return success();
}

LogicalResult QuantizeOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (!inputType.getElementType().isF32()) {
    emitOpError("mini.quantize 的 input dtype 必须为 f32");
    return failure();
  }
  if (!resultType.getElementType().isInteger(8)) {
    emitOpError("mini.quantize 的 result dtype 必须为 i8");
    return failure();
  }
  if (inputType.getShape() != resultType.getShape()) {
    emitOpError("mini.quantize 的 result shape 必须与 input 相同");
    return failure();
  }
  if (!(getScaleAttr().getValueAsDouble() > 0.0)) {
    emitOpError("mini.quantize 的 scale 必须大于 0");
    return failure();
  }
  return success();
}

LogicalResult DequantizeOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  auto intType = dyn_cast<IntegerType>(inputType.getElementType());
  if (!intType || (intType.getWidth() != 8 && intType.getWidth() != 32)) {
    emitOpError("mini.dequantize 的 input dtype 必须为 i8 或 i32");
    return failure();
  }
  if (!resultType.getElementType().isF32()) {
    emitOpError("mini.dequantize 的 result dtype 必须为 f32");
    return failure();
  }
  if (inputType.getShape() != resultType.getShape()) {
    emitOpError("mini.dequantize 的 result shape 必须与 input 相同");
    return failure();
  }
  if (!(getScaleAttr().getValueAsDouble() > 0.0)) {
    emitOpError("mini.dequantize 的 scale 必须大于 0");
    return failure();
  }
  return success();
}

LogicalResult QMatmulOp::verify() {
  auto lhsType = cast<RankedTensorType>(getLhs().getType());
  auto rhsType = cast<RankedTensorType>(getRhs().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, lhsType, "lhs")) ||
      failed(checkStaticTensor(*this, rhsType, "rhs")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (lhsType.getRank() != 2 || rhsType.getRank() != 2) {
    emitOpError("mini.qmatmul 的 lhs/rhs 必须是二维 tensor");
    return failure();
  }
  if (resultType.getRank() != 2) {
    emitOpError("mini.qmatmul 的 result 必须是二维 tensor");
    return failure();
  }
  if (!lhsType.getElementType().isInteger(8) ||
      !rhsType.getElementType().isInteger(8)) {
    emitOpError("mini.qmatmul 的 lhs/rhs dtype 必须为 i8");
    return failure();
  }
  if (!resultType.getElementType().isInteger(32)) {
    emitOpError("mini.qmatmul 的 result dtype 必须为 i32");
    return failure();
  }

  ArrayRef<int64_t> lhsShape = lhsType.getShape();
  ArrayRef<int64_t> rhsShape = rhsType.getShape();
  ArrayRef<int64_t> resultShape = resultType.getShape();
  if (lhsShape[1] != rhsShape[0]) {
    emitOpError() << "K 维度不匹配: lhs " << lhsShape[1] << " vs rhs "
                  << rhsShape[0];
    return failure();
  }
  if (lhsShape[0] != resultShape[0] || rhsShape[1] != resultShape[1]) {
    emitOpError() << "结果 shape 应为 " << lhsShape[0] << "x" << rhsShape[1]
                  << "，实际为 " << resultShape[0] << "x" << resultShape[1];
    return failure();
  }
  return success();
}

//===----------------------------------------------------------------------===//
// P3-6：融合算子 Verifier
//===----------------------------------------------------------------------===//

LogicalResult FusedBiasReluOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto biasType = cast<RankedTensorType>(getBias().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, biasType, "bias")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (inputType.getRank() != 2 || biasType.getRank() != 1) {
    emitOpError("mini.fused_bias_relu 要求 input 为二维 tensor、bias 为一维 tensor");
    return failure();
  }
  Type elemType = inputType.getElementType();
  if (!isa<FloatType>(elemType)) {
    emitOpError("mini.fused_bias_relu 仅支持浮点 dtype");
    return failure();
  }
  if (biasType.getElementType() != elemType ||
      resultType.getElementType() != elemType) {
    emitOpError("mini.fused_bias_relu 的 input/bias/result dtype 必须一致");
    return failure();
  }
  if (biasType.getShape()[0] != inputType.getShape()[1]) {
    emitOpError() << "bias 长度 " << biasType.getShape()[0]
                  << " 与 input 最后一维 " << inputType.getShape()[1]
                  << " 不匹配";
    return failure();
  }
  if (resultType.getShape() != inputType.getShape()) {
    emitOpError("mini.fused_bias_relu 的 result shape 必须与 input 相同");
    return failure();
  }
  return success();
}

LogicalResult FusedMatmulBiasReluOp::verify() {
  auto lhsType = cast<RankedTensorType>(getLhs().getType());
  auto rhsType = cast<RankedTensorType>(getRhs().getType());
  auto biasType = cast<RankedTensorType>(getBias().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, lhsType, "lhs")) ||
      failed(checkStaticTensor(*this, rhsType, "rhs")) ||
      failed(checkStaticTensor(*this, biasType, "bias")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (lhsType.getRank() != 2 || rhsType.getRank() != 2 ||
      biasType.getRank() != 1 || resultType.getRank() != 2) {
    emitOpError("mini.fused_matmul_bias_relu 要求 lhs/rhs/result 为二维 tensor、bias 为一维 tensor");
    return failure();
  }
  Type elemType = lhsType.getElementType();
  if (!isa<FloatType>(elemType)) {
    emitOpError("mini.fused_matmul_bias_relu 仅支持浮点 dtype");
    return failure();
  }
  if (rhsType.getElementType() != elemType ||
      biasType.getElementType() != elemType ||
      resultType.getElementType() != elemType) {
    emitOpError("mini.fused_matmul_bias_relu 的 lhs/rhs/bias/result dtype 必须一致");
    return failure();
  }
  ArrayRef<int64_t> lhsShape = lhsType.getShape();
  ArrayRef<int64_t> rhsShape = rhsType.getShape();
  ArrayRef<int64_t> resultShape = resultType.getShape();
  if (lhsShape[1] != rhsShape[0]) {
    emitOpError() << "K 维度不匹配: lhs " << lhsShape[1] << " vs rhs "
                  << rhsShape[0];
    return failure();
  }
  if (lhsShape[0] != resultShape[0] || rhsShape[1] != resultShape[1]) {
    emitOpError() << "结果 shape 应为 " << lhsShape[0] << "x" << rhsShape[1]
                  << "，实际为 " << resultShape[0] << "x" << resultShape[1];
    return failure();
  }
  if (biasType.getShape()[0] != resultShape[1]) {
    emitOpError() << "bias 长度 " << biasType.getShape()[0]
                  << " 与结果最后一维 " << resultShape[1] << " 不匹配";
    return failure();
  }
  return success();
}

LogicalResult QuantizedLinearOp::verify() {
  auto inputType = cast<RankedTensorType>(getInput().getType());
  auto weightType = cast<RankedTensorType>(getWeight().getType());
  auto resultType = cast<RankedTensorType>(getResult().getType());
  if (failed(checkStaticTensor(*this, inputType, "input")) ||
      failed(checkStaticTensor(*this, weightType, "weight")) ||
      failed(checkStaticTensor(*this, resultType, "result")))
    return failure();

  if (inputType.getRank() != 2 || weightType.getRank() != 2 ||
      resultType.getRank() != 2) {
    emitOpError("mini.quantized_linear 要求 input/weight/result 都是二维 tensor");
    return failure();
  }
  if (!inputType.getElementType().isF32() ||
      !resultType.getElementType().isF32()) {
    emitOpError("mini.quantized_linear 的 input/result dtype 必须为 f32");
    return failure();
  }
  if (!weightType.getElementType().isInteger(8)) {
    emitOpError("mini.quantized_linear 的 weight dtype 必须为 i8");
    return failure();
  }
  ArrayRef<int64_t> inputShape = inputType.getShape();
  ArrayRef<int64_t> weightShape = weightType.getShape();
  ArrayRef<int64_t> resultShape = resultType.getShape();
  if (inputShape[1] != weightShape[0]) {
    emitOpError() << "K 维度不匹配: input " << inputShape[1] << " vs weight "
                  << weightShape[0];
    return failure();
  }
  if (inputShape[0] != resultShape[0] || weightShape[1] != resultShape[1]) {
    emitOpError() << "结果 shape 应为 " << inputShape[0] << "x" << weightShape[1]
                  << "，实际为 " << resultShape[0] << "x" << resultShape[1];
    return failure();
  }
  if (!(getInputScaleAttr().getValueAsDouble() > 0.0) ||
      !(getOutputScaleAttr().getValueAsDouble() > 0.0)) {
    emitOpError("mini.quantized_linear 的 input_scale/output_scale 必须大于 0");
    return failure();
  }
  return success();
}

#define GET_OP_CLASSES
#include "mini/MiniOps.cpp.inc"
