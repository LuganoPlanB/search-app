# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Exercise the SDK and compare typed fields with the relocated recollq CLI."""

import base64
from collections import Counter, defaultdict
import os
from pathlib import Path
import shutil
import subprocess
import sys
from zipfile import ZipFile


def multipage_pdf():
    objects = [
        b"<< /Type /Catalog /Pages 2 0 R >>",
        b"<< /Type /Pages /Kids [4 0 R 6 0 R 8 0 R] /Count 3 >>",
        b"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
    ]
    pages = (
        [b"firstpagejasper", b"The curator describes how the collection was assembled.",
         b"An inventory records the maker and date of each piece."],
        [b"A study of pigments in historic illustrations",
         b"Conservators examine the condition of a collection before selecting material.",
         b"Their report describes the surface, backing, and earlier repairs in detail.",
         b"Several paper samples were compared under the same lighting conditions.",
         b"The treatment notes identify multipagecinnabar in a red painted border.",
         b"Images taken after treatment record the original colors for future use.",
         b"The laboratory retains a portion of each sample for independent study."],
        [b"lastpagesardonyx", b"The appendix gives additional sources for the study.",
         b"Record updates are published with the supporting photographs."],
    )
    for lines in pages:
        stream_id = len(objects) + 2
        objects.append(b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 612 792] "
                       b"/Resources << /Font << /F1 3 0 R >> >> /Contents %d 0 R >>" % stream_id)
        text = b"BT /F1 12 Tf 16 TL 60 730 Td (%s) Tj ET" % b") Tj T* (".join(lines)
        objects.append(b"<< /Length %d >>\nstream\n%s\nendstream" % (len(text), text))
    pdf = bytearray(b"%PDF-1.4\n")
    offsets = []
    for index, obj in enumerate(objects, 1):
        offsets.append(len(pdf))
        pdf.extend(b"%d 0 obj\n%s\nendobj\n" % (index, obj))
    xref = len(pdf)
    size = len(objects) + 1
    pdf.extend(b"xref\n0 %d\n0000000000 65535 f \n" % size)
    for offset in offsets:
        pdf.extend(b"%010d 00000 n \n" % offset)
    pdf.extend(b"trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%d\n%%%%EOF\n" % (size, xref))
    return pdf


def prepare(root, package):
    docs = root / "documents"
    for subdir in ("one", "two"):
        (docs / subdir).mkdir(parents=True)
    texts = {
        "one/same.txt": "cardinalquartz lark quokka <caption> & content\n",
        "two/same.txt": "cardinalquartz lark red quokka\n",
        "caf\u00e9.txt": "caf\u00e9raindrop unicode fixture\n",
        "unselected.txt": "cardinalquartz unselectedmarigold\n",
        "metadata.html": "<html><head><title>titlecitrine</title></head><body>stone</body></html>",
    }
    for name, text in texts.items():
        (docs / name).write_text(text, encoding="utf-8")
    fixtures = package / "Share" / "capabilities" / "fixtures"
    shutil.copyfile(fixtures / "text.pdf", docs / "text.pdf")
    (docs / "three pages.pdf").write_bytes(multipage_pdf())
    with ZipFile(docs / "outer.zip", "w") as archive:
        archive.write(fixtures / "archive.zip", "inner.zip")


def direct_hits(root, package, expression, literal, location):
    profile = root / "retrieval profile"
    system_root = Path(os.environ["SystemRoot"])
    env = {
        "SystemRoot": str(system_root),
        "WINDIR": str(system_root),
        "PATH": os.pathsep.join(map(str, (package, system_root / "System32"))),
        "HOME": str(profile / "home"),
        "USERPROFILE": str(profile / "home"),
        "APPDATA": str(profile / "appdata"),
        "LOCALAPPDATA": str(profile / "appdata"),
        "TEMP": str(profile / "temp"),
        "TMP": str(profile / "temp"),
    }
    fields = [b"url", b"ipath", b"mtype", b"title", b"filename"]
    emitted = [*fields, b"abstract"]
    args = [package / "recollq.exe", "-c", profile, "-E", "-n", "0", "-s", "",
            "-F", " ".join(field.decode("ascii") for field in emitted), "-N", location, "1"]
    if literal:
        args.append("-a")
    result = subprocess.run([*args, "--", expression], cwd=root / "void", env=env,
                            capture_output=True, timeout=30)
    if result.returncode:
        raise ValueError(f"recollq failed for {expression!r}: {result.stderr[:500]!r}")
    output = result.stdout.splitlines()
    if len(output) < 2 or not output[0].startswith(b"Recoll query: "):
        raise ValueError(f"unexpected direct CLI output for {expression!r}")
    rows = []
    for raw in output[2:]:
        tokens = raw.split()
        if len(tokens) % 2:
            raise ValueError(f"unpaired direct CLI fields: {raw!r}")
        row = {tag: base64.b64decode(value, validate=True).decode("utf-8")
               for tag, value in zip(tokens[::2], tokens[1::2])}
        prefix, separator, _ = row.get(b"abstract", "").partition(" : ")
        number = max(0, int(prefix)) if separator else 0
        rows.append((*[row.get(field, "") for field in fields], str(number)))
    if output[1] != f"{len(rows)} results".encode("ascii"):
        raise ValueError(f"inconsistent direct CLI result count: {output[1]!r}")
    return Counter(rows)


