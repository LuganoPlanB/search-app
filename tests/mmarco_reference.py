# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Regenerate mMARCO reference logits from the pinned offline graphs."""

import argparse
from pathlib import Path

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer, __version__ as tokenizer_version

from e5_reference import ORT_VERSION, checked_file


TOKENIZER = "62c24cdc13d4c9952d63718d6c9fa4c287974249e16b7ade6d5a85e7bbb75626"
GRAPHS = {
    "int8": ("model_qint8_arm64.onnx", "1825907d6c1a9001ff78124780bbde20a614a8c3df3b63409cf3c72c6fe5c8b4"),
    "fp32": ("model.onnx", "3e9a03ed1e966f7c5288dd4230e3d6a9bf5e3a170a06f1f4241c5bca12c6487c"),
}


def load_cases():
    source = Path(__file__).parent / "fixtures" / "mmarco-pairs.tsv"
    cases = {}
    for line in source.read_text(encoding="utf-8").splitlines():
        language, label, text = line.split("\t", 2)
        if label == "q":
            cases[language] = text, []
        else:
            cases[language][1].append((int(label), text))
    return cases


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--model", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--cpu-profile", choices=("native", "no-avx"), default="native",
                        help="Label the CPU profile supplied by the reproduction environment.")
    args = parser.parse_args()
    if (np.__version__, ort.__version__, tokenizer_version) != ("2.2.6", ORT_VERSION, "0.21.4"):
        raise ValueError("Use the pinned reference versions")
    ort.disable_telemetry_events()
    tokenizer = Tokenizer.from_file(str(checked_file(args.model / "tokenizer.json", TOKENIZER)))
    options = ort.SessionOptions()
    options.intra_op_num_threads = 2
    options.inter_op_num_threads = 1
    options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_EXTENDED
    cases = load_cases()
    args.output.mkdir(parents=True)

    graphs = {}
    for variant, (name, digest) in GRAPHS.items():
        session = ort.InferenceSession(str(checked_file(args.model / "onnx" / name, digest)), options,
                                       providers=["CPUExecutionProvider"])
        rows = []
        for language, (query, passages) in cases.items():
            pairs = [tokenizer.encode(query, text).ids for _, text in passages]
            # The fixed reference pairs fit the SDK's window without truncation.
            assert len(tokenizer.encode(query, add_special_tokens=False).ids) <= 128
            width = max(map(len, pairs))
            assert width <= 512
            ids = np.asarray([pair + [1] * (width - len(pair)) for pair in pairs], dtype=np.int64)
            mask = np.asarray([[1] * len(pair) + [0] * (width - len(pair)) for pair in pairs], dtype=np.int64)
            (logits,) = session.run(["logits"], {"input_ids": ids, "attention_mask": mask})
            rows.append(logits.ravel())
            print(variant, language, "rank", np.argsort(-logits.ravel(), kind="stable").tolist())
        graphs[variant] = np.asarray(rows)
        suffix = "-no-avx" if args.cpu_profile == "no-avx" else ""
        name = f"mmarco-int8-ort-{ORT_VERSION}{suffix}.txt" if variant == "int8" else "mmarco-fp32.txt"
        np.savetxt(args.output / name, graphs[variant], fmt="%.9g")
    print("maximum INT8-versus-FP32 logit difference", np.max(np.abs(graphs["int8"] - graphs["fp32"])))


if __name__ == "__main__":
    main()
