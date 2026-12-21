# 真实 GitHub 模型训练项目本地优化实验报告

## 1. 实验目标

从 GitHub 找一个真实的模型训练项目，拉到本地：

1. 实际运行训练和测试流程
2. 尝试多种优化手段
3. 实测优化收益
4. 给出优化效率预测与方法论总结

***

## 2. 选取的 GitHub 项目

- 仓库：`https://github.com/pytorch/examples`
- 示例目录：`mnist`
- 本地路径：`experiments/pytorch-examples/mnist`
- 克隆 commit：`acc295dc7b90714f1bf47f06004fc19a7fe235c4`

该项目是官方 PyTorch 示例中的真实 MNIST 训练脚本：

- 模型：`Net`
  - `Conv2d(1, 32, 3, 1)`
  - `Conv2d(32, 64, 3, 1)`
  - `MaxPool2d(2)`
  - `Dropout(0.25)`
  - `Linear(9216, 128)`
  - `Dropout(0.5)`
  - `Linear(128, 10)`
  - `F.log_softmax`
- 训练：`Adadelta(lr=1.0)`，`batch_size=64`，MNIST 60000 训练样本 / 10000 测试样本
- 原始入口：`experiments/pytorch-examples/mnist/main.py`

已通过 `main.py --epochs 1 --dry-run` 成功下载数据集并运行。

***

## 3. 本地环境

```text
CPU: Intel Core i9-14900HX (24 physical cores / 32 logical threads)
PyTorch: 2.16.0+cpu
torchvision: 0.29.2+cpu
Python: 3.12.10 (C:\Tools\Python312\python.exe)
OS: Windows
CPU ISA capability: AVX2 (无 AVX512 / BF16 / AMX)
PyTorch threads: 默认 24
```

注意：

- `torch.compile(..., backend="inductor")` 需要 C++ 编译器；
- Windows 下需先进入 Visual Studio Developer PowerShell，使 `cl.exe` 在 PATH 中：
  ```powershell
  & "D:\AppData\Local\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -SkipAutomaticLocation
  ```

***

## 4. 基准测试方法

为了避免数据加载噪声干扰计算优化对比：

- 预加载固定数量的训练 batch 到内存
- 先在相同模型、相同 seed 下做 warmup（3 个 batch）
- 然后计时固定 `batches` 的训练步骤：
  ```text
  optimizer.zero_grad()
  output = model(data)
  loss = F.nll_loss(output, target)
  loss.backward()
  optimizer.step()
  ```
- 统计：
  - 总耗时
  - `sec_per_batch`
  - `samples_per_sec`
  - 训练后测试集 accuracy
- 所有对比使用相同 `batch_size=64`、相同 seed=1、相同预加载 batches

脚本：

- `bench_mnist.py`：训练基准 + 优化模式
- `bench_inference.py`：训练 200 个 batch 后对比推理优化
- 结果 JSON：
  - `result_eager_200.json`
  - `result_channels_last_200.json`
  - `result_compile_200.json`
  - `result_eager_epoch.json`
  - `result_channels_last_epoch.json`
  - `result_inference.json`

***

## 5. 实测结果

### 5.1 完整 1 个 epoch 训练（938 batches，约 60032 样本）

```text
基准 eager contiguous:
  time            = 24.058 s
  sec_per_batch   = 0.02565 s
  samples_per_sec = 2495.3
  test accuracy   = 98.33%

channels_last:
  time            = 22.330 s
  sec_per_batch   = 0.02381 s
  samples_per_sec = 2688.4
  test accuracy   = 98.38%
```

吞吐加速比：

```text
24.058 / 22.330 = 1.0774
→ 训练吞吐提升约 +7.74%
```

### 5.2 200 batches 训练（12800 样本）

| 模式                     |     总耗时 | 吞吐 samples/s |  测试准确率 |
| ---------------------- | ------: | -----------: | -----: |
| eager contiguous       | 4.600 s |       2782.5 | 97.09% |
| eager channels\_last   | 4.446 s |       2879.1 | 96.88% |
| torch.compile Inductor | 7.154 s |       1789.3 | 96.82% |

多次运行对比：

- 200 batches 下 `channels_last` 提升约 **+3.5% \~ +4.8%**（不同运行噪声）
- 完整 epoch 下提升约 **+7.7%**
- `torch.compile` 比 eager 慢约 **1.55 倍**（200 batches：7.154s vs 4.600s）

### 5.3 `torch.compile` 编译开销

- 首次冷编译：约 12 \~ 32 秒（不同图/缓存状态）
- 已有 Inductor cache 时首个编译步骤：约 1.1 秒
- 即使排除编译时间，稳态训练仍比 eager 慢
- `channels_last + torch.compile` 也仍然比 eager `channels_last` 慢

### 5.4 BF16 autocast 试验

```text
50 batches:
  普通 eager:               约 1.15 s（外推，0.023 s/batch）
  BF16 autocast contiguous: 25.42 s（0.508 s/batch）
  BF16 + channels_last:     38.12 s（0.762 s/batch）
```

该 CPU 只有 AVX2，没有硬件 BF16/AMX 加速，BF16 走慢速路径，反而大幅变慢。

### 5.5 线程数试验

