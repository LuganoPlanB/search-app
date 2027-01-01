# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Check a normalized Windows accelerator partition report against a Qwen graph."""

import argparse
import hashlib
import json
from pathlib import Path


IDENTITY_FIELDS = ("architecture", "device_kind", "vendor_id", "device_id", "driver_version", "runtime_version",
                   "provider", "provider_sha256")


def unsupported_fusions(operators):
    """Contrib and fused attention operators require separate qualification."""
    standard_domains = {"ai.onnx", ""}
    attention = {"Attention", "MultiHeadAttention", "GroupQueryAttention", "MatMulNBits"}
    return {name: count for name, count in operators.items()
            if name.split(":", 1)[0] not in standard_domains or name.split(":", 1)[-1] in attention}


def assess_placement(manifest, width, target, report):
    [artifact] = [item for item in manifest["artifacts"] if item["tokens"] == width]
    required = set(artifact["compute_nodes"])
    result = {"decision": "cpu_fallback", "model_fallback": manifest["fallback"],
              "selected_nodes": 0, "required_nodes": len(required)}
    for label, digest in (("graph_sha256", artifact["sha256"]), ("weights_sha256", manifest["weights"]["sha256"])):
        if report.get(label) != digest:
            return {**result, "reason": "candidate_changed"}
    hardware = report.get("target", {})
    if (target.get("device_kind") not in ("NPU", "GPU") or target.get("provider") == "CPUExecutionProvider"
            or not all(target.get(key) and target[key] == hardware.get(key) for key in IDENTITY_FIELDS)):
        return {**result, "reason": "target_changed"}
    if unsupported_fusions(artifact["operators"]):
        return {**result, "reason": "unsupported_fused_operator"}
    if report.get("status") == "compile_failed":
        return {**result, "reason": "compilation_failed"}
    assignments = report.get("executed_nodes", {})
    if report.get("status") != "executed" or not required or not required.issubset(assignments):
        return {**result, "reason": "placement_unobserved"}
    selected = sum(assignments[node] == target["provider"] for node in required)
    if selected != len(required):
        return {**result, "reason": "partial_offload", "selected_nodes": selected}
    return {"decision": "placement_criterion_met", "reason": "compute_on_target",
            "model_fallback": manifest["fallback"], "selected_nodes": selected, "required_nodes": len(required)}


def verify_artifact_files(directory, manifest, width):
    [artifact] = [item for item in manifest["artifacts"] if item["tokens"] == width]
    for spec in (artifact, manifest["weights"]):
        name = spec["file"]
        if Path(name).name != name or name in ("", ".", ".."):
            raise ValueError(f"Expected a local candidate file name: {name!r}")
        file = directory / name
        if file.stat().st_size != spec["bytes"]:
            raise ValueError(f"Candidate size changed: {file}")
        with file.open("rb") as stream:
            if hashlib.file_digest(stream, "sha256").hexdigest() != spec["sha256"]:
                raise ValueError(f"Candidate digest changed: {file}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, required=True)
    parser.add_argument("--tokens", type=int, choices=(128, 256, 512), required=True)
    parser.add_argument("--target", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True)
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text(encoding="utf-8"))
    verify_artifact_files(args.manifest.parent, manifest, args.tokens)
    result = assess_placement(manifest, args.tokens,
                              json.loads(args.target.read_text(encoding="utf-8")),
                              json.loads(args.report.read_text(encoding="utf-8")))
    print(json.dumps(result, sort_keys=True))
    raise SystemExit(0 if result["decision"] == "placement_criterion_met" else 1)