def semantic_from_recoll(root, sdk_test, runtime, e5):
    """Feed stored Recoll text through the same C ABI used by SDK clients."""
    import ctypes as c
    os.environ["RECOLL_DATADIR"] = str(root / "relocated bundle" / "Share")
    from recoll import recoll

    class Status(c.Structure):
        _fields_ = [("code", c.c_int32), ("domain", c.c_uint32), ("detail", c.c_int32),
                    ("reserved", c.c_uint32)]

    class View(c.Structure):
        _fields_ = [("data", c.c_char_p), ("bytes", c.c_size_t)]

        @classmethod
        def encode(cls, value):
            data = value.encode("utf-8")
            return cls(data, len(data))

        def read(self):
            return self.data[:self.bytes] if self.bytes else b""

    class Source(c.Structure):
        _fields_ = [(name, View) for name in ("path", "member", "revision")]

    class Document(c.Structure):
        _fields_ = [("source", Source), ("text", View)]

    class Model(c.Structure):
        _fields_ = [("size", c.c_uint32), ("variant", c.c_int32), ("runtime", c.c_char_p),
                    ("directory", c.c_char_p)]

    Access = c.CFUNCTYPE(c.c_int, c.c_void_p, c.POINTER(Source))

    class Options(c.Structure):
        _fields_ = [("size", c.c_uint32), ("reserved", c.c_uint32), ("directory", c.c_char_p),
                    ("quota", c.c_uint64), ("access", Access), ("context", c.c_void_p),
                    ("model", c.POINTER(Model))]

    class RefreshInfo(c.Structure):
        _fields_ = [("size", c.c_uint32), ("reserved", c.c_uint32),
                    *[(name, c.c_uint64) for name in ("reused", "embedded", "documents", "passages", "disk")]]

    class Hit(c.Structure):
        _fields_ = [("size", c.c_uint32), ("similarity", c.c_float), ("source", Source),
                    ("start", c.c_uint64), ("passage", View)]

    def checked(status):
        if status.code:
            raise RuntimeError(f"semantic SDK status {status.code}/{status.domain}/{status.detail}")

    # These are known unique terms only for selecting test inputs. The SDK
    # query below runs entirely on separately indexed, full stored text.
    db = recoll.connect(confdir=str(root / "retrieval profile"))
    query = db.query()
    permitted = {}
    documents = []
    for term in ("multipagecinnabar", "pdfattachocelot", "zipmarmalade"):
        query.execute(term, stemming=0, fetchtext=True)
        row = query.fetchone()
        if not row or term not in row.text or query.fetchone():
            raise RuntimeError(f"Recoll did not return unique stored text for {term}")
        local = row.url.removeprefix("file://")
        if local.startswith("/") and local[2:3] == ":":
            local = local[1:]
        path = str(Path(local).resolve())
        if not Path(path).is_relative_to(root / "documents"):
            raise RuntimeError("unexpected path in pinned Recoll fixture")
        source = Source(View.encode(path), View.encode(row.ipath or ""), View.encode("fixture-v1"))
        documents.append(Document(source, View.encode(row.text)))
        permitted[source.path.read(), source.member.read()] = row.text.encode("utf-8")

    with os.add_dll_directory(str(sdk_test.parent)):
        sdk = c.CDLL(str(sdk_test.with_name("planb-search.dll")))
    handle = c.c_void_p()
    results = c.c_void_p()
    sdk.planb_search_semantic_open.argtypes = [c.POINTER(Options), c.c_void_p, c.POINTER(c.c_void_p)]
    sdk.planb_search_semantic_refresh.argtypes = [c.c_void_p, c.POINTER(Document), c.c_size_t,
                                                 c.c_void_p, c.c_void_p, c.c_void_p, c.c_void_p,
                                                 c.POINTER(RefreshInfo)]
    sdk.planb_search_semantic_query.argtypes = [c.c_void_p, View, c.c_uint32, c.c_void_p, c.POINTER(c.c_void_p)]
    sdk.planb_search_semantic_results_hit.argtypes = [c.c_void_p, c.c_size_t, c.POINTER(Hit)]
    sdk.planb_search_semantic_results_count.argtypes = [c.c_void_p]
    sdk.planb_search_semantic_results_count.restype = c.c_size_t
    sdk.planb_search_semantic_release.argtypes = [c.c_void_p]
    sdk.planb_search_semantic_release.restype = None
    sdk.planb_search_semantic_results_release.argtypes = [c.c_void_p]
    sdk.planb_search_semantic_results_release.restype = None
    for name in ("open", "refresh", "query", "results_hit"):
        getattr(sdk, "planb_search_semantic_" + name).restype = Status
    data = (Document * len(documents))(*documents)
    access = Access(lambda _, source: (source.contents.path.read(), source.contents.member.read()) in permitted)
    model = Model(c.sizeof(Model), 0, runtime.encode("utf-8"), e5.encode("utf-8"))
    options = Options(c.sizeof(Options), 0, str(root / "semantic profile").encode("utf-8"),
                      1024 * 1024, access, None, c.pointer(model))
    checked(sdk.planb_search_semantic_open(c.byref(options), None, c.byref(handle)))
    try:
        info = RefreshInfo(c.sizeof(RefreshInfo))
        checked(sdk.planb_search_semantic_refresh(handle, data, len(data), None, None, None, None, c.byref(info)))
        if info.documents != len(data) or info.embedded < len(data):
            raise RuntimeError("incomplete Recoll semantic refresh")
        checked(sdk.planb_search_semantic_query(handle, View.encode("archival conservation report"),
                                                64, None, c.byref(results)))
        seen = set()
        count = sdk.planb_search_semantic_results_count(results)
        for i in range(count):
            hit = Hit(c.sizeof(Hit))
            checked(sdk.planb_search_semantic_results_hit(results, i, c.byref(hit)))
            key = hit.source.path.read(), hit.source.member.read()
            if permitted[key][hit.start:hit.start + hit.passage.bytes] != hit.passage.read():
                raise RuntimeError("semantic hit is not a slice of the backend's stored document")
            seen.add(key)
        if seen != set(permitted) or count != info.passages:
            raise RuntimeError("semantic hit coverage lost Recoll outer/member identity")
        print(f"Recoll stored-text PDF and nested-member offsets {count}/{info.passages}, profiles isolated")
    finally:
        sdk.planb_search_semantic_results_release(results)
        sdk.planb_search_semantic_release(handle)