```text
threads=24（默认）: 约 0.023 s/batch
threads=8:          0.0299 s/batch（更慢）
threads=32:         0.0265 s/batch（更慢）
```

24 线程在该 CPU / PyTorch 配置下最优；过多线程引入调度/同步开销。

### 5.6 推理阶段优化（训练 200 batches 后，测试集 10000 样本）

结果来自 `result_inference.json`：

| 推理模式                           |          延迟 | samples/s |        准确率 |       相对基线 |
| ------------------------------ | ----------: | --------: | ---------: | ---------: |
| eager fp32 (NCHW)              |    10.785 s |       927 |     97.09% |      1.00x |
| channels\_last fp32            |     9.318 s |      1073 |     97.09% |     +15.7% |
| dynamic int8 linear            |    10.838 s |       923 |     97.06% |      -0.5% |
| **FX static int8 conv+linear** | **8.188 s** |  **1221** | **97.05%** | **+31.7%** |

> 说明：上表为最近一次 `bench_inference.py` 的结果（该次运行机器 CPU 负载较高，绝对延迟偏大）；此前的空闲机器运行曾得到 2.896s / 2.611s / 2.970s / 2.025s，相对收益约 +10.9% / -2.5% / +43.0%。不同运行绝对延迟随 CPU 负载波动，但相对趋势一致。

结论：

- `channels_last` 对推理有稳定收益，约 **+11%\~+18%**（不同运行有波动），精度不变
- 动态 int8 只量化 Linear 层，而该模型主要耗时在 Conv2d，基本无收益甚至略慢（-0.5%\~-2.5%）
- **FX static int8 同时量化 Conv2d + Linear** 后，推理吞吐提升约 **+32%\~+43%**，准确率仅下降 0.04pp（97.09% → 97.05%）
- 因此动态量化 Linear 收益小的问题已通过 **FX static int8 量化 Conv2d + Linear** 解决

***

## 6. 优化效率预测与实测对照

### 6.1 CPU（Windows / Intel i9-14900HX / AVX2）

| 优化项                          | 事先预测                                                   | 实测结果                             | 预测偏差分析                                                                       |
| ---------------------------- | ------------------------------------------------------ | -------------------------------- | ---------------------------------------------------------------------------- |
| `channels_last`              | 卷积密集 CNN 在 Intel CPU/oneDNN 上应有约 5%\~15% 收益            | 训练 +3.5%\~+7.7%，推理 +11%\~+18%    | 预测基本命中；训练收益受 fc/dropout/optimizer 等非卷积部分摊薄                                   |
| `torch.compile` Inductor     | 理论上可融合 elementwise/relu、减少 Python 调度，预计可能有 10%\~30% 收益 | 200 batches 慢约 1.55x；冷编译 12\~32s | 预测严重高估；Windows CPU 小 batch 场景下 Inductor 生成代码/调度开销超过融合收益，CPU 后端已由 oneDNN 高度优化 |
| BF16 autocast                | 若 CPU 支持 BF16/AMX 可提速；否则可能变慢                           | 慢约 20x                           | 符合硬件判断：该 CPU 只有 AVX2，无 BF16 加速                                               |
| 动态 int8 量化                   | 线性层访存/计算减少，整体可能提升 5%\~10%                              | 推理 -0.5%\~-2.5%                  | 预测高估；模型瓶颈在 Conv2d，Linear 占比小；已改用 FX static int8 覆盖 Conv2d+Linear             |
| FX static int8 (Conv+Linear) | 若 int8 卷积生效，有望提升 20%\~50%                              | 推理 **+32%\~+43%**，精度 97.09%→97.05% | 预测命中；fbgemm 量化卷积带来主要收益                                                       |
| 线程数调整                        | 默认 24 可能接近最优，过多线程会退化                                   | 8/32 线程均更慢                       | 预测命中                                                                         |

### 6.2 GPU（NVIDIA L40S 48GB / ResNet50 batch=256 / 基线峰值显存约 22.3GB）

| 优化项 | 事先预测 | 实测结果 | 预测偏差分析 |
| --- | --- | --- | --- |
| `channels_last` | 卷积密集 CNN 在 cuDNN/Tensor Core 上应有约 5%\~15% 收益 | 单步 0.3709s → 0.3275s，**+13.3%** | 预测命中；显存不变 |
| BF16 autocast | L40S BF16 峰值算力约为 FP32 的 3\~4 倍，预期训练加速 1.5\~3x，显存约 -40%\~-50% | 0.3709s → 0.2069s，**+79.3%（1.79x）**，显存 22.34→12.40GB（**-44.5%**） | 显存预测命中；算力收益未达理论上限，受非 GEMM 算子、数据搬运、optimizer 与 kernel launch 摊薄 |
| FP16 autocast + GradScaler | 与 BF16 同量级，可能有小幅优势 | 0.3709s → 0.1977s，**+87.6%（1.88x）**，显存 **-44.5%** | 预测命中；略优于 BF16 |
| `torch.compile`（Triton/Inductor） | GPU 上可融合逐元素算子、生成 Triton kernel，预期 +20%\~50%，首次编译数十秒 | 0.3709s → 0.2796s，**+32.7%**，首次编译 54.5s | 预测命中；与 CPU 结论相反，GPU 上 Inductor 收益明显 |
| `compile + BF16 + channels_last` 组合 | 收益可叠加，预期 2\~3x，显存约降 45% | 0.3709s → 0.1309s，**+183.5%（2.84x）**，显存 11.97GB（**-46.4%**） | 预测命中；首次编译 74.9s |
| 小模型 MNIST（batch=256） | 单步仅约 1.5ms，受 launch 开销主导，优化收益有限 | BF16 +7.4%，channels_last -5.5%，FP16 -4.3%，显存 -21% | 预测命中；小负载下额外开销无法被计算摊薄 |

