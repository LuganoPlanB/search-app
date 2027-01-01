# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Prepare and score supplemental public cross-language tasks using pinned local files."""

import argparse
import hashlib
import json
from pathlib import Path

from corpus import PROFILES, WIDTH, digest
from score import load_output


DIRECTIONS = ("en-de", "de-es", "es-en")
FLORES_NAMES = ("it", "de", "fr")
FLORES_FILES = tuple(f"flores200_dataset/devtest/{lang}_Latn.devtest" for lang in ("ita", "deu", "fra"))
PINS = {
    "xquad": {
        "README.md": "838793dc603e6820b6bf2d6f5d9f7fbf656384958012265d42a47c93200b12f8",
        "xquad.de.json": "990b5d746746ed65ed4702ea5f35f99ffa4e2f1c390c07d003642acd937916f9",
        "xquad.en.json": "e4c57d1c9143aaa1c5d265ba5987a65f4e69528d2a98f29d6e75019b10344f29",
        "xquad.es.json": "dcbae93ec3a9f4b9e78fd834a171d6f96c1a875e10e15b7530b7e4ef4971e37e",
    },
    "flores200": {
        "f200.tar.gz": "b8b0b76783024b85797e5cc75064eb83fc5288b41e9654dabc7be6ae944011f6",
        FLORES_FILES[0]: "4166da51aba285736535916870142d7e9491494cee52b1db0808533399796a94",
        FLORES_FILES[1]: "9a1bfa90d153fedb7ff80047f4a63d493998888eddb056e8a28e24592f26e5f2",
        FLORES_FILES[2]: "82f5b000db419ef9254eea7857cce82943b361090942f17ed696e3dce2944f42",
    },
}
OUTPUT_DIMS = {"e5half": 384, "bge": 768, "bgr": 1, "mmfull": 1}
TASK = {"xquad": "cross-language passage identification", "flores200": "parallel sentence matching"}


def profile_shape(dataset, profile, count=None):
    embedding = OUTPUT_DIMS[profile] > 1
    if dataset == "flores200":
        if not embedding:
            raise ValueError("FLORES-200 requires an embedding profile")
        total, unit, minimum = 6072, 2024, 4048
    elif dataset == "xquad":
        total, unit, minimum = (1440, 480, 480) if embedding else (3600, 5, 5)
    else:
        raise ValueError("Unknown public dataset")
    if count is not None and (type(count) is not int or not minimum <= count <= total or count % unit):
        raise ValueError("Leading fixture count must cover complete comparison groups")
    return embedding, total


def prefixes(profile):
    return ("query: ", "passage: ") if profile == "e5half" else (
        "Represent this sentence for searching relevant passages: ", "")


