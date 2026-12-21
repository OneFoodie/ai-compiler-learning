#!/usr/bin/env python3
"""P3-6 中端优化闭环的轻量回归测试。

覆盖：
1. 真实数据数值基线（matmul -> bias_add -> relu -> quantize）
2. mini-fuse 高层融合与 lowering
3. mini-linalg-fuse 对 elementwise linalg.generic 的融合
4. mini-quant-propagate 量化链融合与 lowering
5. bufferization 后的 memref.alloc 数量对比
6. 新融合算子非法 shape 的 verifier 诊断
"""

from __future__ import annotations

import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
MINI_OPT = ROOT / "build" / "tools" / "Release" / "mini-opt.exe"
EXAMPLES = ROOT / "examples"


def run_opt(source: pathlib.Path, *passes: str) -> subprocess.CompletedProcess[str]:
    args = [str(MINI_OPT), str(source), *passes]
    return subprocess.run(
        args,
        cwd=ROOT,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )


def require_ok(result: subprocess.CompletedProcess[str], label: str) -> str:
    if result.returncode != 0:
        print(f"FAIL: {label}, exit={result.returncode}")
        print(result.stderr)
        raise SystemExit(1)
    return result.stdout


def op_count(ir: str, pattern: str) -> int:
    return len(re.findall(pattern, ir))


def check(condition: bool, label: str) -> None:
    if not condition:
        print(f"FAIL: {label}")
        raise SystemExit(1)
    print(f"PASS: {label}")


def numeric_baseline() -> None:
    x = [[1.0, 2.0, 3.0], [4.0, 5.0, 6.0]]
    w = [[1.0, 0.0, 1.0, 0.0], [0.0, 1.0, 0.0, 1.0], [1.0, 1.0, 0.0, 1.0]]
    bias = [0.0, -8.0, 2.0, -12.0]

    matmul = [
        [sum(x[i][k] * w[k][j] for k in range(3)) for j in range(4)]
        for i in range(2)
    ]
    check(
        matmul == [[4.0, 5.0, 1.0, 5.0], [10.0, 11.0, 4.0, 11.0]],
        "真实数据基线: matmul",
    )

    biased = [[matmul[i][j] + bias[j] for j in range(4)] for i in range(2)]
    check(
        biased == [[4.0, -3.0, 3.0, -7.0], [10.0, 3.0, 6.0, -1.0]],
        "真实数据基线: bias_add",
    )

    relu = [[max(v, 0.0) for v in row] for row in biased]
    check(
        relu == [[4.0, 0.0, 3.0, 0.0], [10.0, 3.0, 6.0, 0.0]],
        "真实数据基线: relu",
    )

    scale = 0.5
    quantized = []
    for row in relu:
        qrow = []
        for v in row:
            q = round(v / scale)
            qrow.append(max(-128, min(127, q)))
        quantized.append(qrow)
    check(
        quantized == [[8, 0, 6, 0], [20, 6, 12, 0]],
        "真实数据基线: quantize (scale=0.5, zp=0)",
    )


def test_mini_fuse() -> None:
    source = EXAMPLES / "ai_mlp.mlir"
    out = require_ok(run_opt(source, "--mini-fuse"), "mini-fuse")
    check(
        op_count(out, r"\bmini\.fused_matmul_bias_relu\b") == 1,
        "mini-fuse 生成 mini.fused_matmul_bias_relu",
    )
    check(
        op_count(out, r"\bmini\.matmul\b") == 0
        and op_count(out, r"\bmini\.bias_add\b") == 0
        and op_count(out, r"\bmini\.relu\b") == 0,
        "mini-fuse 移除原 matmul/bias_add/relu 链",
    )

    lowered = require_ok(
        run_opt(source, "--mini-fuse", "--mini-lower-tensor"),
        "mini-fuse + mini-lower-tensor",
    )
    check("mini." not in lowered, "融合算子 lowering 后无残留 mini op")
    check(
        op_count(lowered, r"linalg\.matmul") == 0
        and op_count(lowered, r"linalg\.generic") == 1,
        "融合算子降为单个 reduction+epilogue linalg.generic",
    )
    check(
        "arith.mulf" in lowered
        and "arith.addf" in lowered
        and "arith.maxnumf" in lowered
        and "arith.select" in lowered
        and "linalg.index" in lowered,
        "单 generic 同时包含 matmul / bias / relu 逻辑",
    )

    unfused = require_ok(
        run_opt(source, "--mini-lower-tensor"), "mini-lower-tensor unfused"
    )
    check(
        op_count(unfused, r"linalg\.generic") == 2,
        "未融合路径产生 2 个 linalg.generic",
    )


