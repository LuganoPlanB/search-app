# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Export and check fixed-shape Qwen candidates using only pinned local files."""

import argparse
from collections import Counter
import gc
import hashlib
import json
import os
from pathlib import Path

from qwen_placement import unsupported_fusions


WIDTHS = (128, 256, 512)
TASK = "Given a web search query, retrieve relevant passages that answer the query"
RANK_PREFIX = (
    "<|im_start|>system\nJudge whether the Document meets the requirements based on the Query "
    'and the Instruct provided. Note that the answer can only be "yes" or "no".<|im_end|>\n'
    "<|im_start|>user\n"
)
RANK_SUFFIX = "<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n"
PINS = {
    "embedding": {
        "name": "Qwen3-Embedding-0.6B", "revision": "97b0c614be4d77ee51c0cef4e5f07c00f9eb65b3",
        "files": {
            "model.safetensors": "0437e45c94563b09e13cb7a64478fc406947a93cb34a7e05870fc8dcd48e23fd",
            "tokenizer.json": "def76fb086971c7867b829c23a26261e38d9d74e02139253b38aeb9df8b4b50a",
            "config.json": "b5bf1f51fc45be473a54718cef92448d90a1be001bf9b9a44b8c7f10a19feaa9",
            "tokenizer_config.json": "253153d0738ceb4c668d2eff957714dd2bea0b56de772a9fdccd96cbf517e6a0",
        },
        "output": "embedding", "dimensions": 1024, "fallback": "multilingual-e5-small",
    },
    "reranking": {
        "name": "Qwen3-Reranker-0.6B", "revision": "e61197ed45024b0ed8a2d74b80b4d909f1255473",
        "files": {
            "model.safetensors": "27cd75a405b9c1b46b59abfd88aaa209e6fed2a1972cde9b70e7659537c5e65b",
            "tokenizer.json": "aeb13307a71acd8fe81861d94ad54ab689df773318809eed3cbe794b4492dae4",
            "config.json": "d479c427a9ca5295218063d4f9aca4f297ab4ac27487cca7af42c84643d51ef0",
            "tokenizer_config.json": "253153d0738ceb4c668d2eff957714dd2bea0b56de772a9fdccd96cbf517e6a0",
        },
        "output": "no_yes_logits", "dimensions": 2, "fallback": "mMARCO mMiniLMv2",
    },
}
VERSIONS = {
    "numpy": "2.2.6", "onnx": "1.18.0", "onnxruntime": "1.22.1", "torch": "2.8.0+cpu",
    "transformers": "4.53.3", "tokenizers": "0.21.4", "safetensors": "0.5.3",
}
ALTERNATIVES = {
    "e5_int8": ("Xenova/onnx/model_quantized.onnx",
                "f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193"),
    "e5_fp32": ("intfloat/onnx/model.onnx",
                "ca456c06b3a9505ddfd9131408916dd79290368331e7d76bb621f1cba6bc8665"),
    "mmarco_int8": ("mmarco-int8/onnx/model_qint8_arm64.onnx",
                    "1825907d6c1a9001ff78124780bbde20a614a8c3df3b63409cf3c72c6fe5c8b4"),
}


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_inputs(path, pin):
    for name, digest in pin["files"].items():
        if sha256(path / name) != digest:
            raise ValueError(f"Unverified model input {path / name}")


def verify_alternatives(onnx, assets, output):
    def describe(value):
        tensor = value.type.tensor_type
        dimensions = [dim.dim_param or dim.dim_value for dim in tensor.shape.dim]
        return value.name, onnx.TensorProto.DataType.Name(tensor.elem_type), dimensions

    alternatives = {}
    for kind, (filename, digest) in ALTERNATIVES.items():
        path = assets / filename
        if sha256(path) != digest:
            raise ValueError(f"Unverified fallback graph {path}")
        model = onnx.load(path, load_external_data=False)
        input_shape = ["batch_size", "sequence_length"]
        expected = [("input_ids", "INT64", input_shape), ("attention_mask", "INT64", input_shape)]
        if kind.startswith("e5_"):
            expected.append(("token_type_ids", "INT64", input_shape))
            expected_output = ("last_hidden_state", "FLOAT", [*input_shape, 384])
            sdk_result = "f32[batch,384] masked mean, L2-normalized"
        else:
            expected_output = ("logits", "FLOAT", ["batch_size", 1])
            sdk_result = "f32[batch,1] descending raw logits"
        actual = [describe(value) for value in model.graph.input]
        outputs = [describe(value) for value in model.graph.output]
        if actual != expected or outputs != [expected_output]:
            raise ValueError(f"Unexpected fallback signature in {filename}: {actual}, {outputs}")
        alternatives[kind] = {"graph": filename, "sha256": digest, "inputs": actual, "outputs": outputs,
                              "sdk_result": sdk_result}
        print(f"{kind}: verified fallback graph and signature", flush=True)
    output.write_text(json.dumps(alternatives, indent=2) + "\n", encoding="utf-8")