### 关键结论

1. **优化收益必须按模型结构和硬件判断**
   - 同一个“AI 编译器优化”在不同后端收益可能完全相反
   - `torch.compile` 在 GPU 上收益明显（L40S 约 +32.7%），但在本机 Windows CPU + 小 batch CNN 上反而负收益
2. **先找瓶颈再优化**
   - 该模型训练和推理主要耗时在 Conv2d
   - 因此 `channels_last` 改善卷积内存布局收益最稳定（CPU +3.5%\~+7.7%，GPU +13.3%）
   - 只量化 Linear 对整体影响很小
3. **编译时间必须计入决策**
   - Inductor 冷编译 CPU 12\~32s、GPU 55\~75s，对短训练/小模型不划算
   - 必须区分编译开销与稳态执行收益
4. **Amdahl 定律**
   - 如果优化只覆盖模型耗时的一部分，整体加速受该部分占比限制
5. **低精度在大负载 GPU 上收益最大**
   - ~20GB 显存负载下 AMP 提升约 79%\~88% 且显存减少约 44%，等价于同显存可放大 batch；组合优化达到 2.84x
   - 小模型 MNIST 上同样的优化收益被 launch 开销吞掉，说明优化收益与计算规模强相关

***

## 7. 预测模型与方法建议

可以把优化收益粗估为：

```text
总加速比 S = 1 / ((1 - p) + p / s)
```

其中：

- `p`：被优化部分占原总耗时的比例
- `s`：该部分自身的局部加速比

例如：

- 若 `channels_last` 让卷积部分加速 `s = 1.2`，卷积占比 `p = 0.7`：
  ```text
  S = 1 / (0.3 + 0.7/1.2) ≈ 1.13（+13%）
  ```
- 若只量化 Linear，Linear 占比 `p = 0.05`，局部加速 `s = 2`：
  ```text
  S = 1 / (0.95 + 0.05/2) ≈ 1.026（+2.6%）
  ```
- 若 `torch.compile` 融合收益 `s = 1.2`，但引入额外开销导致实际局部性能下降到 `s = 0.65`，总收益就会变成负值

因此对“优化效率”的预测应包括：

1. 瓶颈分析（profiling / 算子占比 / 访存 vs 计算）
2. 局部优化在该硬件和后端上的真实加速比
3. 编译/预热开销是否可摊销
4. 精度和数值正确性代价
5. 端到端实测验证

***

## 8. 最终推荐

针对本机 `pytorch/examples/mnist`：

1. **训练优先采用 `channels_last`**
   - 训练：完整 epoch +7.7% 吞吐
   - 推理：`channels_last` fp32 约 +11%\~+18%
   - 精度基本不变
2. **不要在当前 Windows CPU 小 batch 场景启用 `torch.compile`**
   - 稳态更慢，且冷编译成本高
   - 如果是 GPU 或更大 batch / 更长训练，再重新评估
3. **不要启用 BF16**
   - 当前 CPU 无硬件 BF16 加速
4. **推理量化改用 FX static int8（Conv2d + Linear）**
   - 动态量化只量化 Linear，实际几乎无收益
   - FX static int8 + fbgemm 量化 Conv2d+Linear：推理吞吐 +32%\~+43%，精度 97.09%→97.05%
5. **线程保持默认 24**
   - 8/32 线程都更慢
6. **如果一定要用 torch.compile**
   - 可设置 `torch._inductor.config.layout_optimization = False` 减少布局开销；
   - 但实测 50 batches 仍需 0.0335 s/batch，仍慢于 eager 的约 0.023 s/batch；
   - 因此当前 CPU 项目不建议启用，GPU/Triton 场景再重新评估

***

## 9. 原因分析（Profiling 与生成代码证据）

### 9.1 为什么 `torch.compile` 反而更慢

使用 `TORCH_LOGS="output_code"` 查看 Inductor 生成代码，并用 `torch.profiler` 对 5 个训练 step 采样，得到以下证据：

1. **卷积没有由 Inductor 生成更快的 kernel，而是回退到 ATen/oneDNN**
   - 生成代码中可以看到：
     ```python
     extern_kernels.convolution(...)
     aten.convolution_backward.default(...)
     ```
   - 也就是说 Conv2d 前向/反向仍走 `aten::mkldnn_convolution` / `aten::convolution_backward`，这些本来就是 eager 路径使用的 oneDNN/MKL 优化实现。
   - Inductor 能融合的主要是 relu、dropout、max\_pool、log\_softmax 等逐元素/轻量算子；对 Conv 这个主要耗时算子没有替换成更快实现。
