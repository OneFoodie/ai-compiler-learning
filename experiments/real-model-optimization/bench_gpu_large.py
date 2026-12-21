#!/usr/bin/env python3
"""Large-model GPU training benchmark (~20GB memory footprint workload).

Trains a torchvision CNN on synthetic GPU-resident data so the benchmark
measures pure compute/memory behavior. Compares local optimizations:
  - channels_last memory format
  - BF16 / FP16 autocast (GradScaler for FP16)
  - torch.compile (TorchInductor + Triton on CUDA)
  - combined compile + channels_last + BF16
"""

from __future__ import annotations

import argparse
import json
import pathlib
import time
from contextlib import nullcontext

import torch
from torchvision import models


def build_model(name: str) -> torch.nn.Module:
    builders = {
        "resnet50": models.resnet50,
        "resnet101": models.resnet101,
        "resnet152": models.resnet152,
        "wide_resnet50_2": models.wide_resnet50_2,
        "densenet161": models.densenet161,
        "convnext_base": models.convnext_base,
        "convnext_large": models.convnext_large,
        "vit_b_16": models.vit_b_16,
        "vit_l_16": models.vit_l_16,
    }
    if name not in builders:
        raise ValueError(f"unknown model: {name}")
    return builders[name](weights=None)


def autocast_ctx(device, amp_dtype: str):
    if amp_dtype == "bf16":
        return torch.autocast(device_type=device.type, dtype=torch.bfloat16)
    if amp_dtype == "fp16":
        return torch.autocast(device_type=device.type, dtype=torch.float16)
    return nullcontext()


def make_batches(
    batch_size: int,
    steps: int,
    device,
    memory_format: str,
    image_size: int = 224,
):
    batches = []
    for _ in range(steps):
        x = torch.randn(
            batch_size, 3, image_size, image_size, device=device, dtype=torch.float32
        )
        if memory_format == "channels_last":
            x = x.contiguous(memory_format=torch.channels_last)
        y = torch.randint(0, 1000, (batch_size,), device=device)
        batches.append((x, y))
    return batches


def time_train(
    model,
    optimizer,
    batches,
    device,
    amp_dtype: str,
    scaler,
    warmup: int = 3,
):
    def one_step(data, target):
        optimizer.zero_grad(set_to_none=True)
        with autocast_ctx(device, amp_dtype):
            out = model(data)
            if amp_dtype != "none":
                loss = torch.nn.functional.cross_entropy(out.float(), target)
            else:
                loss = torch.nn.functional.cross_entropy(out, target)
        if scaler is not None:
            scaler.scale(loss).backward()
            scaler.step(optimizer)
            scaler.update()
        else:
            loss.backward()
            optimizer.step()
        return loss

    for data, target in batches[:warmup]:
        one_step(data, target)
    torch.cuda.synchronize()
    torch.cuda.reset_peak_memory_stats()

    n = len(batches) - warmup
    start = torch.cuda.Event(enable_timing=True)
    end = torch.cuda.Event(enable_timing=True)
    torch.cuda.synchronize()
    start.record()
    for data, target in batches[warmup:]:
        one_step(data, target)
    end.record()
    torch.cuda.synchronize()
    elapsed = start.elapsed_time(end) / 1000.0
    peak_mb = torch.cuda.max_memory_allocated() / 1024.0 / 1024.0
    return elapsed / max(n, 1), peak_mb


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", default="resnet50")
    parser.add_argument("--mode", choices=["eager", "compile"], default="eager")
    parser.add_argument("--device", default="cuda")
    parser.add_argument(
        "--memory-format", choices=["contiguous", "channels_last"], default="contiguous"
    )
    parser.add_argument("--amp-dtype", choices=["none", "bf16", "fp16"], default="none")
    parser.add_argument("--batch-size", type=int, default=256)
    parser.add_argument("--image-size", type=int, default=224)
    parser.add_argument("--steps", type=int, default=8)
    parser.add_argument("--warmup", type=int, default=3)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--no-cudnn-benchmark", action="store_true")
    parser.add_argument("--json-out", default="")
    args = parser.parse_args()

    device = torch.device(args.device)
    if device.type != "cuda" or not torch.cuda.is_available():
        print("ERROR: CUDA not available")
        return 1
    if not args.no_cudnn_benchmark:
        torch.backends.cudnn.benchmark = True
    torch.manual_seed(args.seed)
    torch.cuda.manual_seed_all(args.seed)

    model = build_model(args.model).to(device)
    if args.memory_format == "channels_last":
        model = model.to(memory_format=torch.channels_last)

    if args.mode == "compile":
        model = torch.compile(model, backend="inductor")

    optimizer = torch.optim.SGD(model.parameters(), lr=0.01, momentum=0.9)
    scaler = (
        torch.amp.GradScaler("cuda")
        if device.type == "cuda" and args.amp_dtype == "fp16"
        else None
    )

    total_steps = args.steps + args.warmup
    if args.model.startswith("vit") and args.image_size != 224:
        print("ERROR: torchvision ViT models require --image-size 224")
        return 1
    batches = make_batches(
        args.batch_size,
        total_steps,
        device,
        args.memory_format,
        image_size=args.image_size,
    )
    torch.cuda.synchronize()

    compile_time = 0.0
    if args.mode == "compile":
        # trigger compilation separately; do not count in steady-state timing
        probe = batches[:1]
        torch.cuda.synchronize()
        t0 = time.perf_counter()
        opt_probe = torch.optim.SGD(model.parameters(), lr=0.0)
        with torch.enable_grad():
            with autocast_ctx(device, args.amp_dtype):
                out = model(probe[0][0])
            out.float().sum().backward()
            model.zero_grad(set_to_none=True)
        torch.cuda.synchronize()
        compile_time = time.perf_counter() - t0
        del opt_probe

    step_time, peak_mb = time_train(
        model,
        optimizer,
        batches,
        device,
        args.amp_dtype,
        scaler,
        warmup=args.warmup,
    )

    result = {
        "model": args.model,
        "mode": args.mode,
        "device": torch.cuda.get_device_name(0),
        "torch": torch.__version__,
        "torch_cuda": torch.version.cuda,
        "memory_format": args.memory_format,
        "amp_dtype": args.amp_dtype,
        "grad_scaler": scaler is not None,
        "batch_size": args.batch_size,
        "image_size": args.image_size,
        "steps": args.steps,
        "warmup": args.warmup,
        "cudnn_benchmark": bool(torch.backends.cudnn.benchmark),
        "cudnn_allow_tf32": bool(torch.backends.cudnn.allow_tf32),
        "matmul_allow_tf32": bool(torch.backends.cuda.matmul.allow_tf32),
        "step_time_sec": step_time,
        "samples_per_sec": args.batch_size / step_time,
        "peak_gpu_memory_mb": peak_mb,
        "peak_gpu_memory_gb": peak_mb / 1024.0,
        "compile_warmup_sec": compile_time,
    }
    print(json.dumps(result, ensure_ascii=False))
    if args.json_out:
        pathlib.Path(args.json_out).write_text(
            json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
