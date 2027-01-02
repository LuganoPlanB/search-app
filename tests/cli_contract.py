# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise a relocated app with its staged runtime."""

import argparse
from io import BytesIO
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import tempfile
from zipfile import ZipFile


def decode(stdout, stderr, status, expected_status):
    assert status == expected_status, (status, stdout, stderr)
    lines = stdout.decode("utf-8").splitlines()
    assert len(lines) == 1, (stdout, stderr)
    result = json.loads(lines[0])
    assert result["schema_version"] == 1, result
    return result


class Fixture:
    def __init__(self, base, app):
        self.base = base
        self.app = app
        self.root = base / "watched space"
        self.root.mkdir()
        self.profile = base / "profile space"
        self.models = base / "model space"
        self.models.mkdir()
        home = base / "isolated home"
        home.mkdir()
        self.env = {
            key: value for key, value in os.environ.items()
            if not key.startswith(("HF_", "HUGGINGFACE_", "LD_"))
        }
        self.env.update({
            "HOME": str(home), "USERPROFILE": str(home), "LOCALAPPDATA": str(home),
            "XDG_DATA_HOME": str(home), "HF_HUB_CACHE": str(home / "hub"),
            "HF_HUB_OFFLINE": "1",
        })
        if os.name == "nt":
            self.env["PATH"] = str(Path(os.environ["SystemRoot"]) / "System32")
        else:
            self.env["PATH"] = "/usr/bin:/bin"

    def run(self, *args, data=None, expected_status=0):
        proc = subprocess.run(
            [self.app, *map(str, args)], input=data, capture_output=True,
            cwd=self.base, env=self.env, timeout=30,
        )
        return decode(proc.stdout, proc.stderr, proc.returncode, expected_status), proc.stderr


def script_contract(fixture):
    (fixture.root / "Café 東京 🌱.txt").write_text("synthetic\n", encoding="utf-8")
    (fixture.root / "Café 東京 🌱 suite.txt").write_text("synthetic\n", encoding="utf-8")
    common = ("--root", fixture.root)
    indexed, error = fixture.run("index", *common)
    assert indexed["content"] is None and indexed["semantic"] is None, indexed
    assert b"scanning root" in error, error
    args = ("search", *common, "--limit", "1")
    golden_row = {
        "path": "Café 東京 🌱.txt", "name": "Café 東京 🌱.txt", "kind": 1,
        "sources": 1, "exact_filename": True, "content": None, "semantic": None,
    }
    direct, error = fixture.run(*args, "Café 東京 🌱.txt")
    assert not error and direct["hits"] == [golden_row], (direct, error)
    piped, error = fixture.run(*args, "-", data="Café 東京 🌱.txt\r\n".encode())
    assert not error and piped == direct, (piped, error)
    page, _ = fixture.run(*args, "Café 東京 🌱")
    assert page["next_offset"] == 1 and len(page["hits"]) == 1, page
    second, _ = fixture.run(*args, "--offset", "1", "Café 東京 🌱")
    assert second["next_offset"] is None and len(second["hits"]) == 1, second
    assert page["hits"][0]["path"] != second["hits"][0]["path"], (page, second)
    empty, error = fixture.run(*args, '"Café 東京 🌱.txt"')
    assert not error and empty["query"] == '"Café 東京 🌱.txt"' and empty["hits"] == [], (empty, error)
    listed, error = fixture.run("search", *common, "--kind", "file", "--profile", fixture.profile,
                               "--recoll-bundle", fixture.base / "inactive bundle", "")
    assert not error and len(listed["hits"]) == 2 and listed["health"]["content"]["state"] == 0, listed
    malformed, error = fixture.run(*args, "-", data=b"\xff", expected_status=2)
    assert malformed["status"] == "invalid_argument" and error, (malformed, error)
    before = set(fixture.root.iterdir())
    interpreted, error = fixture.run("interpret", "--date", "2026-12-30", "--", 'Move "Café 東京"')
    assert not error and interpreted["literal"] == 'Move "Café 東京"', (interpreted, error)
    assert interpreted["conditions"] == [] and interpreted["model"] is None, interpreted
    assert before == set(fixture.root.iterdir()) and not fixture.profile.exists()