def test_bias_relu_only_fuse() -> None:
    source_text = """func.func @epilogue(%x: tensor<2x4xf32>, %b: tensor<4xf32>)
    -> tensor<2x4xf32> {
  %0 = mini.bias_add %x, %b
      : tensor<2x4xf32>, tensor<4xf32> -> tensor<2x4xf32>
  %1 = mini.relu %0 : tensor<2x4xf32> -> tensor<2x4xf32>
  return %1 : tensor<2x4xf32>
}
"""
    with tempfile.NamedTemporaryFile(
        "w", suffix=".mlir", delete=False, encoding="utf-8"
    ) as f:
        f.write(source_text)
        path = pathlib.Path(f.name)
    try:
        out = require_ok(run_opt(path, "--mini-fuse"), "bias_add + relu only fuse")
        check(
            op_count(out, r"\bmini\.fused_bias_relu\b") == 1
            and op_count(out, r"\bmini\.bias_add\b") == 0
            and op_count(out, r"\bmini\.relu\b") == 0,
            "mini-fuse 融合独立 bias_add + relu",
        )
        lowered = require_ok(
            run_opt(path, "--mini-fuse", "--mini-lower-tensor"),
            "bias_relu fused lower",
        )
        check(
            op_count(lowered, r"linalg\.generic") == 1
            and "arith.addf" in lowered
            and "arith.maxnumf" in lowered,
            "fused_bias_relu 降为单个 linalg.generic",
        )
    finally:
        path.unlink(missing_ok=True)


def test_linalg_fuse() -> None:
    source = EXAMPLES / "ai_mlp.mlir"
    out = require_ok(
        run_opt(source, "--mini-lower-tensor", "--mini-linalg-fuse"),
        "mini-lower-tensor + mini-linalg-fuse",
    )
    check(
        op_count(out, r"linalg\.generic") == 1,
        "mini-linalg-fuse 将 2 个 elementwise generic 合并为 1 个",
    )
    check(
        "arith.addf" in out and "arith.maxnumf" in out,
        "融合后的 generic 同时包含 addf 与 maxnumf",
    )


def test_quant_propagate() -> None:
    source = EXAMPLES / "ai_quant.mlir"
    fused = require_ok(run_opt(source, "--mini-quant-propagate"), "mini-quant-propagate")
    check(
        op_count(fused, r"\bmini\.quantized_linear\b") == 1,
        "mini-quant-propagate 生成 mini.quantized_linear",
    )
    check(
        op_count(fused, r"\bmini\.quantize\b") == 0
        and op_count(fused, r"\bmini\.qmatmul\b") == 0
        and op_count(fused, r"\bmini\.dequantize\b") == 0,
        "mini-quant-propagate 移除原 quantize/qmatmul/dequantize 链",
    )
    check(
        "input_scale = 5.000000e-02" in fused
        and "output_scale = 5.000000e-02" in fused,
        "mini.quantized_linear 保留量化 scale 属性",
    )

    lowered = require_ok(
        run_opt(source, "--mini-quant-propagate", "--mini-lower-tensor"),
        "mini-quant-propagate + mini-lower-tensor",
    )
    check("mini." not in lowered, "量化融合算子 lowering 后无残留 mini op")
    check(
        op_count(lowered, r"linalg\.quantized_matmul") == 0
        and op_count(lowered, r"linalg\.generic") == 2,
        "量化融合 lower 为 fused quantize+matmul generic 与 dequantize generic",
    )
    check(
        "math.roundeven" in lowered
        and "arith.extsi" in lowered
        and "arith.muli" in lowered,
        "量化融合 generic 内含量化与整数乘法逻辑",
    )


