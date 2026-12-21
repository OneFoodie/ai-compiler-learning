#ifndef MINI_OPS
#define MINI_OPS

include "mlir/IR/OpBase.td"
include "mlir/Interfaces/SideEffectInterfaces.td"

def Mini_Dialect : Dialect {
  let name = "mini";
  let cppNamespace = "::mlir::mini";
  let useDefaultOperationRegistration = 1;
  let hasInitializer = 0;
  let hasConstantMaterializer = 1;
  let summary = "P3-1 教学用 mini MLIR dialect";
}

class Mini_Op<string mnemonic, list<Trait> traits = []> :
    Op<Mini_Dialect, mnemonic, traits>;

def Mini_ConstantOp : Mini_Op<"constant", [Pure, ConstantLike]> {
  let summary = "i32 整数常量";
  let description = [{
    把 i32 立即数作为 SSA 值生成，语法：
      %0 = mini.constant 5 : i32
  }];
  let arguments = (ins I32Attr:$value);
  let results = (outs I32:$result);
  let hasCustomAssemblyFormat = 1;
  let hasFolder = 1;
  let builders = [
    OpBuilder<(ins "int32_t":$value)>
  ];
}

def Mini_AddOp : Mini_Op<"add", [Pure]> {
  let summary = "i32 整数加法";
  let arguments = (ins I32:$lhs, I32:$rhs);
  let results = (outs I32:$result);
  let hasCustomAssemblyFormat = 1;
  let hasFolder = 1;
  let builders = [
    OpBuilder<(ins "Value":$lhs, "Value":$rhs)>
  ];
}

def Mini_MulOp : Mini_Op<"mul", [Pure]> {
  let summary = "i32 整数乘法";
  let arguments = (ins I32:$lhs, I32:$rhs);
  let results = (outs I32:$result);
  let hasCustomAssemblyFormat = 1;
  let hasFolder = 1;
  let builders = [
    OpBuilder<(ins "Value":$lhs, "Value":$rhs)>
  ];
}

def Mini_SubOp : Mini_Op<"sub", [Pure]> {
  let summary = "i32 整数减法";
  let arguments = (ins I32:$lhs, I32:$rhs);
  let results = (outs I32:$result);
  let hasCustomAssemblyFormat = 1;
  let hasFolder = 1;
  let builders = [
    OpBuilder<(ins "Value":$lhs, "Value":$rhs)>
  ];
}

def Mini_DivOp : Mini_Op<"div", [Pure]> {
  let summary = "i32 有符号整数除法";
  let arguments = (ins I32:$lhs, I32:$rhs);
  let results = (outs I32:$result);
  let hasCustomAssemblyFormat = 1;
  let hasFolder = 1;
  let builders = [
    OpBuilder<(ins "Value":$lhs, "Value":$rhs)>
  ];
}

def Mini_PrintOp : Mini_Op<"print"> {
  let summary = "打印一个 i32 值";
  let arguments = (ins I32:$input);
  let assemblyFormat = "$input attr-dict `:` type($input)";
}

//===----------------------------------------------------------------------===//
// P3-5：AI 编译器主线扩展（tensor / shape / dtype / 量化）
//===----------------------------------------------------------------------===//

