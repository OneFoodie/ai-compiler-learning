#!/usr/bin/env python3
"""Train the cloned MNIST CNN briefly, then compare inference optimizations."""

from __future__ import annotations

import json
import pathlib
import time
import warnings

import torch
import torch.nn as nn
import torch.nn.functional as F
from torch.utils.data import DataLoader
from torchvision import datasets

from bench_mnist import (
    DATA_DIR,
    load_batches,
    load_net_class,
    make_transform,
    train_steps,
)

warnings.filterwarnings("ignore", category=DeprecationWarning)
warnings.filterwarnings("ignore", category=UserWarning)


def evaluate_latency(model: torch.nn.Module, channels_last: bool = False):
    transform = make_transform()
    dataset = datasets.MNIST(
        str(DATA_DIR), train=False, download=False, transform=transform
    )
    loader = DataLoader(dataset, batch_size=1000, shuffle=False, num_workers=0)
    model.eval()
    correct = 0
    total_loss = 0.0
    t0 = time.perf_counter()
    with torch.no_grad():
        for data, target in loader:
            if channels_last:
                data = data.contiguous(memory_format=torch.channels_last)
            output = model(data)
            total_loss += F.nll_loss(output, target, reduction="sum").item()
            correct += output.argmax(dim=1).eq(target).sum().item()
    elapsed = time.perf_counter() - t0
    return {
        "latency_sec": elapsed,
        "samples_per_sec": len(dataset) / elapsed,
        "accuracy_pct": 100.0 * correct / len(dataset),
        "loss": total_loss / len(dataset),
    }


def main() -> int:
    torch.manual_seed(1)
    transform = make_transform()
    batches = load_batches(200, 64, transform)

    Net = load_net_class()
    model = Net()
    optimizer = torch.optim.Adadelta(model.parameters(), lr=1.0)
    train_steps(model, batches[:3], optimizer)
    train_elapsed, _ = train_steps(model, batches, optimizer)
    print(f"trained 200 batches in {train_elapsed:.3f}s")

    results = {}
    results["eager_fp32"] = evaluate_latency(model)

    model_cl = Net()
    model_cl.load_state_dict(model.state_dict())
    model_cl = model_cl.to(memory_format=torch.channels_last)
    results["channels_last_fp32"] = evaluate_latency(model_cl, channels_last=True)

    try:
        import torch.ao.quantization as aq

        base = Net()
        base.load_state_dict(model.state_dict())
        qmodel = aq.quantize_dynamic(base, {nn.Linear}, dtype=torch.qint8)
        results["dynamic_int8_linear"] = evaluate_latency(qmodel)
    except Exception as exc:  # pragma: no cover - diagnostics only
        results["dynamic_int8_linear_error"] = str(exc)

    try:
        import copy

        from torch.ao.quantization import get_default_qconfig
        from torch.ao.quantization.quantize_fx import convert_fx, prepare_fx

        qconfig = get_default_qconfig("fbgemm")
        base_static = copy.deepcopy(model).eval()
        example = (torch.randn(1, 1, 28, 28),)
        prepared = prepare_fx(base_static, {"": qconfig}, example)
        prepared.eval()
        with torch.no_grad():
            for data, _ in batches[:20]:
                prepared(data)
        static_qmodel = convert_fx(prepared)
        results["fx_static_int8_conv_linear"] = evaluate_latency(static_qmodel)
    except Exception as exc:  # pragma: no cover - diagnostics only
        results["fx_static_int8_error"] = str(exc)

    print(json.dumps(results, ensure_ascii=False, indent=2))
    out = pathlib.Path("result_inference.json")
    out.write_text(json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
