# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Score direct OpenVINO retrieval and compare same-profile CPU/device outputs."""

import argparse
from array import array
import json
import math
from pathlib import Path
import sys


def load_output(path, result, fixture):
    count = fixture["judged_count"] + fixture["load_count"]
    width = result["floats_per_fixture"]
    if (result["status"] != "ok" or result["device_verified"] is not True
            or result["output_format"] != "float32-le" or result["fixture_count"] != count
            or result["sequence"] != fixture["sequence"] or not 1 <= width <= 8192
            or result["output_bytes"] != count * width * 4 or path.stat().st_size != result["output_bytes"]):
        raise ValueError("Binary output does not match probe metadata and fixture manifest")
    data = array("f")
    with path.open("rb") as stream:
        data.fromfile(stream, count * width)
    if sys.byteorder != "little":
        data.byteswap()
    if not all(map(math.isfinite, data)):
        raise ValueError("Output contains non-finite values")
    return [data[offset:offset + width] for offset in range(0, len(data), width)]


def inner(first, second):
    return sum(a * b for a, b in zip(first, second, strict=True))


def normalize(row):
    norm = math.sqrt(inner(row, row))
    if not norm:
        raise ValueError("Zero embedding norm")
    return [value / norm for value in row]


def metrics(grade, scores):
    order = sorted(range(len(scores)), key=scores.__getitem__, reverse=True)
    observed = [grade[index] for index in order]

    def dcg(values):
        return sum((2 ** value - 1) / math.log2(rank + 2) for rank, value in enumerate(values[:10]))

    return (float(observed[0] == 3), sum(value > 0 for value in observed[:20]) / sum(value > 0 for value in grade),
            dcg(observed) / dcg(sorted(grade, reverse=True)),
            next((1 / rank for rank, value in enumerate(observed, 1) if value == 3), 0.0))


def score(data, fixture):
    embed = fixture["kind"] == "embedding"
    if not embed and len(data[0]) != 1:
        raise ValueError("Expected one raw reranking logit per pair")
    cursor = 0
    results = {}
    for group in fixture["sets"]:
        docs, judgments = group["documents"], group["judgments"]
        if embed:
            references = [normalize(row) for row in data[cursor:cursor + len(docs)]]
            cursor += len(docs)
        grades = []
        for _, _, answers in judgments:
            named = {name: int(grade) for name, grade in (pair.split(":") for pair in answers.split(","))}
            grade = [named.get(name, 0) for name, _ in docs]
            if not set(named) <= {name for name, _ in docs}:
                raise ValueError("Judgment references an unknown document")
            if embed:
                vector = normalize(data[cursor])
                scores = [inner(vector, reference) for reference in references]
                cursor += 1
            else:
                scores = [row[0] for row in data[cursor:cursor + len(docs)]]
                cursor += len(docs)
            grades.append(metrics(grade, scores))
        results[f"v{group['version']}"] = {
            label: dict(zip(("top1", "recall20", "ndcg10", "mrr"),
                            (sum(values) / len(subset) for values in zip(*subset, strict=True)), strict=True))
            for label, subset in (("all", grades), ("multilingual", grades[:8]))
        }
    if cursor != fixture["judged_count"]:
        raise ValueError("Judged output count differs")
    return {"sets": results, "unique_load_outputs": len({tuple(row) for row in data[cursor:]})}


def compare(cpu, device, embed):
    if len(cpu) != len(device) or len(cpu[0]) != len(device[0]):
        raise ValueError("CPU and device outputs have different shapes")
    def difference(reference_rows, actual_rows):
        maximum, outside = 0.0, 0
        for reference, actual in zip(reference_rows, actual_rows, strict=True):
            for expected, observed in zip(reference, actual, strict=True):
                delta = abs(expected - observed)
                maximum = max(maximum, delta)
                outside += delta > 0.001 + 0.001 * abs(expected)
        return {"max_abs_difference": maximum, "outside_tolerance": outside}

    result = {"raw": difference(cpu, device)}
    if embed:
        reference, normalized = [normalize(row) for row in cpu], [normalize(row) for row in device]
        result["normalized"] = difference(reference, normalized)
        result["minimum_cosine"] = min(inner(x, y) for x, y in zip(reference, normalized, strict=True))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture_manifest", type=Path)
    parser.add_argument("probe_report", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--cpu-report", type=Path)
    parser.add_argument("--cpu-output", type=Path)
    args = parser.parse_args()
    if bool(args.cpu_report) != bool(args.cpu_output):
        parser.error("Supply both CPU reference paths.")
    fixture = json.loads(args.fixture_manifest.read_text(encoding="utf-8"))
    report = json.loads(args.probe_report.read_text(encoding="utf-8"))
    data = load_output(args.output, report, fixture)
    result = score(data, fixture)
    if args.cpu_output:
        reference_report = json.loads(args.cpu_report.read_text(encoding="utf-8"))
        if reference_report["execution_devices"] != "CPU":
            raise ValueError("CPU control must report explicit CPU execution")
        cpu = load_output(args.cpu_output, reference_report, fixture)
        result["cpu_parity"] = compare(cpu, data, fixture["kind"] == "embedding")
    print(json.dumps(result, sort_keys=True, allow_nan=False))


if __name__ == "__main__":
    main()