def Mini_MatmulOp : Mini_Op<"matmul", [Pure]> {
  let summary = "二维浮点 tensor 矩阵乘法";
  let description = [{
    计算 C = A * B，要求：
      A: tensor<MxKxf32>, B: tensor<KxNxf32>, C: tensor<MxNxf32>
    示例：
      %c = mini.matmul %a, %b : tensor<2x3xf32>, tensor<3x4xf32> -> tensor<2x4xf32>
  }];
  let arguments = (ins AnyRankedTensor:$lhs, AnyRankedTensor:$rhs);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$lhs `,` $rhs attr-dict `:` type($lhs) `,` type($rhs) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_BiasAddOp : Mini_Op<"bias_add", [Pure]> {
  let summary = "二维 tensor 加一维 bias（广播到最后一维）";
  let description = [{
    计算 out[m, n] = input[m, n] + bias[n]，要求：
      input: tensor<MxNxf32>, bias: tensor<Nxf32>, out: tensor<MxNxf32>
  }];
  let arguments = (ins AnyRankedTensor:$input, AnyRankedTensor:$bias);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input `,` $bias attr-dict `:` type($input) `,` type($bias) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_ReluOp : Mini_Op<"relu", [Pure]> {
  let summary = "逐元素 ReLU：max(x, 0)";
  let arguments = (ins AnyRankedTensor:$input);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input attr-dict `:` type($input) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_QuantizeOp : Mini_Op<"quantize", [Pure]> {
  let summary = "浮点 tensor 仿射量化到 int8";
  let description = [{
    仿射量化公式：
      q = clamp(roundeven(x / scale) + zero_point, -128, 127)
    要求 input 为 f32 tensor，结果为其同 shape 的 i8 tensor。
    示例：
      %q = mini.quantize %x {scale = 5.000000e-02 : f32, zero_point = 0 : i32}
          : tensor<2x3xf32> -> tensor<2x3xi8>
  }];
  let arguments = (ins AnyRankedTensor:$input, F32Attr:$scale, I32Attr:$zero_point);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input prop-dict attr-dict `:` type($input) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_DequantizeOp : Mini_Op<"dequantize", [Pure]> {
  let summary = "int8/int32 tensor 反量化回 f32";
  let description = [{
    反量化公式：
      x = (q - zero_point) * scale
    要求 input 为 i8/i32 tensor，结果为同 shape 的 f32 tensor。
  }];
  let arguments = (ins AnyRankedTensor:$input, F32Attr:$scale, I32Attr:$zero_point);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input prop-dict attr-dict `:` type($input) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_QMatmulOp : Mini_Op<"qmatmul", [Pure]> {
  let summary = "int8 量化矩阵乘法（i32 累加）";
  let description = [{
    计算 C[i, j] = sum_k (A[i, k] - lhs_zp) * (B[k, j] - rhs_zp)，输出 i32 tensor。
    示例：
      %c = mini.qmatmul %a, %b {lhs_zero_point = 0 : i32, rhs_zero_point = 0 : i32}
          : tensor<2x3xi8>, tensor<3x4xi8> -> tensor<2x4xi32>
  }];
  let arguments = (ins AnyRankedTensor:$lhs, AnyRankedTensor:$rhs,
                       I32Attr:$lhs_zero_point, I32Attr:$rhs_zero_point);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$lhs `,` $rhs prop-dict attr-dict `:` type($lhs) `,` type($rhs) `->` type($result)";
  let hasVerifier = 1;
}

//===----------------------------------------------------------------------===//
// P3-6：中端优化闭环使用的融合算子
//===----------------------------------------------------------------------===//

def Mini_FusedBiasReluOp : Mini_Op<"fused_bias_relu", [Pure]> {
  let summary = "融合 bias_add + relu 的逐元素算子";
  let description = [{
    计算 out[m, n] = max(input[m, n] + bias[n], 0)。
    由 mini-fuse 把相邻的 mini.bias_add + mini.relu 融合而来，
    lowering 后只生成一个 linalg.generic，消掉一层中间 tensor。
  }];
  let arguments = (ins AnyRankedTensor:$input, AnyRankedTensor:$bias);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input `,` $bias attr-dict `:` type($input) `,` type($bias) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_FusedMatmulBiasReluOp : Mini_Op<"fused_matmul_bias_relu", [Pure]> {
  let summary = "融合 matmul + bias_add + relu 的 MLP 主干";
  let description = [{
    计算 out = relu(a * b + bias)，要求：
      a: tensor<MxKxf32>, b: tensor<KxNxf32>, bias: tensor<Nxf32>
      out: tensor<MxNxf32>
    由 mini-fuse 识别 matmul -> bias_add -> relu 链后生成，
    作为高层融合标记；mini-lower-tensor 会降为 linalg.matmul +
    单个 bias+relu 的 linalg.generic。
  }];
  let arguments = (ins AnyRankedTensor:$lhs, AnyRankedTensor:$rhs,
                       AnyRankedTensor:$bias);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$lhs `,` $rhs `,` $bias attr-dict `:` type($lhs) `,` type($rhs) `,` type($bias) `->` type($result)";
  let hasVerifier = 1;
}

def Mini_QuantizedLinearOp : Mini_Op<"quantized_linear", [Pure]> {
  let summary = "融合 quantize + qmatmul + dequantize 的量化线性层标记";
  let description = [{
    由 mini-quant-propagate 把
      mini.quantize -> mini.qmatmul -> mini.dequantize
    链融合而来，保留输入/输出量化参数并去掉中间量化节点。
    示例：
      %y = mini.quantized_linear %x, %w
          <input_scale = 5.000000e-02, input_zero_point = 0,
           weight_zero_point = 0,
           output_scale = 5.000000e-02, output_zero_point = 0>
          : tensor<2x3xf32>, tensor<3x4xi8> -> tensor<2x4xf32>
  }];
  let arguments = (ins AnyRankedTensor:$input, AnyRankedTensor:$weight,
                       F32Attr:$input_scale, I32Attr:$input_zero_point,
                       I32Attr:$weight_zero_point,
                       F32Attr:$output_scale, I32Attr:$output_zero_point);
  let results = (outs AnyRankedTensor:$result);
  let assemblyFormat = "$input `,` $weight prop-dict attr-dict `:` type($input) `,` type($weight) `->` type($result)";
  let hasVerifier = 1;
}

#endif // MINI_OPS