2. **Inductor 额外引入生成 kernel 和布局转换开销**
   - 生成代码中有大量：
     ```text
     cpp_fused_native_dropout_0
     cpp_fused_relu_1
     cpp_fused_max_pool2d_with_indices_native_dropout...
     cpp_fused__log_softmax_4
     cpp_fused_convolution_backward_5
     ```
   - 以及大量 `empty_strided_cpu` 临时 buffer、`reinterpret_tensor` 布局视图。
   - Profiler 中 compile 模式出现：
     ```text
     aten::copy_        220 calls
     aten::_to_copy     205 calls
     CompiledFxGraph    self CPU 约 65 ms / 5 steps
     ```
   - 这些额外 kernel 调用、布局转换、临时 buffer 和 Python/C++ binding 开销，在小 batch=64 时被放大。
3. **核心卷积/矩阵算子在 compile 路径下反而更慢**

   Profiler 5 个训练 step（CPU self time）：
   | 算子                           |    eager |  compile |
   | ---------------------------- | -------: | -------: |
   | `aten::mkldnn_convolution`   |  12.0 ms |  20.3 ms |
   | `aten::convolution_backward` |  28.7 ms |  52.9 ms |
   | `aten::mm`                   |   3.6 ms |   6.4 ms |
   | `aten::addmm`                |   2.0 ms |   5.7 ms |
   | 总 self CPU time              | 115.7 ms | 175.6 ms |
   结合生成代码可见，Inductor 在某些 conv 输入/权重上做了布局变换（例如把 conv2 权重变成 channels-last stride 后传给 `extern_kernels.convolution`），但没有相应地把整条链路都转换为最优布局，导致 oneDNN 在额外布局/stride 上执行，反而比 eager 更慢。
4. **编译开销**
   - 冷编译约 12\~32 秒，cache 命中后首个调用仍需约 1.1 秒。
   - 对短训练或小模型，这部分开销无法摊薄。

**结论：** 在 Windows CPU + 小 batch + oneDNN 已高度优化的卷积模型上，Inductor 的融合收益不足以抵消额外布局转换、临时 buffer、kernel 调度和编译开销，因此实际是负优化。

补充试验：关闭 Inductor 布局优化（`torch._inductor.config.layout_optimization = False`）后，50 batches 为 0.0335 s/batch，较默认 compile 的 0.0358 s/batch 略有改善，但仍明显慢于 eager 的约 0.023 s/batch。说明主要瓶颈仍是 **CPU 卷积没有生成更快的 Inductor kernel + 额外生成 kernel/调度开销**，不是单靠关闭 layout optimization 能解决。

### 9.2 为什么 BF16 autocast 慢约 20 倍

- 该 CPU 检测结果为：
  ```text
  torch.backends.cpu.get_cpu_capability() == "AVX2"
  ```
- 没有 AVX512-BF16 / AMX 硬件加速。
- PyTorch CPU 上 BF16 autocast 会走软件转换/低效 kernel（大量 fp32↔bf16 转换与不优化的卷积实现），所以反而比纯 fp32 eager 慢一个数量级以上。
- 这类优化只有在支持 BF16/AMX 的 CPU（如部分 Xeon、Sapphire Rapids 等）上才有意义。

### 9.3 为什么动态 int8 量化收益只有 +0.5%

对推理测试集做 profiler，算子耗时占比如下：

| 算子                             | Self CPU 占比 |
| ------------------------------ | ----------: |
| `aten::mkldnn_convolution`     |       54.2% |
| `max_pool2d`（含 `with_indices`） |     约 29.9% |
| `clamp_min` / ReLU             |       10.7% |
| `aten::addmm`（Linear）          |        4.5% |
| 其他                             |        < 1% |

说明：

- 模型推理主要耗时在 Conv2d + MaxPool2d，Linear 只占约 **4.5%**。
- `torch.ao.quantization.quantize_dynamic` 只量化 `nn.Linear`，未量化 Conv2d。
- 用 Amdahl 定律估算：即使 Linear 完全加速 2 倍，整体最多：
  ```text
  S = 1 / (0.955 + 0.045/2) ≈ 1.023（+2.3%）
  ```
- 实际量化后的 Linear 可能受量化/反量化开销影响，动态量化测得约 -2.5%，与 Amdahl 上限一致。
- 后续改用 **FX static int8 量化 Conv2d + Linear**（fbgemm，20 batch 校准），覆盖真正瓶颈 Conv2d，推理吞吐提升 **+32%\~+43%**，准确率 97.09% → 97.05%，已验证解决问题。

### 9.4 为什么 channels\_last 训练收益低于推理收益

- 推理时 Conv2d + MaxPool 占比更高，channels\_last 直接改善卷积的通道布局与 oneDNN 访问模式，收益可达 +14.2%。
- 训练时还包含：
  - 反向传播（conv backward、max\_pool backward、dropout backward 等）
  - optimizer（Adadelta 的更新）
  - Linear、loss、随机 mask 等
- 这些非 channels\_last 受益部分摊薄了总时间，因此完整 epoch 训练收益约 +7.7%。
- 另外训练基准预先转换了 batch 布局，真实在线训练若在 DataLoader 中逐 batch 转换，会带来少量额外开销，收益可能略低于 +7.7%。

