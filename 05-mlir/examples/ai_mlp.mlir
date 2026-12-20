// P3-5：AI 主线示例：matmul -> bias_add -> relu
// 输入 x: [2, 3]，权重 w: [3, 4]，bias: [4]
// 输出 y: [2, 4]
func.func @mlp(%x: tensor<2x3xf32>, %w: tensor<3x4xf32>, %b: tensor<4xf32>)
    -> tensor<2x4xf32> {
  %mm = mini.matmul %x, %w
      : tensor<2x3xf32>, tensor<3x4xf32> -> tensor<2x4xf32>
  %biased = mini.bias_add %mm, %b
      : tensor<2x4xf32>, tensor<4xf32> -> tensor<2x4xf32>
  %y = mini.relu %biased : tensor<2x4xf32> -> tensor<2x4xf32>
  return %y : tensor<2x4xf32>
}
