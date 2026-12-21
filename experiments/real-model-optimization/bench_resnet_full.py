#!/usr/bin/env python3
"""Full-epoch ResNet50 training benchmark on upscaled MNIST (GPU, near-max memory).

Preprocesses MNIST to 3-channel 224x224 once (on GPU, stored as uint8 on CPU),
then trains ResNet50 for full epochs. Compares unoptimized eager FP32 against
optimized torch.compile + BF16 + channels_last under identical conditions.
"""

from __future__ import annotations

import argparse
import copy
import json
import pathlib
import time
from contextlib import nullcontext

import numpy as np
import torch
import torch.nn.functional as F
from torchvision import models


def read_idx_images(path: pathlib.Path) -> np.ndarray:
    with open(path, "rb") as f:
        data = f.read()
    magic = int.from_bytes(data[:4], "big")
    if magic != 2051:
        raise ValueError(f"bad image magic {magic} in {path}")
    n = int.from_bytes(data[4:8], "big")
    h = int.from_bytes(data[8:12], "big")
    w = int.from_bytes(data[12:16], "big")
    arr = np.frombuffer(data, dtype=np.uint8, offset=16)
    return arr.reshape(n, h, w).copy()


def read_idx_labels(path: pathlib.Path) -> np.ndarray:
    with open(path, "rb") as f:
        data = f.read()
    magic = int.from_bytes(data[:4], "big")
    if magic != 2049:
        raise ValueError(f"bad label magic {magic} in {path}")
    n = int.from_bytes(data[4:8], "big")
    arr = np.frombuffer(data, dtype=np.uint8, offset=8)
    return arr[:n].astype(np.int64).copy()


def upscale_to_cpu_u8(imgs_np: np.ndarray, image_size: int, device) -> torch.Tensor:
    n = imgs_np.shape[0]
    out = torch.empty((n, image_size, image_size), dtype=torch.uint8)
    chunk = 2048
    for start in range(0, n, chunk):
        end = min(start + chunk, n)
        x = (
            torch.from_numpy(imgs_np[start:end])
            .to(device, non_blocking=True)
            .float()
            .div_(255.0)
            .unsqueeze(1)
        )
        y = F.interpolate(
            x, size=(image_size, image_size), mode="bilinear", align_corners=False
        )
        y = y.clamp_(0.0, 1.0).mul_(255.0).round_().to(torch.uint8).squeeze(1)
        out[start:end] = y.cpu()
    return out


def prepare_mnist(raw_dir: pathlib.Path, image_size: int, device):
    train_np = read_idx_images(raw_dir / "train-images-idx3-ubyte")
    train_y = torch.from_numpy(read_idx_labels(raw_dir / "train-labels-idx1-ubyte"))
    test_np = read_idx_images(raw_dir / "t10k-images-idx3-ubyte")
    test_y = torch.from_numpy(read_idx_labels(raw_dir / "t10k-labels-idx1-ubyte"))
    torch.cuda.synchronize()
    t0 = time.perf_counter()
    train_u8 = upscale_to_cpu_u8(train_np, image_size, device)
    test_u8 = upscale_to_cpu_u8(test_np, image_size, device)
    torch.cuda.synchronize()
    preprocess_sec = time.perf_counter() - t0
    return train_u8, train_y, test_u8, test_y, preprocess_sec


def make_input(u8_batch: torch.Tensor, device, memory_format: str):
    x = (
        u8_batch.to(device, non_blocking=True)
        .float()
        .div_(255.0)
        .sub_(0.1307)
        .div_(0.3081)
        .unsqueeze(1)
        .expand(-1, 3, -1, -1)
    )
    if memory_format == "channels_last":
        x = x.contiguous(memory_format=torch.channels_last)
    else:
        x = x.contiguous()
    return x


def autocast_ctx(device, amp_dtype: str):
    if amp_dtype == "bf16":
        return torch.autocast(device_type=device.type, dtype=torch.bfloat16)
    if amp_dtype == "fp16":
        return torch.autocast(device_type=device.type, dtype=torch.float16)
    return nullcontext()