def load_tools():
    # Keep Transformers initialization offline even if the caller enables
    # acquisition in their desktop environment.
    os.environ["HF_HUB_OFFLINE"] = "1"
    os.environ["TRANSFORMERS_OFFLINE"] = "1"
    import importlib
    import importlib.metadata

    for package, version in VERSIONS.items():
        if importlib.metadata.version(package) != version:
            raise ValueError(f"Use {package}=={version}.")
    return tuple(importlib.import_module(name) for name in
                 ("numpy", "onnx", "onnxruntime", "torch", "transformers"))


def probe_tokens(tokenizer, kind, width):
    if kind == "embedding":
        yield "query", tokenizer.encode(f"Instruct: {TASK}\nQuery: Where are the left luggage lockers?")
        yield "passage", tokenizer.encode("荷物は中央駅のロッカーに預けられます。")
        yield "window", tokenizer.encode("Mochilas y equipaje en la estación. " * 150)[:width]
    else:
        prefix = tokenizer.encode(RANK_PREFIX, add_special_tokens=False)
        suffix = tokenizer.encode(RANK_SUFFIX, add_special_tokens=False)
        capacity = width - len(prefix) - len(suffix)
        if capacity <= 0:
            raise ValueError("The fixed window cannot preserve the reranking prompt.")
        cases = {
            "relevant": "Die Schließfächer für Gepäck befinden sich im Hauptbahnhof.",
            "irrelevant": "Die durchschnittliche Temperatur von Jupiter beträgt etwa −110 °C.",
            "window": "La estación central tiene consignas para equipaje. " * 150,
        }
        for label, document in cases.items():
            body = tokenizer.encode(f"<Instruct>: {TASK}\n<Query>: Where can I leave my luggage?\n"
                                    f"<Document>: {document}", add_special_tokens=False)
            yield label, prefix + body[:capacity] + suffix