def main(root, sdk_test, cpu_inputs):
    package = root / "relocated bundle"
    prepare(root, package)
    subprocess.run([sdk_test, "retrieval", root], check=True, timeout=85)
    sdk_hits = defaultdict(Counter)
    for row in (root / "sdk rows.tsv").read_text(encoding="utf-8").splitlines():
        label, *fields = row.split("\t")
        if len(fields) != 6:
            raise ValueError(f"unexpected SDK comparison fields for {label!r}")
        sdk_hits[label][tuple(fields)] += 1
    cases = {
        "duplicates": ("cardinalquartz", True),
        "unicode": ("caf\u00e9raindrop", True),
        "literal-quotes": ("lark quokka", True),
        "raw-quotes": ('"lark quokka"', False),
        "metadata": ("title:titlecitrine", False),
        "attachment": ("pdfattachocelot", True),
        "pdf-body": ("pdfbodylantern", True),
        "pdf-page": ("multipagecinnabar", True),
        "pdf-line": ("multipagecinnabar", True),
        "nested": ("zipmarmalade", True),
    }
    if sdk_hits.keys() != cases.keys():
        raise ValueError("missing SDK comparison case")
    for label, (expression, literal) in cases.items():
        expected = direct_hits(root, package, expression, literal, "-g" if label == "pdf-line" else "-p")
        if sdk_hits[label] != expected:
            raise ValueError(f"{label}: SDK {sdk_hits[label]!r} differs from recollq {expected!r}")
        print(f"{label}: {expected.total()} typed hits match direct Recoll")
    if len(cpu_inputs) == 2 and all(cpu_inputs):
        semantic_from_recoll(root, sdk_test, *cpu_inputs)


if __name__ == "__main__":
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve(), sys.argv[3:])
