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


def main(root, sdk_test):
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


if __name__ == "__main__":
    main(Path(sys.argv[1]), Path(sys.argv[2]))