@torch.no_grad()
def evaluate(model, test_u8, test_y, batch_size, device, memory_format, amp_dtype):
    model.eval()
    correct = 0
    loss_sum = 0.0
    total = 0
    n = test_u8.shape[0]
    torch.cuda.synchronize()
    start = torch.cuda.Event(enable_timing=True)
    end = torch.cuda.Event(enable_timing=True)
    start.record()
    for s in range(0, n, batch_size):
        e = min(s + batch_size, n)
        idx = torch.arange(s, e)
        x = make_input(test_u8[idx], device, memory_format)
        y = test_y[idx].to(device, non_blocking=True)
        with autocast_ctx(device, amp_dtype):
            out = model(x)
        loss_sum += F.cross_entropy(out.float(), y, reduction="sum").item()
        correct += out.argmax(dim=1).eq(y).sum().item()
        total += (e - s)
    end.record()
    torch.cuda.synchronize()
    elapsed = start.elapsed_time(end) / 1000.0
    model.train()
    return 100.0 * correct / total, loss_sum / total, elapsed


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--data-dir", default="/root/work/pytorch-examples/data/MNIST/raw")
    parser.add_argument("--mode", choices=["eager", "compile"], default="eager")
    parser.add_argument(
        "--memory-format", choices=["contiguous", "channels_last"], default="contiguous"
    )
    parser.add_argument("--amp-dtype", choices=["none", "bf16", "fp16"], default="none")
    parser.add_argument("--batch-size", type=int, default=512)
    parser.add_argument("--image-size", type=int, default=224)
    parser.add_argument("--epochs", type=int, default=14)
    parser.add_argument("--lr", type=float, default=1e-3)
    parser.add_argument("--weight-decay", type=float, default=1e-4)
    parser.add_argument("--seed", type=int, default=1)
    parser.add_argument("--max-steps", type=int, default=0, help="0 means full epochs")
    parser.add_argument("--eval-every", type=int, default=1)
    parser.add_argument("--no-cudnn-benchmark", action="store_true")
    parser.add_argument("--json-out", default="")
    args = parser.parse_args()

    device = torch.device("cuda")
    if not torch.cuda.is_available():
        print("ERROR: CUDA not available")
        return 1
    if not args.no_cudnn_benchmark:
        torch.backends.cudnn.benchmark = True

    raw_dir = pathlib.Path(args.data_dir)
    train_u8, train_y, test_u8, test_y, preprocess_sec = prepare_mnist(
        raw_dir, args.image_size, device
    )

    torch.manual_seed(args.seed)
    torch.cuda.manual_seed_all(args.seed)
    model = models.resnet50(weights=None).to(device)
    if args.memory_format == "channels_last":
        model = model.to(memory_format=torch.channels_last)

    optimizer = torch.optim.AdamW(
        model.parameters(), lr=args.lr, weight_decay=args.weight_decay
    )
    scaler = (
        torch.amp.GradScaler("cuda")
        if args.amp_dtype == "fp16"
        else None
    )

    compile_warmup_sec = 0.0
    if args.mode == "compile":
        snapshot = copy.deepcopy(model.state_dict())
        model = torch.compile(model, backend="inductor")
        dummy_idx = torch.arange(args.batch_size)
        x = make_input(train_u8[dummy_idx], device, args.memory_format)
        y = train_y[dummy_idx].to(device)
        torch.cuda.synchronize()
        t0 = time.perf_counter()
        model.zero_grad(set_to_none=True)
        with autocast_ctx(device, args.amp_dtype):
            out = model(x)
            loss = F.cross_entropy(out.float(), y)
        if scaler is not None:
            scaler.scale(loss).backward()
        else:
            loss.backward()
        torch.cuda.synchronize()
        compile_warmup_sec = time.perf_counter() - t0
        # restore identical initial weights / BN stats, and fresh optimizer
        inner = model._orig_mod if hasattr(model, "_orig_mod") else model
        inner.load_state_dict(snapshot)
        inner.zero_grad(set_to_none=True)
        optimizer = torch.optim.AdamW(
            model.parameters(), lr=args.lr, weight_decay=args.weight_decay
        )
        scaler = (
            torch.amp.GradScaler("cuda")
            if args.amp_dtype == "fp16"
            else None
        )
        model.train()

    torch.cuda.synchronize()
    torch.cuda.reset_peak_memory_stats()

    n_train = train_u8.shape[0]
    batch_size = args.batch_size
    num_batches = n_train // batch_size
    le = torch.cuda.Event(enable_timing=True)
    ee = torch.cuda.Event(enable_timing=True)

    epoch_records = []
    total_steps = 0
    start_event = torch.cuda.Event(enable_timing=True)
    end_event = torch.cuda.Event(enable_timing=True)
    torch.cuda.synchronize()
    start_event.record()
    total_eval_sec = 0.0
    stop_early = False
    for epoch in range(args.epochs):
        if stop_early:
            break
        rng = np.random.default_rng(args.seed * 1000 + epoch)
        perm = torch.from_numpy(rng.permutation(n_train))
        loss_sum = torch.zeros((), device=device)
        steps = 0
        torch.cuda.synchronize()
        le.record()
        for b in range(num_batches):
            if args.max_steps and total_steps >= args.max_steps:
                stop_early = True
                break
            idx = perm[b * batch_size : (b + 1) * batch_size]
            x = make_input(train_u8[idx], device, args.memory_format)
            y = train_y[idx].to(device)
            optimizer.zero_grad(set_to_none=True)
            with autocast_ctx(device, args.amp_dtype):
                out = model(x)
                loss = F.cross_entropy(out.float(), y)
            if scaler is not None:
                scaler.scale(loss).backward()
                scaler.step(optimizer)
                scaler.update()
            else:
                loss.backward()
                optimizer.step()
            loss_sum += loss.detach()
            steps += 1
            total_steps += 1
        ee.record()
        torch.cuda.synchronize()
        epoch_train_sec = le.elapsed_time(ee) / 1000.0
        train_loss = (loss_sum / max(steps, 1)).item()
        eval_acc = None
        eval_loss = None
        eval_sec = 0.0
        if ((epoch + 1) % args.eval_every == 0) or stop_early:
            eval_acc, eval_loss, eval_sec = evaluate(
                model,
                test_u8,
                test_y,
                batch_size,
                device,
                args.memory_format,
                args.amp_dtype,
            )
            total_eval_sec += eval_sec
        epoch_records.append(
            {
                "epoch": epoch + 1,
                "steps": steps,
                "train_time_sec": epoch_train_sec,
                "train_loss": train_loss,
                "eval_time_sec": eval_sec,
                "eval_acc_pct": eval_acc,
                "eval_loss": eval_loss,
            }
        )
        print(
            f"epoch {epoch+1}/{args.epochs} steps={steps} train={epoch_train_sec:.2f}s "
            f"loss={train_loss:.4f} acc={eval_acc}",
            flush=True,
        )
        if stop_early:
            break
    end_event.record()
    torch.cuda.synchronize()
    total_training_sec = start_event.elapsed_time(end_event) / 1000.0
    peak_mb = torch.cuda.max_memory_allocated() / 1024.0 / 1024.0

    result = {
        "model": "resnet50",
        "dataset": f"MNIST-upscaled-{args.image_size}x{args.image_size}-3ch",
        "device": torch.cuda.get_device_name(0),
        "torch": torch.__version__,
        "torch_cuda": torch.version.cuda,
        "mode": args.mode,
        "memory_format": args.memory_format,
        "amp_dtype": args.amp_dtype,
        "grad_scaler": scaler is not None,
        "batch_size": batch_size,
        "image_size": args.image_size,
        "epochs": args.epochs,
        "steps_per_epoch": num_batches,
        "total_steps": total_steps,
        "optimizer": "AdamW",
        "lr": args.lr,
        "weight_decay": args.weight_decay,
        "seed": args.seed,
        "cudnn_benchmark": bool(torch.backends.cudnn.benchmark),
        "cudnn_allow_tf32": bool(torch.backends.cudnn.allow_tf32),
        "matmul_allow_tf32": bool(torch.backends.cuda.matmul.allow_tf32),
        "preprocess_sec": preprocess_sec,
        "compile_warmup_sec": compile_warmup_sec,
        "train_time_sec": sum(e["train_time_sec"] for e in epoch_records),
        "eval_time_sec": total_eval_sec,
        "total_time_sec": total_training_sec,
        "end_to_end_with_compile_sec": total_training_sec + compile_warmup_sec,
        "peak_gpu_memory_mb": peak_mb,
        "peak_gpu_memory_gb": peak_mb / 1024.0,
        "final_epoch": epoch_records[-1] if epoch_records else None,
        "epochs_detail": epoch_records,
    }
    print(json.dumps({k: v for k, v in result.items() if k != "epochs_detail"}, ensure_ascii=False))
    if args.json_out:
        pathlib.Path(args.json_out).write_text(
            json.dumps(result, ensure_ascii=False, indent=2), encoding="utf-8"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