def test_bufferization_memory() -> None:
    source = EXAMPLES / "ai_mlp.mlir"
    buf_args = ("--one-shot-bufferize=bufferize-function-boundaries=true",)
    unfused = require_ok(
        run_opt(source, "--mini-lower-tensor", *buf_args),
        "unfused bufferize",
    )
    fused = require_ok(
        run_opt(source, "--mini-fuse", "--mini-lower-tensor", *buf_args),
        "fused bufferize",
    )
    linalg_fused = require_ok(
        run_opt(source, "--mini-lower-tensor", "--mini-linalg-fuse", *buf_args),
        "linalg-fused bufferize",
    )
    reused = require_ok(
        run_opt(source, "--mini-lower-tensor", *buf_args, "--mini-buffer-reuse"),
        "unfused bufferize + mini-buffer-reuse",
    )
    alloc_unfused = op_count(unfused, r"memref\.alloc\(\)")
    alloc_fused = op_count(fused, r"memref\.alloc\(\)")
    alloc_linalg_fused = op_count(linalg_fused, r"memref\.alloc\(\)")
    alloc_reused = op_count(reused, r"memref\.alloc\(\)")
    print(
        f"INFO: memref.alloc count: unfused={alloc_unfused}, "
        f"high-level-fused={alloc_fused}, linalg-fused={alloc_linalg_fused}, "
        f"unfused-reused={alloc_reused}"
    )
    check(
        alloc_fused < alloc_unfused,
        "单 kernel 融合后 bufferization 的 memref.alloc 数量减少",
    )
    check(
        alloc_linalg_fused < alloc_unfused,
        "linalg-fuse 后 bufferization 的 memref.alloc 数量减少",
    )
    check(
        alloc_reused < alloc_unfused,
        "mini-buffer-reuse 复用死亡 buffer 后 memref.alloc 数量减少",
    )

    loops = require_ok(
        run_opt(
            source,
            "--mini-fuse",
            "--mini-lower-tensor",
            *buf_args,
            "--convert-linalg-to-loops",
        ),
        "fused bufferize + convert-linalg-to-loops",
    )
    check("scf.for" in loops and "memref.load" in loops, "融合后可继续降为 scf 循环")


def test_tile_and_vectorize() -> None:
    source = EXAMPLES / "ai_mlp.mlir"
    tiled = require_ok(
        run_opt(source, "--mini-lower-tensor", "--mini-tile"),
        "mini-lower-tensor + mini-tile",
    )
    check(
        "scf.for" in tiled and op_count(tiled, r"linalg\.matmul") >= 1,
        "mini-tile 对 linalg.matmul 生成分块 scf.for 循环",
    )
    fused_tiled = require_ok(
        run_opt(source, "--mini-fuse", "--mini-lower-tensor", "--mini-tile"),
        "fused + mini-tile",
    )
    check(
        "scf.for" in fused_tiled and "linalg.generic" in fused_tiled,
        "mini-tile 也能对融合后的单 generic 分块",
    )

    vectorized = require_ok(
        run_opt(source, "--mini-lower-tensor", "--mini-vectorize"),
        "mini-lower-tensor + mini-vectorize",
    )
    check(
        "vector.transfer_read" in vectorized
        and "vector.multi_reduction" in vectorized,
        "mini-vectorize 将 linalg.matmul 向量化",
    )
    check(
        op_count(vectorized, r"linalg\.matmul") == 0,
        "向量化后原 linalg.matmul 被替换",
    )


def test_fused_verifier() -> None:
    bad = """func.func @bad(%a: tensor<2x3xf32>, %b: tensor<3x4xf32>, %bias: tensor<3xf32>)
    -> tensor<2x4xf32> {
  %0 = mini.fused_matmul_bias_relu %a, %b, %bias
      : tensor<2x3xf32>, tensor<3x4xf32>, tensor<3xf32> -> tensor<2x4xf32>
  return %0 : tensor<2x4xf32>
}
"""
    with tempfile.NamedTemporaryFile(
        "w", suffix=".mlir", delete=False, encoding="utf-8"
    ) as f:
        f.write(bad)
        bad_path = pathlib.Path(f.name)
    try:
        result = run_opt(bad_path)
        check(
            result.returncode != 0 and "bias 长度" in (result.stderr + result.stdout),
            "mini.fused_matmul_bias_relu verifier 拒绝非法 bias shape",
        )
    finally:
        bad_path.unlink(missing_ok=True)


def main() -> int:
    if not MINI_OPT.exists():
        print(f"mini-opt not found: {MINI_OPT}")
        return 1

    numeric_baseline()
    test_mini_fuse()
    test_bias_relu_only_fuse()
    test_linalg_fuse()
    test_quant_propagate()
    test_bufferization_memory()
    test_tile_and_vectorize()
    test_fused_verifier()
    print("All P3-6 checks passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
