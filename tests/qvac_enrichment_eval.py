# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import time

parser = argparse.ArgumentParser(description="Run local QVAC vision and summary evaluation samples")
parser.add_argument("--models", type=Path, required=True)
parser.add_argument("--llama-bin", type=Path, required=True)
text_model = parser.add_mutually_exclusive_group(required=True)
text_model.add_argument("--botpsy", type=Path)
text_model.add_argument("--alternative-text", type=Path)
parser.add_argument("--vision-model", type=Path)
parser.add_argument("--vision-projector", type=Path)
parser.add_argument("--font", type=Path, default=Path("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"))
parser.add_argument("--output", type=Path, required=True)
args = parser.parse_args()
fixture = Path(__file__).with_name("fixtures") / "qvac-enrichment.json"
data = json.loads(fixture.read_text(encoding="utf-8"))
output = args.output.resolve()
output.mkdir(parents=True, exist_ok=True)
inputs = args.models.resolve()
bin_dir = args.llama_bin.resolve()
common = ["--device", "none", "-ngl", "0", "-t", "4", "-tb", "4", "-c", "2048",
          "--temp", "0", "-s", "41", "-n", "64", "--no-warmup"]
font = args.font.resolve()
vision_model = args.vision_model or inputs / "vision-VisionPsy2-490M-q4_k_m-imat.gguf"
projector = args.vision_projector or inputs / "vision-mmproj-VisionPsy2-490M-q8.gguf"

def run(label, command):
    start_utc = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    start = time.monotonic()
    with (output / (label + ".stdout")).open("wb") as out, (output / (label + ".stderr")).open("wb") as err:
        proc = subprocess.Popen([str(arg) for arg in command], stdin=subprocess.DEVNULL, stdout=out, stderr=err)
        _, status, usage = os.wait4(proc.pid, 0)
        proc.returncode = os.waitstatus_to_exitcode(status)
    print(json.dumps({"id": label, "command": list(map(str, command)), "exit": proc.returncode,
                      "elapsed_s": round(time.monotonic() - start, 3), "peak_rss_kib": usage.ru_maxrss,
                      "start_utc": start_utc,
                      "completed_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}), flush=True)
    return proc.returncode == 0

def generate(label, model, instruction, content, close_thinking=False):
    filename = output / (label + ".prompt")
    prompt = (f"<|im_start|>system\n{instruction}<|im_end|>\n"
              f"<|im_start|>user\n{content}<|im_end|>\n<|im_start|>assistant\n")
    if close_thinking:
        prompt += "<think>\n\n</think>\n\n"
    filename.write_text(prompt, encoding="utf-8")
    return run(label, [bin_dir / "llama-completion", *common, "--no-conversation", "--no-display-prompt",
                       "-m", model.resolve(), "-f", filename])


passed = True
for image in data["images"]:
    name = image["id"]
    filename = output / (name + ".png")
    draw = (f"drawbox={image['box']}:color={image['color']}:t=fill,"
            f"drawtext=fontfile={font}:text={image['label']}:fontsize=46:fontcolor=black:x=20:y={image['label_y']}")
    if not run("image-" + name, ["ffmpeg", "-y", "-hide_banner", "-loglevel", "error", "-f", "lavfi",
                                 "-i", "color=c=white:s=480x300:d=1", "-vf", draw, "-vframes", "1",
                                 "-threads", "1", filename]):
        passed = False
        continue
    passed &= run("vision-" + name, [bin_dir / "llama-mtmd-cli", *common, "--no-mmproj-offload",
                  "-m", vision_model.resolve(), "--mmproj", projector.resolve(), "--image", filename,
                  "-p", "In one short sentence describe the colored shape and its position relative to the label."])
if args.alternative_text:
    for translation in data["translations"]:
        passed &= generate("translation-" + translation["id"], args.alternative_text,
                           "Translate this search query to English. Preserve the exact names, "
                           "identifiers and exclusions. Return only the translation.", translation["query"])

instruction = ("Answer with one short sentence using only the supplied passages. "
               "Cite each fact immediately with [P1] or [P2]. If evidence is insufficient say unknown "
               "and cite the source describing that gap.")
for summary in data["summaries"]:
    passages = "\n".join(f"[{p['id']}] {p['text']}" for p in summary["passages"])
    passed &= generate("summary-" + summary["id"], args.alternative_text or args.botpsy,
                       instruction, f"{passages}\nQuestion: {summary['question']}",
                       close_thinking=args.botpsy is not None)
sys.exit(0 if passed else 1)