def export_wrapper(torch, model, answer_ids, width):
    class FixedWindow(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.decoder = model.model if answer_ids else model
            if answer_ids:
                # The reference uses the full language-model head. Selecting
                # the two rows before MatMul removes the vocabulary-sized output.
                self.register_buffer("answer_rows", model.lm_head.weight[answer_ids].detach().clone())
            positions = torch.arange(width)
            self.register_buffer("positions", positions[None, :], persistent=False)
            self.register_buffer("causal", positions[None, :] <= positions[:, None], persistent=False)

        def forward(self, input_ids, attention_mask):
            allowed = self.causal[None, None, :, :] & (attention_mask[:, None, None, :] != 0)
            additive_mask = torch.where(allowed, 0.0, torch.finfo(torch.float32).min)
            position_ids = torch.clamp(torch.cumsum(attention_mask, dim=1) - 1, min=0)
            hidden = self.decoder(input_ids=input_ids, attention_mask={"full_attention": additive_mask},
                                  position_ids=position_ids, use_cache=False).last_hidden_state
            last = torch.max(torch.where(attention_mask != 0, self.positions, 0), dim=1).values
            selected = torch.gather(hidden, 1, last[:, None, None].expand(-1, 1, hidden.shape[-1]))[:, 0, :]
            if answer_ids:
                return torch.nn.functional.linear(selected, self.answer_rows)
            return torch.nn.functional.normalize(selected, dim=1)

    return FixedWindow().eval()


def export_graph(torch, onnx, wrapper, pin, width, graph_path, external_tensors):
    inputs = {
        "input_ids": torch.ones((1, width), dtype=torch.int64),
        "attention_mask": torch.ones((1, width), dtype=torch.int64),
    }
    trace_path = graph_path.with_suffix(".trace.onnx")
    with torch.no_grad():
        torch.onnx.export(wrapper, tuple(inputs.values()), trace_path,
                          input_names=list(inputs), output_names=[pin["output"]],
                          opset_version=17, export_params=False, keep_initializers_as_inputs=True,
                          do_constant_folding=False, dynamo=False)
    graph = onnx.load(trace_path, load_external_data=False)
    tensors = wrapper.state_dict()
    parameters = [item.name for item in graph.graph.input if item.name not in inputs]
    if not external_tensors:
        offsets = external_tensors
        weights_path = graph_path.parent / "weights.bin"
        with weights_path.open("wb") as stream:
            for name in sorted(parameters):
                tensor = tensors[name].detach().contiguous().numpy()
                if str(tensor.dtype) != "float32":
                    raise ValueError(f"Unexpected parameter dtype for {name}")
                offsets[name] = (stream.tell(), tensor.nbytes, tensor.shape)
                stream.write(memoryview(tensor).cast("B"))
    if set(parameters) != set(external_tensors):
        raise ValueError("Fixed-shape graphs do not share the same parameters.")
    for name in sorted(parameters):
        offset, length, shape = external_tensors[name]
        tensor = onnx.TensorProto(name=name, data_type=onnx.TensorProto.FLOAT, dims=shape,
                                 data_location=onnx.TensorProto.EXTERNAL)
        for key, value in (("location", "weights.bin"), ("offset", str(offset)), ("length", str(length))):
            tensor.external_data.add(key=key, value=value)
        graph.graph.initializer.append(tensor)
    for value in list(graph.graph.input):
        if value.name not in inputs:
            graph.graph.input.remove(value)
    onnx.save_model(graph, graph_path)
    onnx.checker.check_model(graph_path, full_check=True)
    trace_path.unlink()
    return graph


def describe_graph(onnx, graph, pin, width):
    def signature(values, elem_type, dims):
        for value in values:
            tensor = value.type.tensor_type
            if tensor.elem_type != elem_type or [d.dim_value for d in tensor.shape.dim] != dims:
                raise ValueError(f"Unexpected fixed tensor shape or type for {value.name}")
        return [value.name for value in values]

    if signature(graph.graph.input, onnx.TensorProto.INT64, [1, width]) != ["input_ids", "attention_mask"]:
        raise ValueError("Unexpected ONNX model inputs.")
    if signature(graph.graph.output, onnx.TensorProto.FLOAT, [1, pin["dimensions"]]) != [pin["output"]]:
        raise ValueError("Unexpected ONNX model output.")
    names = [node.name for node in graph.graph.node]
    if not all(names) or len(set(names)) != len(names):
        raise ValueError("Graph nodes must have distinct names for placement reports.")
    ops = Counter(f"{node.domain or 'ai.onnx'}:{node.op_type}" for node in graph.graph.node)
    fused = unsupported_fusions(ops)
    compute = [node.name for node in graph.graph.node if node.op_type in ("MatMul", "Gemm")]
    if fused or not compute:
        raise ValueError(f"Nonportable graph operators: {fused!r}. Matrix multiplications: {len(compute)}.")
    return {"operators": dict(sorted(ops.items())), "unsupported_fused": fused, "compute_nodes": compute}


def check_parity(np, ort, torch, model, tokenizer, kind, pin, answer_ids, width, graph_path):
    options = ort.SessionOptions()
    options.intra_op_num_threads = torch.get_num_threads()
    options.inter_op_num_threads = 1
    options.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_EXTENDED
    cpu = ort.InferenceSession(str(graph_path), sess_options=options, providers=["CPUExecutionProvider"])
    parity = {}
    for label, tokens in probe_tokens(tokenizer, kind, width):
        if not tokens or len(tokens) > width:
            raise ValueError(f"Invalid probe token count for {label}")
        reference_ids = torch.tensor([tokens])
        with torch.no_grad():
            if answer_ids:
                logits = model(reference_ids, use_cache=False, logits_to_keep=1).logits
                reference = logits[:, -1, answer_ids].numpy()
            else:
                hidden = model(reference_ids, use_cache=False).last_hidden_state
                reference = torch.nn.functional.normalize(hidden[:, -1], dim=1).numpy()
        parity[label] = {"tokens": len(tokens), "reference": reference[0].tolist(), "padding": {}}
        pad = [tokenizer.pad_token_id] * (width - len(tokens))
        for side in ("left", "right"):
            ids = pad + tokens if side == "left" else tokens + pad
            active = [1] * len(tokens)
            inactive = [0] * len(pad)
            mask = inactive + active if side == "left" else active + inactive
            (actual,) = cpu.run([pin["output"]], {
                "input_ids": np.asarray([ids], dtype=np.int64),
                "attention_mask": np.asarray([mask], dtype=np.int64),
            })
            if not np.isfinite(actual).all() or actual.shape != reference.shape:
                raise ValueError(f"Invalid {kind} output for {label}/{side}")
            absolute_error = float(np.max(np.abs(actual - reference)))
            if answer_ids:
                np.testing.assert_allclose(actual, reference, rtol=1e-4, atol=1e-3)
                probability = float(np.exp(actual[0, 1] - np.logaddexp(*actual[0])))
                reference_probability = float(np.exp(reference[0, 1] - np.logaddexp(*reference[0])))
                np.testing.assert_allclose(probability, reference_probability, rtol=1e-4, atol=2e-5)
                score = {"p_yes": probability, "reference_p_yes": reference_probability}
            else:
                np.testing.assert_allclose(actual, reference, rtol=1e-3, atol=2e-5)
                np.testing.assert_allclose(np.linalg.norm(actual, axis=1), 1.0, rtol=0, atol=1e-6)
                score = {"l2_norm": float(np.linalg.norm(actual))}
            parity[label]["padding"][side] = {"absolute_error": absolute_error, **score}
    return parity


def prepare(args):
    np, onnx, ort, torch, transformers = load_tools()
    torch.set_num_threads(args.threads)
    args.output.mkdir(parents=True, exist_ok=False)
    if args.alternatives:
        verify_alternatives(onnx, args.alternatives, args.output / "alternatives.json")
    for kind, pin in PINS.items():
        source = args.inputs / pin["name"]
        verify_inputs(source, pin)
        target = args.output / kind
        target.mkdir(parents=True, exist_ok=True)
        tokenizer = transformers.AutoTokenizer.from_pretrained(source, local_files_only=True)
        if tokenizer.pad_token_id is None:
            raise ValueError("The pinned Qwen tokenizer lacks a padding token.")
        factory = transformers.AutoModel if kind == "embedding" else transformers.AutoModelForCausalLM
        model = factory.from_pretrained(source, local_files_only=True, use_safetensors=True,
                                        torch_dtype=torch.float32, attn_implementation="eager").eval()
        answer_ids = [] if kind == "embedding" else [tokenizer.convert_tokens_to_ids(token)
                                                    for token in ("no", "yes")]
        if kind == "reranking" and answer_ids != [2152, 9693]:
            raise ValueError(f"Unexpected Qwen answer tokens: {answer_ids}")
        parameters = {}
        artifacts = []
        parity_reports = {}
        for width in WIDTHS:
            graph_path = target / f"{width}.onnx"
            print(f"{kind} {width}: export", flush=True)
            wrapper = export_wrapper(torch, model, answer_ids, width)
            graph = export_graph(torch, onnx, wrapper, pin, width, graph_path, parameters)
            description = describe_graph(onnx, graph, pin, width)
            graph_hash = sha256(graph_path)
            del graph, wrapper
            gc.collect()
            print(f"{kind} {width}: CPU parity", flush=True)
            parity = check_parity(np, ort, torch, model, tokenizer, kind, pin, answer_ids, width, graph_path)
            parity_reports[str(width)] = parity
            maximum = max(p["absolute_error"] for case in parity.values() for p in case["padding"].values())
            print(f"{kind} {width}: {graph_hash}; max abs error {maximum:.9g}", flush=True)
            artifacts.append({"tokens": width, "file": graph_path.name, "sha256": graph_hash,
                              "bytes": graph_path.stat().st_size, "max_absolute_error": maximum, **description})
        weights = target / "weights.bin"
        manifest = {"schema": 1, "workload": kind, "repository": f"Qwen/{pin['name']}",
                    "revision": pin["revision"], "source_files": pin["files"], "license": "Apache-2.0",
                    "tools": VERSIONS, "opset": 17,
                    "weights": {"file": weights.name, "bytes": weights.stat().st_size, "sha256": sha256(weights)},
                    "artifacts": artifacts, "fallback": pin["fallback"],
                    "signature": {
                        "input": "i64[1,tokens] input_ids, i64[1,tokens] attention_mask",
                        "output": f"f32[1,{pin['dimensions']}] {pin['output']}",
                        "postprocessing": "last valid token, L2-normalized" if not answer_ids else
                        "softmax([no, yes])[1], using the last valid token",
                    }}
        (target / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
        (target / "cpu-parity.json").write_text(json.dumps(parity_reports, indent=2) + "\n", encoding="utf-8")
        del model
        gc.collect()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--inputs", type=Path, required=True, help="Local verified model directories.")
    parser.add_argument("--output", type=Path, required=True, help="Directory for generated candidates.")
    parser.add_argument("--alternatives", type=Path, help="Local L7 inputs to verify fallback graph signatures.")
    parser.add_argument("--threads", type=int, default=4, help="CPU threads for reference and validation.")
    arguments = parser.parse_args()
    if arguments.threads < 1:
        parser.error("--threads must be positive")
    prepare(arguments)
