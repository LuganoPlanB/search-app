# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise placement decisions using an exported graph and injected device reports."""

import argparse
from copy import deepcopy
import json
from pathlib import Path
import unittest

from qwen_placement import assess_placement


class Placement(unittest.TestCase):
    def setUp(self):
        self.manifest = json.loads(self.manifest_path.read_text(encoding="utf-8"))
        [self.artifact] = [item for item in self.manifest["artifacts"] if item["tokens"] == self.width]
        self.target = {"architecture": "x64", "device_kind": "NPU", "vendor_id": 0x8086, "device_id": 100,
                       "driver_version": "1.0", "runtime_version": "1.32.0",
                       "provider": "InjectedNPU", "provider_sha256": "f" * 64}
        self.report = {"graph_sha256": self.artifact["sha256"],
                       "weights_sha256": self.manifest["weights"]["sha256"], "target": deepcopy(self.target),
                       "status": "executed",
                       "executed_nodes": dict.fromkeys(self.artifact["compute_nodes"], self.target["provider"])}

    def assess(self):
        return assess_placement(self.manifest, self.width, self.target, self.report)

    def test_compute_on_target(self):
        result = self.assess()
        self.assertEqual(result["decision"], "placement_criterion_met")
        self.assertEqual(result["selected_nodes"], result["required_nodes"])
        self.assertGreater(result["required_nodes"], 0)

    def test_driver_changed(self):
        self.report["target"]["driver_version"] = "2.0"
        self.assertEqual(self.assess()["reason"], "target_changed")

    def test_cpu_target_rejected(self):
        self.target["provider"] = "CPUExecutionProvider"
        self.report["target"]["provider"] = "CPUExecutionProvider"
        self.assertEqual(self.assess()["reason"], "target_changed")

    def test_graph_changed(self):
        self.report["graph_sha256"] = "0" * 64
        self.assertEqual(self.assess()["reason"], "candidate_changed")

    def test_weights_changed(self):
        self.report["weights_sha256"] = "0" * 64
        self.assertEqual(self.assess()["reason"], "candidate_changed")

    def test_failed_compilation(self):
        self.report["status"] = "compile_failed"
        self.report["executed_nodes"] = {}
        self.assertEqual(self.assess()["reason"], "compilation_failed")
        self.assertEqual(self.assess()["model_fallback"], self.manifest["fallback"])

    def test_partial_offload(self):
        self.report["executed_nodes"][self.artifact["compute_nodes"][0]] = "CPUExecutionProvider"
        result = self.assess()
        self.assertEqual(result["decision"], "cpu_fallback")
        self.assertEqual(result["reason"], "partial_offload")
        self.assertEqual(result["selected_nodes"] + 1, result["required_nodes"])

    def test_missing_execution_event(self):
        self.report["executed_nodes"].pop(self.artifact["compute_nodes"][0])
        self.assertEqual(self.assess()["reason"], "placement_unobserved")

    def test_fused_operator(self):
        self.artifact["operators"]["com.microsoft:GroupQueryAttention"] = 1
        self.assertEqual(self.assess()["reason"], "unsupported_fused_operator")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--tokens", type=int, choices=(128, 256, 512), required=True)
    args = parser.parse_args()
    Placement.manifest_path = args.manifest
    Placement.width = args.tokens
    unittest.main(argv=[__file__, "--verbose"])
