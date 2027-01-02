# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build and test the application from a clean CI checkout."""

import argparse
import hashlib
import os
import shutil
from pathlib import Path
import subprocess


def run(*args):
    print("+", *args, flush=True)
    subprocess.run(args, check=True)


def download(name, url, expected):
    target = Path("build/inputs", name).resolve()
    target.parent.mkdir(exist_ok=True, parents=True)
    if not target.is_file():
        run("curl.exe" if os.name == "nt" else "curl", "--fail", "--location", "--silent",
            "--show-error", "--retry", "3", "--max-time", "600", "--output", target, url)
    with target.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != expected:
            raise ValueError(f"Incorrect SHA-256 for {name}")
    return target


def models():
    e5 = "https://huggingface.co/Xenova/multilingual-e5-small/resolve/761b726dd34fb83930e26aab4e9ac3899aa1fa78/"
    mm = "https://huggingface.co/cross-encoder/mmarco-mMiniLMv2-L12-H384-v1/resolve/1427fd652930e4ba29e8149678df786c240d8825/"
    root = Path("build/inputs/models").resolve()
    for folder, repo, graph, digest in [
        ("e5-int8", e5, "onnx/model_quantized.onnx", "f80102d3f2a1229f387d3c81909990d8945513e347b0eab049f7de3c6f98c193"),
        ("mmarco-int8", mm, "onnx/model_qint8_arm64.onnx", "1825907d6c1a9001ff78124780bbde20a614a8c3df3b63409cf3c72c6fe5c8b4"),
    ]:
        download(root / folder / graph, repo + graph, digest)
    tokenizer = download(root / "e5-int8/sentencepiece.bpe.model", e5 + "sentencepiece.bpe.model",
        "cfc8146abe2a0488e9e2a0c56de7952f7c11ab059eca145a0a727afce0db2865")
    destination = root / "mmarco-int8" / tokenizer.name
    if not destination.exists() or destination.read_bytes() != tokenizer.read_bytes():
        shutil.copy(tokenizer, destination)
    return root


def main():
    parser = argparse.ArgumentParser()
    profile = parser.add_mutually_exclusive_group()
    profile.add_argument("--full", action="store_true")
    profile.add_argument("--package", action="store_true", help="Build Windows installers without nightly tests")
    parser.add_argument("--version", default="0.1.0")
    args = parser.parse_args()
    desktop = args.full or args.package
    version = args.version
    build = Path("build/search")
    stage = Path("build/stage").resolve()
    ai = Path(os.environ["PLANB_AI_SDK_DIR"]).resolve()
    flags = [
        "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", f"-DPLANB_VERSION={version}", "-DBUILD_TESTING=ON",
        f"-DPLANB_FFSSW_ARCHIVE={Path('build/ffssw.tar').resolve()}", f"-DPLANB_AI_SDK_DIR={ai}",
        f"-DPLANB_BUILD_DESKTOP={'ON' if desktop else 'OFF'}",
    ]
    if desktop:
        if os.name == "nt":
            flags.append(f"-DPLANB_INSTALLER_OUTPUT_DIR={Path('build/assets').resolve()}")
        cache = Path("build/inputs/desktop")
        if cache.is_dir():
            flags.append(f"-DPLANB_DESKTOP_SOURCE_CACHE={cache.resolve()}")
        else:
            flags.append("-DPLANB_DESKTOP_FETCH_DEPENDENCIES=ON")
        if args.full and os.name != "nt":
            root = models()
            flags.extend([
                f"-DPLANB_LLM_E5_INT8_TEST_MODEL={root / 'e5-int8'}",
                f"-DPLANB_LLM_MMARCO_TEST_MODEL={root / 'mmarco-int8'}", "-DFFSSW_ENABLE_REGEX=ON",
                f"-DPLANB_CLI_PARITY_MODEL_DIR={root}",
            ])
    run("cmake", "-S", ".", "-B", build, *flags)
    run("cmake", "--build", build, "--parallel", "3")
    test = ["ctest", "--test-dir", build, "--no-tests=error", "--output-on-failure",
            "--output-junit", str((build / "tests.xml").resolve())]
    if args.package:
        test.extend(["-R", "^(sdk[.](content-contract|predicates|command-fallback)|cli[.]script-contract)$"])
    elif not args.full:
        test.extend(["-E", "^sdk[.]rehearsal-kit$"])
    run(*test)
    run("cmake", "--install", build, "--prefix", stage)
    if desktop and os.name == "nt":
        run("cmake", "--build", build, "--target", "win-installer")


if __name__ == "__main__":
    main()
