# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Regenerate the CPU golden fixtures from local pinned weights only."""

import argparse
import hashlib
from pathlib import Path

import numpy as np
import onnxruntime as ort


ORT_VERSION = "1.32.0"
TOKENIZER = "cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865"
PINS = {
    "fp32": ("model.onnx", "ca456c06b3a9505ddfd9131408916dd79290368331e7d76bb621f1cba6bc8665"),
    "int8": ("model_quantized.onnx", "f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193"),
}


def checked_file(path, digest):
    with path.open("rb") as file:
        if hashlib.file_digest(file, "sha256").hexdigest() != digest:
            raise ValueError(f"Reference file failed its digest check: {path.name}")
    return path


def cases(path):
    result = []
    for line in path.read_text(encoding="utf-8").splitlines():
        role, _, case = line.partition("\t")
        label, _, content = case.partition("\t")
        result.append((role, label, content))
    return result


def token_ids(tokenizer, role, label, content):
    if label == "long":
        content = " ".join([content] * 700)
    prefix = {"q": "query: ", "p": "passage: "}[role]
    pieces = tokenizer.encode(prefix + content)
    return [0, *[3 if piece == 0 else piece + 1 for piece in pieces[:510]], 2]


def embeddings(session, inputs):
    width = max(map(len, inputs))
    ids = np.asarray([row + [1] * (width - len(row)) for row in inputs], dtype=np.int64)
    mask = np.asarray([[1] * len(row) + [0] * (width - len(row)) for row in inputs], dtype=np.int64)
    (hidden,) = session.run(["last_hidden_state"], {
        "input_ids": ids, "attention_mask": mask, "token_type_ids": np.zeros_like(ids),
    })
    pooled = (hidden.astype(np.float64) * mask[..., None]).sum(axis=1) / mask.sum(axis=1, keepdims=True)
    return pooled / np.linalg.norm(pooled, axis=1, keepdims=True)


def main():
    import sentencepiece as spm

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--fp32", type=Path, required=True)
    parser.add_argument("--int8", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if (np.__version__, ort.__version__, spm.__version__) != ("2.2.6", ORT_VERSION, "0.2.1"):
        raise ValueError("Use the pinned reference versions")
    ort.disable_telemetry_events()
    args.output.mkdir(parents=True)
    fixture_dir = Path(__file__).parent / "fixtures"
    fixture_text = cases(fixture_dir / "e5-text.tsv")
    retrieval = cases(fixture_dir / "e5-retrieval.tsv")
    tokenizer = spm.SentencePieceProcessor(
        model_file=str(checked_file(args.fp32 / "sentencepiece.bpe.model", TOKENIZER)))
    checked_file(args.int8 / "sentencepiece.bpe.model", TOKENIZER)
    tokens = [token_ids(tokenizer, *row) for row in fixture_text]
    (args.output / "e5-tokens.txt").write_text(
        "\n".join(" ".join(map(str, row)) for row in tokens) + "\n", encoding="ascii")

    retrieval_results = {}
    for variant, root in (("fp32", args.fp32), ("int8", args.int8)):
        graph, digest = PINS[variant]
        options = ort.SessionOptions()
        options.intra_op_num_threads = 2
        options.inter_op_num_threads = 1
        options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_EXTENDED
        session = ort.InferenceSession(str(checked_file(root / "onnx" / graph, digest)), options,
                                       providers=["CPUExecutionProvider"])
        name = f"e5-int8-ort-{ORT_VERSION}.txt" if variant == "int8" else "e5-fp32.txt"
        np.savetxt(args.output / name, embeddings(session, tokens), fmt="%.9g")

        passages = [row for row in retrieval if row[0] == "p"]
        queries = [row for row in retrieval if row[0] == "q"]
        documents = embeddings(session, [token_ids(tokenizer, *row) for row in passages])
        question_vectors = embeddings(session, [token_ids(tokenizer, *row) for row in queries])
        scores = question_vectors @ documents.T
        retrieval_results[variant] = scores
        predicted = [passages[i][1] for i in np.argmax(scores, axis=1)]
        correct = sum(row[1] == hit for row, hit in zip(queries, predicted))
        print(f"{variant} recall@1 {correct}/{len(queries)}")
    reference = retrieval_results["fp32"]
    np.savetxt(args.output / "e5-retrieval-fp32.txt", reference, fmt="%.9g")
    delta = np.max(np.abs(reference - retrieval_results["int8"]))
    print(f"INT8 maximum retrieval score difference {delta:.9g}")


if __name__ == "__main__":
    main()