### 9.5 针对所有耗时问题的解决方案

| 问题                                 | 解决方式                                                                                            | 验证结果                                             |
| ---------------------------------- | ----------------------------------------------------------------------------------------------- | ------------------------------------------------ |
| `torch.compile` 在 CPU 3x3 卷积上更慢    | 不在当前 Windows CPU 训练场景启用；改用 eager + `channels_last`；GPU/Triton 场景再启用                             | **训练完整 epoch 22.33s（+7.7%）；**compile 仍慢于 eager   |
| Inductor 强制 channels-last 布局带来额外拷贝 | 关闭 `layout_optimization` 只能小幅改善（0.0335 vs 0.0358 s/batch），仍不如 eager，因此直接使用 eager channels\_last | 避免 Inductor 额外布局转换与生成 kernel 开销                  |
| BF16 autocast 慢约 20 倍              | 当前 CPU 只有 AVX2，不使用 BF16；保持 FP32；如需低精度推理使用 int8 静态量化                                             | 避免 20x 性能退化                                      |
| 动态 int8 只量化 Linear 收益小             | 改为 FX static int8，量化 Conv2d + Linear，使用 20 个 batch 校准                                           | 推理吞吐 **+32%\~+43%**，准确率 97.09%→97.05% |
| 线程数不是最优                            | 保持默认 24 线程                                                                                      | 8/32 线程都更慢                                       |
| 训练/推理中间布局频繁转换                      | 训练/推理统一使用 `channels_last`；在线 DataLoader 可考虑把布局转换前置到数据管道                                         | 训练 +7.7%，推理 +10.9%\~+18%                         |
| 量化后精度风险                            | 校准集使用训练数据，验证全测试集准确率                                                                             | 97.09% → 97.05%，仅 -0.04pp                        |

**当前项目最佳配置：**

```text
训练：
  eager PyTorch
  model.to(memory_format=torch.channels_last)
  input/target 的 batch 预转换为 channels_last（或 DataLoader 前置）
  threads = 24
  不启用 torch.compile / BF16

推理：
  可选方案 A：channels_last + FP32（精度完全不变，约 +11%~+18%）
  推荐方案 B：FX static int8（Conv2d + Linear，fbgemm，20 batch 校准）
              约 +32%\~+43% 推理吞吐，精度下降约 0.04pp
```

***

## 10. 复现命令

```powershell
cd D:\TraeCode\compile\experiments\real-model-optimization

# 进入 MSVC 环境（torch.compile 需要 cl.exe）
& "D:\AppData\Local\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\Launch-VsDevShell.ps1" -Arch amd64 -SkipAutomaticLocation

# 基准 200 batches
C:\Tools\Python312\python.exe bench_mnist.py --mode eager --batches 200 --json-out result_eager_200.json

# channels_last 训练
C:\Tools\Python312\python.exe bench_mnist.py --mode eager --memory-format channels_last --batches 200 --json-out result_channels_last_200.json

# torch.compile
C:\Tools\Python312\python.exe bench_mnist.py --mode compile --batches 200 --json-out result_compile_200.json

# 完整 epoch
C:\Tools\Python312\python.exe bench_mnist.py --mode eager --batches 938 --json-out result_eager_epoch.json
C:\Tools\Python312\python.exe bench_mnist.py --mode eager --memory-format channels_last --batches 938 --json-out result_channels_last_epoch.json

# 推理优化对比
C:\Tools\Python312\python.exe bench_inference.py
```

***

## 11. GPU 测试方式与命令

`bench_mnist.py` 已支持 CUDA 版本，新增能力：

- `--device cpu|cuda|auto`
- CUDA Event 计时（warmup 后计时，前后 `torch.cuda.synchronize()`）
- 峰值显存统计 `peak_gpu_memory_mb`
- AMP：`--amp-dtype bf16|fp16`，CUDA FP16 自动使用 `GradScaler`
- CUDA 下自动开启 `torch.backends.cudnn.benchmark = True`（可用 `--no-cudnn-benchmark` 关闭）
- 输出记录 `torch_cuda`、`cuda_available`、`cudnn_allow_tf32`、`matmul_allow_tf32`
- 优化前 DataLoader 支持 `--num-workers` / `--pin-memory`，随后把 batch 预加载到目标设备做纯计算基准

GPU 环境要求：

```bash
nvidia-smi
python -c "import torch; print(torch.__version__, torch.cuda.is_available(), torch.cuda.get_device_name(0), torch.version.cuda)"
```

需要安装 CUDA 版 PyTorch，例如：

```bash
pip install torch torchvision --index-url https://download.pytorch.org/whl/cu124
```

常用 GPU 测试命令：

```powershell
cd experiments/real-model-optimization

# 1. GPU FP32 eager 基线
C:\Tools\Python312\python.exe bench_mnist.py `
  --device cuda --mode eager --batches 200 --batch-size 256 `
  --num-workers 4 --pin-memory `
  --json-out result_gpu_eager.json

