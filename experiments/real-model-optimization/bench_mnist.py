#!/usr/bin/env python3
"""Benchmark the official pytorch/examples MNIST CNN training loop.

Supports CPU and CUDA:
  - eager baseline
  - torch.compile (TorchInductor; uses MSVC on Windows CPU, Triton on CUDA)
  - channels_last memory format
  - BF16 / FP16 autocast (GradScaler for CUDA FP16)
  - CUDA event timing, warmup, peak GPU memory stats
  - TF32 / cuDNN benchmark flags recorded in output

Examples:
  # CPU
  python bench_mnist.py --device cpu --mode eager --batches 200

  # CUDA, FP32 eager baseline
  python bench_mnist.py --device cuda --mode eager --batches 200

  # CUDA, channels_last + torch.compile
  python bench_mnist.py --device cuda --mode compile \
      --memory-format channels_last --batches 200

  # CUDA, BF16 mixed precision
  python bench_mnist.py --device cuda --mode eager --amp-dtype bf16 --batches 200

  # CUDA, FP16 mixed precision with GradScaler
  python bench_mnist.py --device cuda --mode eager --amp-dtype fp16 --batches 200
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import pathlib
import time
from contextlib import nullcontext

import torch
import torch.nn.functional as F
import torch.optim as optim
from torch.utils.data import DataLoader
from torchvision import datasets, transforms


HERE = pathlib.Path(__file__).resolve().parent
CLONED_MNIST = HERE.parent / "pytorch-examples" / "mnist" / "main.py"
DATA_DIR = HERE.parent / "pytorch-examples" / "data"


def load_net_class():
    if not CLONED_MNIST.exists():
        raise FileNotFoundError(f"cloned project not found: {CLONED_MNIST}")
    spec = importlib.util.spec_from_file_location(
        "pytorch_examples_mnist_main", CLONED_MNIST
    )
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module.Net


def make_transform():
    return transforms.Compose(
        [
            transforms.ToTensor(),
            transforms.Normalize((0.1307,), (0.3081,)),
        ]
    )


def load_batches(
    num_batches: int,
    batch_size: int,
    transform,
    num_workers: int = 0,
    pin_memory: bool = False,
):
    dataset = datasets.MNIST(
        str(DATA_DIR), train=True, download=False, transform=transform
    )
    loader_kwargs = dict(batch_size=batch_size, shuffle=True, num_workers=num_workers)
    if num_workers > 0:
        loader_kwargs["persistent_workers"] = True
    if pin_memory:
        loader_kwargs["pin_memory"] = True
    loader = DataLoader(dataset, **loader_kwargs)
    batches = []
    for i, (data, target) in enumerate(loader):
        if i >= num_batches:
            break
        batches.append((data, target))
    if len(batches) < num_batches:
        raise RuntimeError(
            f"only got {len(batches)} batches, requested {num_batches}"
        )
    return batches


def prepare_batches(batches, device, memory_format: str):
    """Move preloaded batches to target device and apply memory format."""
    prepared = []
    for data, target in batches:
        data = data.to(device, non_blocking=(device.type == "cuda"))
        target = target.to(device, non_blocking=(device.type == "cuda"))
        if memory_format == "channels_last":
            data = data.contiguous(memory_format=torch.channels_last)
        prepared.append((data, target))
    if device.type == "cuda":
        torch.cuda.synchronize()
    return prepared


def evaluate(
    model: torch.nn.Module,
    device: torch.device | None = None,
    memory_format: str = "contiguous",
    num_workers: int = 0,
    pin_memory: bool = False,
) -> tuple[float, float, float]:
    if device is None:
        device = next(model.parameters()).device
    transform = make_transform()
    dataset = datasets.MNIST(
        str(DATA_DIR), train=False, download=False, transform=transform
    )
    loader_kwargs = dict(batch_size=1000, shuffle=False, num_workers=num_workers)
    if pin_memory:
        loader_kwargs["pin_memory"] = True
    loader = DataLoader(dataset, **loader_kwargs)
    model.eval()
    correct = 0
    total_loss = 0.0
    if device.type == "cuda":
        torch.cuda.synchronize()
    t0 = time.perf_counter()
    with torch.no_grad():
        for data, target in loader:
            data = data.to(device, non_blocking=(device.type == "cuda"))
            target = target.to(device, non_blocking=(device.type == "cuda"))
            if memory_format == "channels_last":
                data = data.contiguous(memory_format=torch.channels_last)
            output = model(data)
            total_loss += F.nll_loss(output.float(), target, reduction="sum").item()
            correct += output.argmax(dim=1).eq(target).sum().item()
    if device.type == "cuda":
        torch.cuda.synchronize()
    eval_time = time.perf_counter() - t0
    model.train()
    return 100.0 * correct / len(dataset), total_loss / len(dataset), eval_time


def _autocast_context(device: torch.device, amp_dtype: str):
    if amp_dtype == "bf16":
        return torch.autocast(device_type=device.type, dtype=torch.bfloat16)
    if amp_dtype == "fp16":
        return torch.autocast(device_type=device.type, dtype=torch.float16)
    return nullcontext()


def train_steps(
    model,
    batches,
    optimizer,
    progress=None,
    device=None,
    amp_dtype: str = "none",
    scaler=None,
):
    """Run training steps.

    On CUDA, uses CUDA events for timing and synchronizes before/after.
    `device` may be omitted for backward compatibility with CPU scripts.
    """
    if device is None:
        device = next(model.parameters()).device
    use_cuda = device.type == "cuda"
    last_loss = 0.0

    if use_cuda:
        torch.cuda.synchronize()
        start_event = torch.cuda.Event(enable_timing=True)
        end_event = torch.cuda.Event(enable_timing=True)
        first_event = (
            torch.cuda.Event(enable_timing=True) if progress is not None else None
        )
        start_event.record()
    else:
        t0 = time.perf_counter()

    for i, (data, target) in enumerate(batches):
        optimizer.zero_grad()
        with _autocast_context(device, amp_dtype):
            output = model(data)
            if amp_dtype != "none":
                loss = F.nll_loss(output.float(), target)
            else:
                loss = F.nll_loss(output, target)
        if scaler is not None:
            scaler.scale(loss).backward()
            scaler.step(optimizer)
            scaler.update()
        else:
            loss.backward()
            optimizer.step()
        last_loss = loss.item()
        if progress is not None and i == 0:
            if use_cuda:
                first_event.record()
            else:
                progress["first_step_time"] = time.perf_counter() - t0

    if use_cuda:
        end_event.record()
        torch.cuda.synchronize()
        elapsed = start_event.elapsed_time(end_event) / 1000.0
        if progress is not None and first_event is not None:
            progress["first_step_time"] = (
                start_event.elapsed_time(first_event) / 1000.0
            )
    else:
        elapsed = time.perf_counter() - t0
    return elapsed, last_loss


def _tf32_flags():
    flags = {}
    try:
        flags["cudnn_allow_tf32"] = bool(torch.backends.cudnn.allow_tf32)
    except Exception:
        flags["cudnn_allow_tf32"] = None
    try:
        flags["matmul_allow_tf32"] = bool(torch.backends.cuda.matmul.allow_tf32)
    except Exception:
        flags["matmul_allow_tf32"] = None
    return flags


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=["eager", "compile"], default="eager")
    parser.add_argument(
        "--device", choices=["cpu", "cuda", "auto"], default="cpu"
    )
    parser.add_argument(
        "--memory-format",
        choices=["contiguous", "channels_last"],
        default="contiguous",
    )
    parser.add_argument("--batches", type=int, default=200)
    parser.add_argument("--batch-size", type=int, default=64)
    parser.add_argument("--lr", type=float, default=1.0)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--threads", type=int, default=0)
    parser.add_argument(
        "--amp-dtype", choices=["none", "bf16", "fp16"], default="none"
    )
    parser.add_argument(
        "--bf16",
        action="store_true",
        help="Deprecated alias for --amp-dtype bf16",
    )
    parser.add_argument("--inductor-no-layout-opt", action="store_true")
    parser.add_argument("--num-workers", type=int, default=0)
    parser.add_argument("--pin-memory", action="store_true")
    parser.add_argument("--no-cudnn-benchmark", action="store_true")
    parser.add_argument("--json-out", type=str, default="")
    args = parser.parse_args()

    if args.bf16:
        args.amp_dtype = "bf16"

    if args.device == "auto":
        device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    else:
        device = torch.device(args.device)
        if device.type == "cuda" and not torch.cuda.is_available():
            print(
                "ERROR: CUDA requested but torch.cuda.is_available() is False. "
                "Install a CUDA-enabled PyTorch build and check nvidia-smi."
            )
            return 1
    if args.amp_dtype == "fp16" and device.type != "cuda":
        print("ERROR: --amp-dtype fp16 requires CUDA; use bf16 or none on CPU.")
        return 1

    if args.threads > 0:
        torch.set_num_threads(args.threads)
    if device.type == "cuda" and not args.no_cudnn_benchmark:
        torch.backends.cudnn.benchmark = True

    torch.manual_seed(args.seed)
    if device.type == "cuda":
        torch.cuda.manual_seed_all(args.seed)

    transform = make_transform()
    cpu_batches = load_batches(
        args.batches,
        args.batch_size,
        transform,
        num_workers=args.num_workers,
        pin_memory=args.pin_memory or device.type == "cuda",
    )
    batches = prepare_batches(cpu_batches, device, args.memory_format)

    Net = load_net_class()
    model = Net().to(device)
    if args.memory_format == "channels_last":
        model = model.to(memory_format=torch.channels_last)

    if args.mode == "compile":
        if args.inductor_no_layout_opt:
            import torch._inductor.config as inductor_config

            inductor_config.layout_optimization = False
        model = torch.compile(model, backend="inductor")

    optimizer = optim.Adadelta(model.parameters(), lr=args.lr)

    scaler = None
    if device.type == "cuda" and args.amp_dtype == "fp16":
        scaler = torch.amp.GradScaler("cuda")

    compile_time = 0.0
    progress = {}
    if args.mode == "compile":
        # First invocation triggers Dynamo tracing + Inductor codegen.
        if device.type == "cuda":
            torch.cuda.synchronize()
        t0 = time.perf_counter()
        train_steps(
            model,
            batches[:1],
            optimizer,
            device=device,
            amp_dtype=args.amp_dtype,
            scaler=scaler,
        )
        if device.type == "cuda":
            torch.cuda.synchronize()
        compile_time = time.perf_counter() - t0
        warmup_batches = batches[1 : min(4, len(batches))]
        if warmup_batches:
            train_steps(
                model,
                warmup_batches,
                optimizer,
                device=device,
                amp_dtype=args.amp_dtype,
                scaler=scaler,
            )
    else:
        warmup_batches = batches[: min(3, len(batches))]
        train_steps(
            model,
            warmup_batches,
            optimizer,
            device=device,
            amp_dtype=args.amp_dtype,
            scaler=scaler,
        )

    if device.type == "cuda":
        torch.cuda.reset_peak_memory_stats()
    elapsed, last_loss = train_steps(
        model,
        batches,
        optimizer,
        progress,
        device=device,
        amp_dtype=args.amp_dtype,
        scaler=scaler,
    )
    peak_gpu_memory_mb = None
    if device.type == "cuda":
        torch.cuda.synchronize()
        peak_gpu_memory_mb = torch.cuda.max_memory_allocated() / 1024.0 / 1024.0

    accuracy, test_loss, eval_time = evaluate(
        model,
        device=device,
        memory_format=args.memory_format,
        num_workers=0,
        pin_memory=False,
    )
    sec_per_batch = elapsed / args.batches
    samples_per_sec = (args.batches * args.batch_size) / elapsed

    result = {
        "mode": args.mode,
        "device": str(device),
        "device_name": (
            torch.cuda.get_device_name(0) if device.type == "cuda" else "cpu"
        ),
        "torch": torch.__version__,
        "torch_cuda": torch.version.cuda,
        "cuda_available": torch.cuda.is_available(),
        "memory_format": args.memory_format,
        "amp_dtype": args.amp_dtype,
        "bf16_autocast": args.amp_dtype == "bf16",
        "fp16_autocast": args.amp_dtype == "fp16",
        "grad_scaler": scaler is not None,
        "inductor_no_layout_opt": args.inductor_no_layout_opt,
        "threads": torch.get_num_threads(),
        "batches": args.batches,
        "batch_size": args.batch_size,
        "data_mode": "preloaded_device",
        "cudnn_benchmark": bool(torch.backends.cudnn.benchmark),
        **_tf32_flags(),
        "total_time_sec": elapsed,
        "sec_per_batch": sec_per_batch,
        "samples_per_sec": samples_per_sec,
        "first_step_time_sec": progress.get("first_step_time"),
        "compile_warmup_sec": compile_time,
        "peak_gpu_memory_mb": peak_gpu_memory_mb,
        "last_train_loss": last_loss,
        "test_accuracy_pct": accuracy,
        "test_loss": test_loss,
        "eval_time_sec": eval_time,
    }
    print(json.dumps(result, ensure_ascii=False))
    if args.json_out:
        pathlib.Path(args.json_out).write_text(
            json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
