# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Build both clients against the installed SDK from a clean CI checkout."""

import argparse
import hashlib
import os
import shutil
from pathlib import Path
import subprocess
import zipfile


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


def providers():
    ort = download("ort.nupkg",
        "https://api.nuget.org/v3-flatcontainer/microsoft.ml.onnxruntime/1.32.0/microsoft.ml.onnxruntime.1.32.0.nupkg",
        "a9150bc2992cbbb6722070da9910e1ffa989a8bfc67bdd5bb8e745ca755641db")
    sp = download("sp.tar.gz",
        "https://files.pythonhosted.org/packages/source/s/sentencepiece/sentencepiece-0.2.1.tar.gz",
        "8138cec27c2f2282f4a34d9a016e3374cd40e5c6e9cb335063db66a0a3b71fad")
    llama = download("llama.tar.gz",
        "https://codeload.github.com/ggml-org/llama.cpp/tar.gz/3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7",
        "fd8177ae66451a6d10b4e37c3b96471728244bfc3485174c3bf08e2c6759520a")
    flags = [f"-DPLANB_LLM_ONNXRUNTIME_PACKAGE={ort}", f"-DPLANB_LLM_SENTENCEPIECE_ARCHIVE={sp}",
             f"-DPLANB_LLM_LLAMA_ARCHIVE={llama}"]
    if os.name == "nt":
        wheel = download("openvino.whl",
            "https://files.pythonhosted.org/packages/ae/4f/8f8da7581d2e96dff8f372cc5fc452799a407789e7a0922abf4e702a2896/openvino-2026.5.1-23908-cp312-cp312-win_amd64.whl",
            "4820625a8b4e1070738ada559b0007200e6942fd73694102cef897397a1aa969")
        with zipfile.ZipFile(wheel) as archive:
            for path in archive.namelist():
                if path.startswith("openvino/include/"):
                    archive.extract(path, wheel.parent)
        flags.append(f"-DPLANB_LLM_OPENVINO_HEADERS={wheel.parent / 'openvino/include'}")
    return flags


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
    sdk = Path("build/prefix").resolve()
    stage = Path("build/stage").resolve()
    common = ["-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", f"-DPLANB_VERSION={version}", "-DBUILD_TESTING=ON"]
    sdk_flags = [f"-DPLANB_FFSSW_ARCHIVE={Path('build/ffssw.tar').resolve()}"]
    app_flags = [f"-DCMAKE_PREFIX_PATH={sdk}", "-DPLANB_BUILD_DESKTOP=" + ("ON" if desktop else "OFF")]
    if desktop:
        sdk_flags.extend(providers())
        cache = Path("build/inputs/desktop")
        if cache.is_dir():
            app_flags.append(f"-DPLANB_DESKTOP_SOURCE_CACHE={cache.resolve()}")
        else:
            app_flags.append("-DPLANB_DESKTOP_FETCH_DEPENDENCIES=ON")
        if args.full and os.name != "nt":
            root = models()
            sdk_flags.append("-DPLANB_MMARCO_REFERENCE_CPU=ON")
            sdk_flags.extend([f"-DPLANB_LLM_E5_INT8_TEST_MODEL={root / 'e5-int8'}",
                              f"-DPLANB_LLM_MMARCO_TEST_MODEL={root / 'mmarco-int8'}", "-DFFSSW_ENABLE_REGEX=ON"])
            app_flags.extend([f"-DPLANB_CLI_PARITY_MODEL_DIR={root}",
                              f"-DPLANB_CLI_PARITY_ONNX_RUNTIME={sdk / 'lib/planb-llm/libonnxruntime.so'}"])
    for source, build, flags, prefix in [(".", "build/sdk", sdk_flags, sdk), ("app", "build/app", app_flags, stage)]:
        run("cmake", "-S", source, "-B", build, *common, *flags)
        run("cmake", "--build", build, "--parallel", "3")
        test = ["ctest", "--test-dir", build, "--no-tests=error", "--output-on-failure",
                "--output-junit", str(Path(build, "tests.xml").resolve())]
        if args.package:
            test.extend(["-R", "^(sdk[.](content-contract|predicates|command-fallback)|cli[.]script-contract)$"])
        elif not args.full:
            test.extend(["-E", "^(sdk[.](zip-examples|installed-consumers|rehearsal-kit))$"])
        run(*test)
        run("cmake", "--install", build, "--prefix", prefix)
    if desktop and os.name == "nt":
        run("cpack", "--config", "build/sdk/CPackConfig.cmake", "-G", "ZIP", "-B", "build/packages")
        assets = Path("build/assets")
        assets.mkdir(exist_ok=True)
        Path(f"build/packages/planb-search-sdk-{version}-windows-x64.zip").rename(assets / "planb-search-sdk-windows-x64.zip")
        run("cmake", "--build", "build/app", "--target", "win-installer")


if __name__ == "__main__":
    main()