# 2. GPU channels_last
C:\Tools\Python312\python.exe bench_mnist.py `
  --device cuda --mode eager --memory-format channels_last `
  --batches 200 --batch-size 256 --num-workers 4 --pin-memory `
  --json-out result_gpu_channels_last.json

# 3. GPU BF16 混合精度
C:\Tools\Python312\python.exe bench_mnist.py `
  --device cuda --mode eager --amp-dtype bf16 `
  --batches 200 --batch-size 256 --num-workers 4 --pin-memory `
  --json-out result_gpu_bf16.json

# 4. GPU FP16 + GradScaler
C:\Tools\Python312\python.exe bench_mnist.py `
  --device cuda --mode eager --amp-dtype fp16 `
  --batches 200 --batch-size 256 --num-workers 4 --pin-memory `
  --json-out result_gpu_fp16.json

# 5. GPU torch.compile + channels_last
C:\Tools\Python312\python.exe bench_mnist.py `
  --device cuda --mode compile --memory-format channels_last `
  --batches 200 --batch-size 256 --num-workers 4 --pin-memory `
  --json-out result_gpu_compile.json
```

注意：

- GPU 上 `torch.compile` 使用 Triton/Inductor，首次编译时间单独记录在 `compile_warmup_sec`
- MNIST 模型较小，GPU 上建议增大 batch size（256/512/1024）或换中等模型，避免 launch overhead 主导
- `bench_inference.py` 中的 FX static int8 使用 `fbgemm` CPU qconfig，不能直接用于 CUDA；GPU 上低精度推理应使用 TensorRT / ONNX Runtime CUDA / TorchAO / FP8 等方案
- 对比 FP32 与 TF32/AMP 时，请记录 `cudnn_allow_tf32` / `matmul_allow_tf32`，确保基线配置一致

***

## 12. 局限

- 只测试了单机 CPU 与单卡 L40S，不代表其他 GPU、NPU、服务器 CPU 上的收益
- `channels_last` 基准中对训练 batch 做了预转换，实际在线 DataLoader 布局转换会引入少量开销
- `torch.compile` 结果依赖 PyTorch 版本、编译器工具链、缓存状态和小 batch 设置
- 没有做完整 14 epoch 收敛曲线对比与多轮统计显著性分析
- FX static int8 只在 200-batch 训练后的模型上验证了推理精度；完整 14 epoch 训练后的量化精度和校准集选择仍需复测
- `torch.ao.quantization` 在当前 PyTorch 版本已有弃用提示，后续可迁移到 torchao / pt2e 量化 API

***

## 13. 服务器 GPU 实测（NVIDIA L40S）

### 13.1 服务器硬件与软件

```text
GPU: NVIDIA L40S, 49140 MiB (48GB) 显存, Compute Capability 8.9
Driver: 610.57.04 (CUDA UMD 13.3)
CPU: AMD EPYC 7A23 48-Core Processor, 2 sockets, 192 vCPU
内存: 503 GiB
系统: Ubuntu 24.04.4 LTS
PyTorch: 2.10.0+cu128 (torch.version.cuda = 12.8)
torchvision: 0.25.0+cu128
Triton: 3.6.0
```

### 13.2 小模型 MNIST（验证 GPU 改造与 AMP 路径，batch=256，200 batches）

| 配置 | 总耗时 | samples/s | 峰值显存 | 测试准确率 |
| --- | ---: | ---: | ---: | ---: |
| eager fp32 (contiguous) | 0.325 s | 157,468 | 329.6 MB | 97.98% |
| eager fp32 channels_last | 0.344 s | 148,721 | 328.2 MB | 98.02% |
| eager bf16 | 0.303 s | 169,115 | 259.1 MB | 98.00% |
| eager fp16 + GradScaler | 0.340 s | 150,728 | 258.6 MB | 97.88% |

结论：

- MNIST 模型太小，单步只有约 1.5ms，受 kernel launch 开销主导；BF16 约 +7.4%，channels_last / FP16 在该规模下略慢（噪声级别），显存约 -21%
- 说明优化收益必须结合模型规模判断，小模型上 GPU 优化空间有限

### 13.3 约 20GB 显存负载下的大模型训练（ResNet50，batch=256，合成 GPU 数据）

峰值显存基线约 **22.34 GB**（20G 级显存负载），每个配置 warmup 3 步、计时 8 步，CUDA Event 计时：

| 配置 | 单步耗时 | samples/s | 相对基线加速 | 峰值显存 | 显存变化 | 首次编译耗时 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| eager fp32 contiguous（基线） | 0.3709 s | 690.2 | 1.00x | 22.34 GB | — | — |
| eager fp32 channels_last | 0.3275 s | 781.8 | **+13.3%** | 22.35 GB | 0% | — |
| eager bf16 | 0.2069 s | 1237.3 | **+79.3%** | 12.40 GB | **-44.5%** | — |
| eager fp16 + GradScaler | 0.1977 s | 1294.9 | **+87.6%** | 12.40 GB | **-44.5%** | — |
| torch.compile fp32 | 0.2796 s | 915.7 | **+32.7%** | 22.06 GB | -1.3% | 54.5 s |
| **compile + bf16 + channels_last** | **0.1309 s** | **1955.7** | **+183.5%（2.84x）** | **11.97 GB** | **-46.4%** | 74.9 s |

结论：

- 在约 20GB 显存的大模型训练负载上，本机验证过的本地优化全部生效且收益显著：
  - `channels_last` 单独 +13.3%
  - AMP BF16/FP16 单独约 +79%~+88%，同时显存下降约 44%，等价于同显存下可放大 batch
  - `torch.compile`（L40S 上走 Triton/Inductor）单独 +32.7%
  - 组合优化（compile + BF16 + channels_last）达到 **2.84x 吞吐**，峰值显存降到约 12GB
- 与 CPU（Windows/oneDNN）上 `torch.compile` 负优化的结论相反：GPU 上 Inductor 能生成/融合 Triton kernel，收益明显；再次验证“优化必须结合硬件与后端判断”
- 编译开销需计入：compile 路径首次编译约 55~75s，长训练可摊薄，短训练需谨慎

结果文件：`result_gpu_*.json`、`large_*.json`、`model_*.json`；脚本：[bench_gpu_large.py](bench_gpu_large.py)（支持 `resnet101/152`、`wide_resnet50_2`、`convnext_base/large`、`densenet161`、`vit_b_16/l_16` 及 `--image-size`）

复现命令（服务器）：

```bash
cd /root/work/real-model-optimization
PY=/data/miniconda/envs/torch/bin/python

