// P3-5：量化示例
// x: f32[2,3] -> 量化到 i8[2,3]
// 与 i8 权重 w[3,4] 做整数矩阵乘（i32 累加）
// 再反量化回 f32[2,4]
func.func @quantized_linear(%x: tensor<2x3xf32>, %w: tensor<3x4xi8>)
    -> tensor<2x4xf32> {
  %xq = mini.quantize %x <scale = 5.000000e-02, zero_point = 0>
      : tensor<2x3xf32> -> tensor<2x3xi8>
  %acc = mini.qmatmul %xq, %w <lhs_zero_point = 0, rhs_zero_point = 0>
      : tensor<2x3xi8>, tensor<3x4xi8> -> tensor<2x4xi32>
  %y = mini.dequantize %acc <scale = 5.000000e-02, zero_point = 0>
      : tensor<2x4xi32> -> tensor<2x4xf32>
  return %y : tensor<2x4xf32>
}