def cancellation(fixture):
    # Keep a real SDK folder scan in flight while sending the cancellation.
    for folder in range(64):
        directory = fixture.root / f"part-{folder}"
        directory.mkdir()
        for file in range(240):
            (directory / f"row-{file}.txt").touch()
    marker = fixture.base / "stop file"
    args = [fixture.app, "index", "--root", str(fixture.root), "--cancel-file", str(marker)]
    with subprocess.Popen(args, cwd=fixture.base, env=fixture.env, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as proc:
        try:
            # The CTest deadline bounds startup. Ensure the app has installed
            # its signal handler before delivering a real POSIX interrupt.
            started = proc.stderr.readline()
            assert b"scanning root" in started, started
            if os.name == "nt":
                marker.touch()
            else:
                proc.send_signal(signal.SIGINT)
            stdout, stderr = proc.communicate(timeout=10)
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()
    result = decode(stdout, started + stderr, proc.returncode, 130)
    assert result["status"] == "cancelled" and b"cancelled" in stderr, (result, stderr)
    marker.unlink(missing_ok=True)
    resumed, _ = fixture.run("refresh", "--root", fixture.root)
    assert resumed["status"] == "ok" and resumed["filename"]["skipped"] == 0, resumed


def absent_providers(fixture):
    health, error = fixture.run("capabilities")
    assert not error and health["offline_only"] and health["sdk_abi"] == 1, (health, error)
    device, error = fixture.run("devices", "--device", "onnx")
    assert not error and device["requested"] == "onnx" and device["embedding"] is None, (device, error)
    assert device["interpretation"] == {"device": "cpu", "format": "gguf", "opened": False}
    assert health["auto_device"] == "cpu" and health["onnx_preference"] == ["npu", "gpu", "cpu"]
    assert health["experimental_models"] == {"embedding": ["e5-fp16"], "reranking": ["mmarco-float"]}
    manual, error = fixture.run("devices", "--device", "openvino-npu", "--embedding", "e5-fp16",
                                expected_status=3)
    assert manual["status"] == "provider_unavailable" and b"openvino-runtime" in error, (manual, error)
    conflicting, error = fixture.run("devices", "--device", "cpu", "--reranker", "mmarco-float",
                                     expected_status=2)
    assert conflicting["status"] == "invalid_argument" and b"experimental" in error, (conflicting, error)
    missing, error = fixture.run(
        "devices", "--device", "onnx", "--embedding", "auto", expected_status=3,
    )
    assert missing["status"] == "provider_unavailable" and error, (missing, error)
    (fixture.root / "known.txt").touch()
    partial, error = fixture.run(
        "search", "--root", fixture.root, "--profile", fixture.profile,
        "--embedding", "auto", "--reranker", "auto", "--device", "onnx",
        "known.txt", expected_status=4,
    )
    assert partial["status"] == "partial" and error and len(partial["hits"]) == 1, (partial, error)
    assert partial["health"]["ai_open_error"]["status"] == "provider_unavailable", partial
    missing, error = fixture.run(
        "index", "--root", fixture.root, "--profile", fixture.profile,
        "--recoll-bundle", fixture.base / "missing bundle", expected_status=3,
    )
    assert missing["status"] == "provider_unavailable" and error, (missing, error)
    source = fixture.root / "audio.wav"
    source.write_bytes(b"synthetic missing-provider check")
    helper = ("--transcribe-cli", fixture.base / "missing transcribe.exe",
              "--transcribe-version", "3.7.2", "--transcribe-bytes", "1",
              "--transcribe-sha256", "0" * 64)
    probe, error = fixture.run("capabilities", *helper, expected_status=3)
    assert probe["status"] == "provider_unavailable" and error, (probe, error)
    absent, error = fixture.run(
        "transcript-index", "--root", fixture.root, "--profile", fixture.profile,
        "--input", source, "--model-dir", fixture.models, "--speech-model", "auto",
        *helper, expected_status=3,
    )
    assert absent["status"] == "provider_unavailable" and error, (absent, error)
    no_transcript, error = fixture.run(
        "transcript-search", "--root", fixture.root, "--profile", fixture.profile, "synthetic",
    )
    assert not error and no_transcript["hits"] == [], (no_transcript, error)
    assert list(fixture.models.iterdir()) == [], list(fixture.models.iterdir())


def nested_zip(path, *, bundle=None, member=None, text=None):
    with ZipFile(path, "w") as outer:
        if bundle:
            outer.write(bundle / "Share" / "capabilities" / "fixtures" / "archive.zip", "inner.zip")
        else:
            buffer = BytesIO()
            with ZipFile(buffer, "w") as inner:
                inner.writestr(member, text)
            outer.writestr("inner.zip", buffer.getvalue())


def example_corpus(root, bundle):
    # Mirror the Reports/Drafts and quarterly filename examples in
    # examples/sdk/CMakeLists.txt. A native bundle supplies genuine PDFs.
    for folder in ("Reports", "Drafts"):
        directory = root / folder
        directory.mkdir()
        pdf = directory / "quarterly.pdf"
        if bundle:
            shutil.copyfile(bundle / "Share" / "capabilities" / "fixtures" / "text.pdf", pdf)
            nested_zip(directory / "outer.zip", bundle=bundle)
        else:
            pdf.write_bytes(b"synthetic name fixture\n")
    (root / "Reports" / "quarterly.txt").write_text("The quarterly update.", encoding="utf-8")
    (root / "Reports" / "travel.txt").write_text(
        "The railway station has direct trains to Berlin.", encoding="utf-8",
    )
    (root / "Drafts" / "travel.txt").write_text(
        "Draft: a railway station with direct trains to Berlin.", encoding="utf-8",
    )


def normalized(rows):
    result = []
    for row in rows:
        content = row["content"] or {}
        semantic = row["semantic"] or {}
        result.append((row["path"].replace("\\", "/"), content.get("url", ""),
                       content.get("member", ""), semantic.get("passage", "")))
    return result


def semantic_exclusions(fixture, args):
    root = fixture.root
    (root / ".excluded").mkdir()
    (root / ".excluded" / "private.txt").write_text("private train schedules", encoding="utf-8")
    (root / ".notes.md").write_text("private timetable", encoding="utf-8")
    (root / "Public").mkdir()
    visible = root / "Public" / "travel.txt"
    visible.write_text("The station has trains to Berlin.", encoding="utf-8")
    common = ["--profile", fixture.profile, "--model-dir", args.model_dir,
              "--embedding", "auto", "--onnx-runtime", args.onnx_runtime]

    def passages():
        result, _ = fixture.run("search", *common, "--root", root, "--reranker", "auto", "railway")
        return [row["path"].replace("\\", "/") for row in result["hits"] if row["semantic"]]

    indexed, _ = fixture.run("index", *common, "--root", root)
    assert indexed["semantic"]["documents"] == 1, indexed
    assert passages() == ["Public/travel.txt"]
    if os.name == "nt":
        from ctypes import windll
        import stat
        for path, flag in ((visible, stat.FILE_ATTRIBUTE_HIDDEN), (visible.parent, stat.FILE_ATTRIBUTE_SYSTEM)):
            original = path.stat().st_file_attributes
            assert windll.kernel32.SetFileAttributesW(str(path), original | flag)
            try:
                assert not passages(), "Stale semantic hit after Windows attribute change"
                refreshed, _ = fixture.run("refresh", *common, "--root", root)
                assert refreshed["semantic"]["documents"] == 0, refreshed
            finally:
                assert windll.kernel32.SetFileAttributesW(str(path), original)
            fixture.run("refresh", *common, "--root", root)
            assert passages() == ["Public/travel.txt"]


def parity(fixture, args):
    bundle = Path(args.recoll_bundle).resolve() if args.recoll_bundle else None
    joint = args.case == "parity-cpu"
    runtime = Path(args.onnx_runtime).resolve() if joint else ""
    models = Path(args.model_dir).resolve() if joint else ""
    explicit_models = models or fixture.models
    example_corpus(fixture.root, bundle)
    root = fixture.root
    profile = fixture.profile
    common = ["--root", root, "--profile", profile, "--model-dir", explicit_models]
    if bundle:
        common += ["--recoll-bundle", bundle]
    embed = ["--embedding", "e5-int8", "--onnx-runtime", runtime] if joint else []

    def sdk(command, *arguments):
        proc = subprocess.run(
            [args.sdk_reference, command, *map(str, arguments)], capture_output=True,
            cwd=fixture.base, env=fixture.env, timeout=45,
        )
        assert proc.returncode == 0 and not proc.stderr, (command, proc.returncode, proc.stderr)
        return proc.stdout

    def compare(term, *, under="", extension="", cpu=False):
        options = [*common, "--kind", "file"]
        if under:
            options += ["--under", under]
        if extension:
            options += ["--extension", extension]
        if cpu:
            options += [*embed, "--reranker", "mmarco-int8", "--device", "cpu"]
        result, diagnostics = fixture.run("search", *options, "--", term)
        assert result["status"] == "ok" and not diagnostics, (result, diagnostics)
        expected = sdk("search", root, profile, bundle or "", term, under, extension,
                       runtime if cpu else "", models if cpu else "")
        sdk_rows = [tuple(bytes.fromhex(value).decode("utf-8") for value in line.split("\t"))
                    for line in expected.decode("ascii").splitlines()]
        cli_rows = normalized(result["hits"])
        assert cli_rows == sdk_rows, (term, under, extension, cli_rows, sdk_rows)
        if cpu:
            selection = result["reranker_selection"]
            assert selection["requested"] == selection["device"] == "cpu", selection
            assert selection["run_succeeded"] and result["health"]["rerank"]["candidates"], result
            assert result["embedding_device"]["device"] == "cpu", result
            assert any(row[3] for row in sdk_rows), sdk_rows
        return sdk_rows

    indexed, _ = fixture.run("index", *common, *embed)
    assert indexed["status"] == "ok", indexed
    if bundle:
        initial = indexed["content"]
        assert initial["submitted"] >= 3 and initial["commits"] > 0, indexed
        assert initial["removed"] == initial["failed"] == 0, indexed
    if joint:
        assert indexed["semantic"]["documents"] == 3 and indexed["semantic"]["embedded_passages"], indexed
    print("phase=initial-index", flush=True)

    rows = compare("quarterly", under="Reports", extension="txt")
    assert [row[0] for row in rows] == ["Reports/quarterly.txt"], rows
    rows = compare("quarterly", extension="pdf")
    assert {row[0] for row in rows} == {"Reports/quarterly.pdf", "Drafts/quarterly.pdf"}, rows
    if bundle:
        members = compare("zipmarmalade", under="Reports", extension="zip")
        assert len(members) == 1, members
        path, url, member, _ = members[0]
        assert path == "Reports/outer.zip" and url.endswith("/Reports/outer.zip"), members
        assert "inner.zip" in member and "first/entry.txt" in member, members
    if joint:
        rows = compare("train station", under="Reports", extension="txt", cpu=True)
        assert any(row[0] == "Reports/travel.txt" and "direct trains to Berlin" in row[3]
                   for row in rows), rows
        assert all(row[0].startswith("Reports/") for row in rows), rows
    print("phase=reopened-queries", flush=True)

    unchanged, _ = fixture.run("refresh", *common, *embed)
    if bundle:
        content = unchanged["content"]
        assert content["commits"] == initial["commits"], unchanged
        assert content["submitted"] == content["removed"] == content["failed"] == 0, unchanged
    if joint:
        assert unchanged["semantic"]["reused_documents"] == 3, unchanged
        assert unchanged["semantic"]["embedded_passages"] == 0, unchanged

    (root / "Reports" / "quarterly.pdf").unlink()
    (root / "Reports" / "quarterly.txt").rename(root / "Reports" / "quarterly revised.txt")
    (root / "Reports" / "travel.txt").write_text(
        "A new train station provides direct trains to Madrid.", encoding="utf-8",
    )
    if bundle:
        nested_zip(root / "Reports" / "outer.zip", member="changed/entry.txt",
                   text="Nestedviolet is a new archive member.")
        counters = tuple(map(int, sdk("sync", root, profile, bundle).split()))
        inspected, submitted, removed, failed, commits = counters
        assert inspected > 0 and commits > content["commits"], counters
        assert (submitted, removed, failed) == (3, 2, 0), counters

    updated, _ = fixture.run("refresh", *common, *embed)
    if bundle:
        content = updated["content"]
        assert content["commits"] == commits, updated
        assert content["submitted"] == content["removed"] == content["failed"] == 0, updated
    if joint:
        assert updated["semantic"]["documents"] == 3 and updated["semantic"]["reused_documents"] == 1, updated
        assert updated["semantic"]["embedded_passages"] == 2, updated
    rows = compare("quarterly", under="Reports", extension="txt")
    assert [row[0] for row in rows] == ["Reports/quarterly revised.txt"], rows
    rows = compare("quarterly", extension="pdf")
    assert [row[0] for row in rows] == ["Drafts/quarterly.pdf"], rows
    if bundle:
        assert compare("zipmarmalade", under="Reports", extension="zip") == []
        members = compare("nestedviolet", under="Reports", extension="zip")
        assert len(members) == 1 and members[0][0] == "Reports/outer.zip", members
        assert "inner.zip" in members[0][2] and "changed/entry.txt" in members[0][2], members
    if joint:
        rows = compare("train station", under="Reports", extension="txt", cpu=True)
        assert any(row[0] == "Reports/travel.txt" and "direct trains to Madrid" in row[3]
                   for row in rows), rows
        assert all("direct trains to Berlin" not in row[3] for row in rows), rows
    assert not list(fixture.models.iterdir()), list(fixture.models.iterdir())
    stores = {child.name for child in profile.iterdir()} if profile.exists() else set()
    assert stores == ({"recoll", "semantic"} if joint else {"recoll"} if bundle else set()), stores
    assert {path.name for path in root.iterdir()} == {"Reports", "Drafts"}
    print("phase=shared-profile-update-and-restart", flush=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("case", choices=("script-contract", "cancellation", "absent-providers",
                                         "parity-portable", "parity-recoll", "parity-cpu", "semantic-exclusions"))
    parser.add_argument("--cmake", required=True)
    parser.add_argument("--build", required=True)
    parser.add_argument("--config", required=True)
    parser.add_argument("--bindir", required=True)
    parser.add_argument("--datadir", required=True)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--sdk-reference")
    parser.add_argument("--recoll-bundle")
    parser.add_argument("--onnx-runtime")
    parser.add_argument("--model-dir")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="cli-test-", dir=args.build) as temp:
        base = Path(temp)
        staged = base / "staging"
        installed = base / "relocated app répertoire"
        command = [args.cmake, "--install", args.build, "--prefix", staged]
        if args.config:
            command += ["--config", args.config]
        subprocess.run(command, check=True, timeout=30)
        shutil.move(staged, installed)
        notices = installed / args.datadir / "planb-search" / "libffssw"
        assert (notices / "LICENSE").is_file() and (notices / "NOTICE").is_file(), notices
        ai_notices = installed / args.datadir / "planb-ai-sdk"
        assert (ai_notices / "LICENSE").is_file() and (ai_notices / "NOTICE").is_file(), ai_notices
        assert not (installed / "include").exists(), installed
        assert not list(installed.rglob("*Targets.cmake")), installed
        fixture = Fixture(base, installed / args.bindir / args.exe)
        if args.case.startswith("parity-"):
            parity(fixture, args)
            return
        case = {
            "script-contract": script_contract,
            "cancellation": cancellation,
            "absent-providers": absent_providers,
            "semantic-exclusions": lambda fixture: semantic_exclusions(fixture, args),
        }[args.case]
        case(fixture)


if __name__ == "__main__":
    main()