# 20G 级负载基线
$PY bench_gpu_large.py --model resnet50 --mode eager --batch-size 256 --steps 8 --warmup 3
# 组合优化
$PY bench_gpu_large.py --model resnet50 --mode compile --amp-dtype bf16 \
  --memory-format channels_last --batch-size 256 --steps 8 --warmup 3
```

### 13.4 其他更大模型与不同数据规模（约 20GB 显存负载）

为验证优化结论是否具有普适性，在 L40S 上扩展测试了更大/不同类型的模型（ResNet101/152、WideResNet50_2、ConvNeXt-Base、DenseNet161、ViT-B/16），以及更大输入分辨率的数据（ResNet50 384x384）。各配置通过调整 batch size 让基线峰值显存保持在约 19~24GB，每个配置 warmup 2 步、计时 6 步（`model_*.json`）：

| 模型 | batch | 输入 | 基线单步 / 吞吐 | 基线峰值显存 | channels_last | BF16 | compile+BF16+channels_last | 组合峰值显存 | 首次编译 |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| ResNet101 | 160 | 224x224 | 0.3399 s / 470.7 | 20.03 GB | +15.6% | +90.5% | **2.83x**（0.1203 s / 1330.1） | 10.62 GB（-47.0%） | 33.5 s |
| ResNet152 | 128 | 224x224 | 0.3714 s / 344.7 | 22.26 GB | +15.7% | +93.6% | **2.76x**（0.1346 s / 950.9） | 11.76 GB（-47.2%） | 139.6 s |
| WideResNet50_2 | 192 | 224x224 | 0.4107 s / 467.5 | 21.54 GB | +13.0% | +86.8% | **2.78x**（0.1479 s / 1298.2） | 11.49 GB（-46.7%） | 76.6 s |
| ConvNeXt-Base | 96 | 224x224 | 0.4935 s / 194.5 | 22.03 GB | +0.2% | +209.2% | **4.01x**（0.1229 s / 780.8） | 11.94 GB（-45.8%） | 78.4 s |
| DenseNet161 | 80 | 224x224 | 0.2547 s / 314.1 | 18.77 GB | +10.0% | +86.0% | **2.65x**（0.0960 s / 833.3） | 9.68 GB（-48.4%） | 336.0 s |
| ResNet50 | 96 | 384x384 | 0.3986 s / 240.8 | 24.11 GB | +9.6% | +80.6% | **2.74x**（0.1456 s / 659.2） | 12.67 GB（-47.4%） | 75.8 s |
| ViT-B/16 | 160 | 224x224 | 0.6486 s / 246.7 | 20.41 GB | — | +191.4% | **4.06x**（0.1596 s / 1002.6，compile+BF16） | 11.62 GB（-43.0%） | 28.9 s |

补充：ViT-B/16 使用 FP16 + GradScaler 单步 0.2266s（+186.3%，2.86x），显存 11.78GB（-42.3%）；ResNet50 224x224 上 FP16 为 1.88x（见 13.3）。

结论：

- **AMP 收益随模型/负载增大而提升**：ResNet 系列约 +81%~+94%，ConvNeXt-Base / ViT-B/16 达到 **~3.0x**；所有模型显存下降 **42%~48%**
- **组合优化稳定在 2.65x~4.06x**：CNN 类约 2.65x~2.83x，ConvNeXt-Base 4.01x，ViT-B/16 4.06x；约 20GB 负载经优化后峰值显存降到约 10~12GB
- **channels_last 依赖算子结构**：ResNet/DenseNet 卷积主导，收益 +9.6%~+15.7%；ConvNeXt-Base 以 7x7 depthwise conv + LayerNorm 为主，收益仅 +0.2%（基本无效）
- **ViT 等 Transformer 不需要 channels_last**，主要收益来自 AMP 与 compile；compile 首次编译 28.9s 相对较轻
- **编译成本差异大**：ViT-B/16 约 29s，ResNet101 约 34s，ResNet 系列/ConvNeXt 约 76~140s，DenseNet161 高达 336s；短训练需权衡
- **不同数据规模**：ResNet50 输入从 224 增大到 384（batch 调整到 96，基线峰值 24.11GB），基线每样本吞吐下降，但优化加速比仍保持 2.74x，结论一致
- **数据说明**：服务器外网下载数据集速度仅约 14~17 KB/s，无法直接拉取 CIFAR/ImageNet 等大数据集；大模型基准使用 GPU 上按真实形状生成的合成数据测吞吐/显存，真实数据精度验证仍以本地 MNIST（13.2）为准

复现命令示例：

```bash
cd /root/work/real-model-optimization
PY=/data/miniconda/envs/torch/bin/python