def xquad_rows(source, embedding, profile):
    def articles(language):
        path = source / f"xquad.{language}.json"
        data = json.loads(path.read_text(encoding="utf-8"))["data"]
        groups = [article["paragraphs"] for article in data]
        if len(groups) != 48 or any(len(group) != 5 for group in groups):
            raise ValueError("Expected 48 aligned XQuAD articles of five paragraphs")
        return [paragraph for article in groups for paragraph in article]

    documents = {language: articles(language) for language in ("en", "de", "es")}
    english = documents["en"]
    ids = [{question["id"] for question in paragraph["qas"]} for paragraph in english]
    first = [paragraph["qas"][0]["id"] for paragraph in english]
    for paragraphs in documents.values():
        if [{question["id"] for question in paragraph["qas"]} for paragraph in paragraphs] != ids:
            raise ValueError("XQuAD paragraph and question identifiers do not align")
    query_prefix, passage_prefix = prefixes(profile)
    for direction in DIRECTIONS:
        origin, target = direction.split("-")
        questions = [next(question["question"] for question in paragraph["qas"] if question["id"] == identifier)
                     for paragraph, identifier in zip(documents[origin], first, strict=True)]
        passages = [paragraph["context"] for paragraph in documents[target]]
        if embedding:
            yield from ((passage_prefix + paragraph,) for paragraph in passages)
            yield from ((query_prefix + question,) for question in questions)
        else:
            for index, question in enumerate(questions):
                article = (index // 5) * 5
                yield from ((question, paragraph) for paragraph in passages[article:article + 5])


def flores_rows(source, profile):
    for name in FLORES_FILES:
        lines = (source / name).read_text(encoding="utf-8").splitlines()
        if len(lines) != 1012:
            raise ValueError("Expected 1,012 aligned FLORES-200 devtest lines per language")
        for prefix in prefixes(profile):
            yield from ((prefix + line,) for line in lines)


def prepare(dataset, profile, source, tokenizer, output, leading=None):
    import tokenizers

    embedding, total = profile_shape(dataset, profile, leading)
    count = total if leading is None else leading
    sources = PINS[dataset]
    for name, pin in sources.items():
        if digest(source / name) != pin:
            raise ValueError(f"Dataset source digest differs: {name}")
    engine = tokenizers.Tokenizer.from_file(str(tokenizer))
    pad, pad_id = ("[PAD]", 0) if profile == "bge" else ("<pad>", 1)
    if engine.token_to_id(pad) != pad_id:
        raise ValueError("Tokenizer padding differs from the frozen profile")
    engine.enable_truncation(max_length=WIDTH)
    engine.enable_padding(length=WIDTH, pad_token=pad, pad_id=pad_id)
    rows = xquad_rows(source, embedding, profile) if dataset == "xquad" else flores_rows(source, profile)
    output.mkdir()
    full_hash = hashlib.sha256()
    tokens = output / "tokens.tsv"
    observed = 0
    with tokens.open("xb") as stream:
        for observed, example in enumerate(rows, 1):
            encoded = engine.encode(*example)
            values = [("input_ids", encoded.ids), ("attention_mask", encoded.attention_mask)]
            if embedding:
                values.append(("token_type_ids", encoded.type_ids))
            if any(len(value) != WIDTH for _, value in values):
                raise ValueError("Unexpected token width")
            data = "".join(name + " " + " ".join(map(str, value)) + "\n" for name, value in values).encode("ascii")
            full_hash.update(data)
            if observed <= count:
                stream.write(data)
    if observed != total:
        raise ValueError("Unexpected source fixture count")
    manifest = {"schema": 1, "dataset": dataset, "task": TASK[dataset], "profile": profile, "sequence": WIDTH,
                "fixture_count": count, "full_fixture_count": total, "source_sha256": sources,
                "tokenizer_version": tokenizers.__version__, "tokenizer_sha256": digest(tokenizer),
                "tokens_sha256": digest(tokens), "full_tokens_sha256": full_hash.hexdigest()}
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def normalize(values, np):
    norms = np.linalg.norm(values, axis=1)
    if not np.isfinite(norms).all() or np.any(norms == 0):
        raise ValueError("Invalid public embedding norm")
    return values / norms[:, None]


def metrics(scores, positives, np):
    order = np.argsort(-scores, axis=1, kind="stable")
    ranks = np.argmax(order == positives[:, None], axis=1) + 1
    at_one = ranks == 1
    return {"n": len(ranks), "correct": int(at_one.sum()), "top1": float(at_one.mean()),
            "top5": float((ranks <= 5).mean()), "mrr": float(np.mean(1 / ranks)),
            "ndcg10": float(np.mean(np.where(ranks <= 10, 1 / np.log2(ranks + 1), 0))),
            "recall20": float((ranks <= 20).mean()),
            "constant_rows": int((np.ptp(scores, axis=1) == 0).sum()),
            "ties_at_top": int(((scores == scores.max(axis=1, keepdims=True)).sum(axis=1) > 1).sum())}


def task_scores(dataset, embedding, values, np):
    if dataset == "xquad":
        groups = {}
        width = 480 if embedding else 1200
        for offset in range(0, len(values), width):
            chunk = values[offset:offset + width]
            scores = chunk[240:] @ chunk[:240].T if embedding else chunk.reshape(-1, 5)
            groups[DIRECTIONS[offset // width]] = metrics(scores, np.arange(len(scores)) % scores.shape[1], np)
        return groups
    roles = values.reshape(-1, 2, 1012, values.shape[1])
    return {f"{origin}-{target}": metrics(roles[i, 0] @ roles[j, 1].T, np.arange(1012), np)
            for i, origin in enumerate(FLORES_NAMES[:len(roles)])
            for j, target in enumerate(FLORES_NAMES[:len(roles)]) if i != j}


def read_result(manifest_path, report_path, output, np):
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    report = json.loads(report_path.read_text(encoding="utf-8"))
    dataset, profile, count = (manifest[key] for key in ("dataset", "profile", "fixture_count"))
    embedding, total = profile_shape(dataset, profile, count)
    token_hash = digest(manifest_path.with_name("tokens.tsv"))
    if (manifest["schema"] != 1 or manifest["source_sha256"] != PINS[dataset]
            or manifest["sequence"] != WIDTH or manifest["full_fixture_count"] != total
            or token_hash != manifest["tokens_sha256"]
            or (count == total and token_hash != manifest["full_tokens_sha256"])):
        raise ValueError("Unexpected public fixture manifest or token digest")
    values = np.asarray(load_output(output, report, {"judged_count": count, "load_count": 0, "sequence": WIDTH}),
                        dtype=np.float64)
    if values.shape != (count, OUTPUT_DIMS[profile]):
        raise ValueError("Unexpected output shape for public profile")
    return manifest, report, values, embedding


def exact_prefix(source, leading):
    with source.open("rb") as full, leading.open("rb") as prefix:
        return all(full.read(len(chunk)) == chunk for chunk in iter(lambda: prefix.read(1024 * 1024), b""))


def score(dataset_run, cpu_run=None):
    import numpy as np

    manifest, report, values, embedding = read_result(*dataset_run, np)
    normal = normalize(values, np) if embedding else values
    result = {"dataset": manifest["dataset"], "task": manifest["task"], "profile": manifest["profile"],
              "device": report["execution_devices"], "fixture_count": len(values),
              "full_fixture_count": manifest["full_fixture_count"],
              "directions": task_scores(manifest["dataset"], embedding, normal, np)}
    result["mean_top1"] = float(np.mean([row["top1"] for row in result["directions"].values()]))
    if cpu_run:
        reference, cpu_report, cpu, _ = read_result(*cpu_run, np)
        keys = ("dataset", "profile", "source_sha256", "tokenizer_version", "tokenizer_sha256", "full_tokens_sha256")
        if (cpu_report["execution_devices"] != "CPU" or len(cpu) > len(values)
                or any(reference[key] != manifest[key] for key in keys)
                or not exact_prefix(dataset_run[0].with_name("tokens.tsv"), cpu_run[0].with_name("tokens.tsv"))):
            raise ValueError("CPU comparison must use identical leading fixtures")
        matched = normal[:len(cpu)]
        control = normalize(cpu, np) if embedding else cpu
        delta = np.abs(control - matched)
        paired = {"fixture_count": len(cpu), "cpu": task_scores(manifest["dataset"], embedding, control, np),
                  "device": task_scores(manifest["dataset"], embedding, matched, np),
                  "comparison": "normalized-vectors" if embedding else "raw-logits",
                  "max_abs_difference": float(delta.max()),
                  "outside_tolerance": int((delta > 0.001 + 0.001 * np.abs(control)).sum())}
        if embedding:
            paired["minimum_cosine"] = float(np.min(np.sum(control * matched, axis=1)))
        result["paired_cpu_prefix"] = paired
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    generation = commands.add_parser("prepare")
    generation.add_argument("dataset", choices=PINS)
    generation.add_argument("profile", choices=PROFILES)
    generation.add_argument("sources", type=Path)
    generation.add_argument("tokenizer", type=Path)
    generation.add_argument("output", type=Path)
    generation.add_argument("--leading-count", type=int)
    analysis = commands.add_parser("score")
    analysis.add_argument("manifest", type=Path)
    analysis.add_argument("probe_report", type=Path)
    analysis.add_argument("output", type=Path)
    analysis.add_argument("--cpu", nargs=3, type=Path, metavar=("MANIFEST", "REPORT", "F32"))
    args = parser.parse_args()
    if args.action == "prepare":
        prepare(args.dataset, args.profile, args.sources, args.tokenizer, args.output, args.leading_count)
    else:
        result = score((args.manifest, args.probe_report, args.output), args.cpu)
        print(json.dumps(result, sort_keys=True, allow_nan=False))


if __name__ == "__main__":
    main()