# 更大模型基线
$PY bench_gpu_large.py --model resnet152 --batch-size 128 --steps 6 --warmup 2
# 组合优化
$PY bench_gpu_large.py --model convnext_base --batch-size 96 --mode compile \
  --amp-dtype bf16 --memory-format channels_last --steps 6 --warmup 2
# 大输入数据
$PY bench_gpu_large.py --model resnet50 --batch-size 96 --image-size 384 \
  --mode compile --amp-dtype bf16 --memory-format channels_last --steps 6 --warmup 2
# Transformer
$PY bench_gpu_large.py --model vit_b_16 --batch-size 160 --mode compile \
  --amp-dtype bf16 --steps 6 --warmup 2
```

### 13.5 完整训练对比（ResNet50，完整 14 epochs，接近最大显存）

测试目的：不再只测少量 step，而是完整跑完一个训练项目的 14 个 epoch，对比编译优化前（eager FP32 contiguous）与优化后（`torch.compile + BF16 autocast + channels_last`）的完整训练耗时、显存和精度。

实验条件（两次完全一致）：

```text
模型: ResNet50（torchvision, weights=None, 1000 类输出）
数据: MNIST 放大为 3 通道 224x224 图像（真实数据集）
      60000 训练 / 10000 测试；预处理 28->224 在计时前完成（每条约 3.4s，不计入训练耗时）
batch_size: 512（每个 epoch 117 个完整 batch，drop_last，共 59904 样本；两个配置相同）
epochs: 14（完整训练，共 1638 steps）
优化器: AdamW(lr=1e-3, weight_decay=1e-4)
seed: 1（相同初始化、相同每个 epoch 的数据顺序）
计时: CUDA Event；每个 epoch 训练后测测试集准确率
```

实测结果（`full_resnet50_eager_fp32.json`、`full_resnet50_compile_bf16_chlast.json`）：

| 指标 | 编译优化前：eager FP32 contiguous | 编译优化后：compile + BF16 + channels_last | 对比 |
| --- | ---: | ---: | ---: |
| 总训练耗时（14 epochs / 1638 steps） | 1262.34 s（21.04 min） | 445.77 s（7.43 min） | **2.83x（+183.2%）** |
| 平均每 epoch 训练耗时 | 89.58 s | 31.80 s | 2.82x |
| 评估耗时（14 次测试集） | 69.49 s | 32.78 s | 2.12x |
| 训练 + 评估总耗时 | 1331.87 s（22.20 min） | 478.58 s（7.98 min） | 2.78x |
| 首次编译耗时（compile warmup） | — | 33.01 s | — |
| 含首次编译的端到端耗时 | 1331.87 s | 511.59 s（8.53 min） | **2.60x（+160.3%）** |
| 峰值显存 | 44.46 GB（占 47.4 GB 的 93.8%） | 20.94 GB | **-52.9%** |
| 测试集最终准确率（epoch 14） | 99.31% | 98.94% | -0.37 pp |

结论：

- 在完整 14 epochs、1638 steps 的真实训练流程上，compile + BF16 + channels_last 将总训练耗时从 **21.04 min 降到 7.43 min（2.83x）**；即使把 33s 首次编译也算入，端到端仍有 **2.60x** 加速
- 编译优化前基线峰值显存 44.46GB，接近 L40S 47.4GB 上限（约 94%），满足“显卡用到最大”；训练期间 GPU 利用率 100%。优化后峰值显存降到 20.94GB（-52.9%）
- 精度基本持平：99.31% → 98.94%（-0.37 个百分点）；两种配置都使用相同 seed、数据顺序、优化器、学习率、batch size 和 epoch 数
- 注意：计时不含 28->224 数据预处理（每条约 3.4s）；优化后 BF16 存在正常数值差异，若对精度敏感建议用 FP32 编译或做精度校准

复现命令（服务器）：

```bash
cd /root/work/real-model-optimization
PY=/data/miniconda/envs/torch/bin/python

# 优化前：eager FP32 contiguous，完整 14 epochs
$PY bench_resnet_full.py --mode eager --memory-format contiguous --amp-dtype none \
  --batch-size 512 --image-size 224 --epochs 14 --lr 0.001 --seed 1 \
  --json-out full_resnet50_eager_fp32.json

# 优化后：compile + BF16 + channels_last，完整 14 epochs
$PY bench_resnet_full.py --mode compile --memory-format channels_last --amp-dtype bf16 \
  --batch-size 512 --image-size 224 --epochs 14 --lr 0.001 --seed 1 \
  --json-out full_resnet50_compile_bf16_chlast.json
```
