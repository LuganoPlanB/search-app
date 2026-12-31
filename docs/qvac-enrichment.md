# QVAC enrichment evaluation

Keep all three enrichment candidates deferred for product delivery. The
Linux CPU samples exercised real local inference against the
[fixed synthetic fixtures](../tests/fixtures/qvac-enrichment.json).
Translation altered search intent, image descriptions omitted required
details, and the summaries lacked usable citations. The follow-up
comparison found a stronger vision candidate and a stronger translation
candidate for further evaluation. These small samples establish only the
observed behavior and resource use.

| Candidate | Decision | Qualification required before exposure |
|---|---|---|
| TranslatePsy-EuroNano | Defer translated search suggestions. Preserve the submitted query and its existing literal and typed-filter paths. | Qualify the current QVAC/Bergamot runtime on the target architectures. Test exact identifiers, quoted text and negation across each enabled language and direction. Keep any later translation as a visible, optional suggestion. |
| VisionPsy2-490M | Defer generated descriptions for display and indexing. | Qualify image descriptions alongside OCR on representative scans, diagrams and photographs. Keep OCR, the original image, and any later description separately attributable. |
| Evidence-linked summaries | Defer generated answers. Keep source passages and their existing offsets as evidence. | Require each claim to match the cited accessible passage. Test contradictions, superseded passages, missing evidence and permission changes before exposing summaries. |
| TranscribePsy2 | Defer assessment and any Whisper replacement to the Transcribe project. | The search project continues to use the Transcribe CLI boundary. No speech comparison ran here. |

## Baseline samples

The host was Linux x86-64 on an AMD Ryzen 7 PRO 8700GE. The llama.cpp
development binaries used Release builds, AVX2, four CPU threads and greedy
decoding. Baseline runs launched a fresh inference process for each image
or summary. EuroNano translation and Tesseract OCR each reused a single
local Wasm session. Their first and subsequent samples have different
setup costs. RSS is
the process high-water mark, including runtime and model loading.
Stored artifact size is measured separately.

| Case | CPU sample | Result |
|---|---|---|
| German → English | 322.48 ms cold | Kept AX-42. Dropped Orion-7 and the exclusion. |
| French → English | 28.92 ms warm | Kept both entities. Turned the exclusion of Delta-09 into inclusion. |
| Italian → English | 25.70 ms warm | Kept B-03. Dropped Nord-17 and the exclusion. |
| Ticket image | 0.850 s vision, 43 ms OCR | Vision gave the red rectangle, omitting that it was above the label. OCR returned AX-42 exactly. |
| Sign image | 1.040 s vision, 32 ms OCR | Vision gave the square and its position, omitting its blue color. OCR returned DELTA-09 with extra marks. |
| Workshop tracking | 1.114 s | Preserved the time and uncertain room assignment with zero source citations. |
| Revised delivery date | 1.062 s | Cited the superseding passage and omitted its 9 March value. |
| Missing approver | 1.015 s | Abstained with zero source citations. |

Translation passed the combined entity and negation check in 0/3 cases.
This result applies to the tested EuroNano Base INTGEMM and BrowserMT
Wasm pairing. Testing the native QVAC engine and the FP32 reference
would help distinguish model behavior from runtime effects. Other
published languages, reverse translation, pivoting, Tiny and BaseMemory
are untested.

The VisionPsy2-490M baseline passed all requested attributes in 0/2
images. Tesseract with English `tessdata_fast` recognized both short
identifiers and returned one exact clean line. The comparison below
covers VisionPsy2-850M and English `tessdata_best`. Other OCR languages,
other vision quantizations, multi-image context and real document
images remain untested. The vision score is independent of OCR.

The BotPsy baseline passed the joint claim-and-citation criterion in
0/3 cases. The comparison below covers Qwen2.5 on the same passages.
Additional summarizers, long or multilingual passages, retrieval of
passage candidates and live access changes remain untested.

All samples used local data and runtimes. Future evaluations should
preserve the same local-only boundary and require consent before
keeping any private query, image, passage or response in diagnostic
logs. Windows x64, Windows ARM64 and accelerated execution are untested.

## Alternatives on the same fixtures

The comparison reused identical query and passage text, identical
rendered PNG bytes, and the same quality criteria. All alternatives
were publisher-provided ready-to-run files. Translation and summaries
used one cold process per Qwen prompt. Vision used one cold process
per image. OCR reused a session for each pair.

| Feature | Original result | Alternative result | CPU elapsed and peak RSS |
|---|---|---|---|
| Translation | EuroNano Base preserved both identifiers and the exclusion in 0/3 cases. | Qwen2.5 1.5B Instruct preserved both identifiers and the exclusion in 3/3. Only Italian preserved the full intended search. German changed drafts to proposals and French left the folder type ambiguous as “dossier.” | EuroNano CPU Wasm 25.39–335.09 ms (599,236 KiB). Qwen CPU GGUF 1.167–1.224 s (1,826,800 KiB). |
| Image description | VisionPsy2-490M described every requested attribute in 0/2 cases. | VisionPsy2-850M described every requested attribute in 2/2 cases, including the red rectangle above AX-42 and the blue square to the right of DELTA-09. | 490M 0.892–0.927 s (718,380 KiB). 850M 1.504–1.660 s (1,135,596 KiB). |
| OCR | Tesseract `tessdata_fast` recognized both identifiers and produced one exact line. | Tesseract `tessdata_best` also produced one exact line. Its sign result added “BB,” where the fast data added “\|\|.” | Fast 32.52–44.12 ms (128,128 KiB). Best 64.16–80.43 ms (169,488 KiB). |
| Evidence-linked summaries | BotPsy met the claim-and-citation criterion in 0/3 cases. | Qwen2.5 preserved the time and uncertain room, gave 9 March, and abstained for the unknown approver. It supplied zero passage citations, so 0/3 met the same criterion. | BotPsy 0.980–1.232 s (913,660 KiB). Qwen 1.413–1.493 s (1,835,096 KiB). |

### L13 CLI and L14 desktop configuration

Make each feature opt-in and keep it off until a compatible publisher
artifact is qualified on the user's target. Once enabled, automatic
selection should rank locally available, verified, ready-to-run artifacts
by measured quality for that feature, then by lower latency and lower
peak memory. Offer explicit overrides among supported, qualified
artifacts. Keep the user's CPU or ONNX provider choice in force when
checking compatibility. If no eligible artifact is available, keep
that feature off and report the reason. Acquisition requires separate,
explicit user consent through the model storage API.

| Feature | Proposed default and future override |
|---|---|
| Translation | Off. Keep explicit literal and structured queries as the default. After native qualification, make Qwen2.5 a separately selectable preview candidate that leaves original terms and exclusions visible. |
| Image descriptions | Off. Evaluate VisionPsy2-850M first if the host can support the model and memory footprint. Keep its description linked to the image and separate from OCR text. |
| OCR | Retain fast English data as the evaluation baseline. Leave automatic OCR indexing disabled pending native and multilingual qualification. Put the best data behind an explicit evaluation choice. |
| Summaries | Off. Display retrieved passages with their source references. Consider a generated answer only after qualifying claim-to-citation validation. |

The alternatives remain in the evaluation harness pending representative
native Windows workloads. The Qwen2.5 comparison uses a published
text-generation GGUF, independent of the L9 ONNX research graphs.

## Runtime and rights

| Candidate | Pinned local inputs | Footprint and rights |
|---|---|---|
| Translation | [qvac/TranslatePsy-EuroNano](https://huggingface.co/qvac/TranslatePsy-EuroNano/tree/3a5e1e4e2f7001ff5cfd79785bef03cf19281b73) `xx-en/Base/intgemm` on [BrowserMT Bergamot Wasm 0.4.9](https://www.npmjs.com/package/@browsermt/bergamot-translator/v/0.4.9) and Node 24.23.0. [QVAC's native Bergamot engine](https://docs.qvac.tether.io/ecosystem/addons/translation-nmtcpp/) is a separate qualification target. | 44,631,555 model bytes including vocabulary and shortlist, 5,174,294 Wasm bytes and 598,132 KiB peak RSS. Publisher tags the model Apache 2.0 with attributions. BrowserMT tags the engine MPL 2.0. |
| Vision | [VisionPsy2-490M-GGUF](https://huggingface.co/qvac/VisionPsy2-490M-GGUF/tree/6cf5815fe06c87445e4870523d0d27b4225416c9) Q4_K_M importance-matrix LM and Q8 vision projector on [llama.cpp b12169](https://github.com/ggml-org/llama.cpp/releases/tag/b12169), commit `3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7`, with mtmd. | 357,885,536 model and projector bytes, 14,477,432 local CLI bytes and up to 716,796 KiB peak RSS. Publisher tags weights Apache 2.0 with attributions. llama.cpp uses MIT. |
| OCR baseline | [Tesseract.js Core 5.1.1](https://www.npmjs.com/package/tesseract.js-core/v/5.1.1) LSTM Wasm, [English tessdata_fast](https://github.com/tesseract-ocr/tessdata_fast/tree/65727574dfcd264acbb0c3e07860e4e9e9b22185), Node 24.23.0. | 4,113,088 trained-data bytes, 3,938,277 embedded Wasm/JS bytes and up to 130,892 KiB peak RSS. Both carry Apache 2.0 notices. |
| Summaries | [BotPsy 0.8B Q4_K_M](command-filters.md) and the llama.cpp b12169 `llama-completion` development binary. | 529,296,960 model bytes, 12,523,032 local CLI bytes and up to 911,964 KiB peak RSS. The BotPsy model card supplies Apache 2.0 terms and attributions. |
| Translation and summary alternative | [Qwen2.5-1.5B-Instruct-GGUF](https://huggingface.co/Qwen/Qwen2.5-1.5B-Instruct-GGUF/tree/91cad51170dc346986eccefdc2dd33a9da36ead9), Q4_K_M, with the same llama.cpp b12169 completion CLI. | 1,117,320,736 model bytes. Publisher supplies Apache 2.0 terms. |
| Vision alternative | [VisionPsy2-850M-GGUF](https://huggingface.co/qvac/VisionPsy2-850M-GGUF/tree/b5bc085688ccfa7000829ebfdc23dee970940b05), Q4_K_M importance-matrix LM and Q8 vision projector, with the same mtmd CLI. | 577,305,408 combined model/projector bytes. Publisher tags weights Apache 2.0 and supplies attributions. |
| OCR alternative | [English tessdata_best 4.1.0](https://github.com/tesseract-ocr/tessdata_best/tree/e2aad9b983032bb1beff9133104a67cdbb87ca4d) with the same Tesseract LSTM Wasm. | 15,400,601 trained-data bytes. The data repository supplies Apache 2.0 terms. |

Model and runtime artifacts are development inputs kept outside SDK
packaging. Retain the full upstream notices with any future approved
distribution. Upstream describes the separate speech candidate in its
[TranscribePsy2 release](https://huggingface.co/blog/qvac/transcribepsy2).

## Reproduce the samples

Use the pinned llama.cpp source from the [BotPsy record](command-filters.md).
The reference configuration was a standalone Ninja Release build with
`GGML_NATIVE=OFF`, `GGML_OPENMP=OFF`, `BUILD_SHARED_LIBS=OFF`,
`LLAMA_OPENSSL=OFF`, `LLAMA_BUILD_COMMON=ON`, `LLAMA_BUILD_TOOLS=ON`,
`LLAMA_BUILD_MTMD=ON`, and the server, app, examples, tests, Connect and
LLGuidance disabled. Build only `llama-mtmd-cli` and `llama-completion`.
The harness renders two text-and-shape PNGs using FFmpeg 7.1.5 and
DejaVu Sans Mono. It captures each command, wall time, peak RSS, exit status
and raw response.

Provide a local development input directory with these paths. Each
checksum is SHA-256 unless marked SHA-512.

| Input path | Checksum |
|---|---|
| `vision-VisionPsy2-490M-q4_k_m-imat.gguf` | `4a4e4740e1867d54acaa0d1a2eb189c08e30e1a63a29ee93cd4e0da9116595be` |
| `vision-mmproj-VisionPsy2-490M-q8.gguf` | `fc5ef34ef2f6d5f87aa6876f678db20d1c49c2eaa3cd59a9e860309a4870a622` |
| `translation-model/model.intgemm.alphas.bin` | `50f86c092f4c55055eab7c9052e3c952d38ef601d906d375e6245c0ba129fc2b` |
| `translation-model/vocab.spm` | `772276ad54e95628b7ded9a835b6a9eaf08e76b8e754bc57b99bf1cd3d99c138` |
| `translation-model/lex.50.50.xxen.s2t.bin` | `28d640429f5aa836ab0a527959476e0333dbe02dcac4f8dfe883c277bdeb7e65` |
| `eng.traineddata` | `7d4322bd2a7749724879683fc3912cb542f19906c83bcc1a52132556427170b2` |
| Bergamot archive, extract into `translation-runtime/` | SHA-512 `6cdbae0b033f267b0861008a5dc60a153e10739bcb32807c35bbf3f1178882cef1cde6caf126be47c8842bc98bbcd05efd6699eb3acf69442294bb114ff79af1` |
| Tesseract.js Core archive, extract into `ocr-runtime/` | SHA-512 `297ddb61253988670ed5725af9018f6e2f998e8daaaba78184d8d2191e44e6ad09b739288a924a394403ee987c905cad78211f110d266962eef0c097b6f5f9b9` |
| `qwen2.5-1.5b-instruct-q4_k_m.gguf` | `6a1a2eb6d15622bf3c96857206351ba97e1af16c30d7a74ee38970e434e9407e` |
| `VisionPsy2-850M-q4_k_m-imat.gguf` | `099b4eb34a15721bcc30f0213b8e46de86b2a7a4408b9d3c27cb1770233b4c46` |
| `mmproj-VisionPsy2-850M-q8.gguf` | `fb80f1cd24bc14b359cc19e5507bcd27b002b52bf82efe9e2810fed435cbc5d8` |
| `eng-best.traineddata` | `8280aed0782fe27257a68ea10fe7ef324ca0f8d85bd2fd145d1c2b560bcb66ba` |

For Node, copy the unmodified
`translation-runtime/package/worker/translator-worker.js` to a
`translator-worker.cjs` sibling. The wrapper reads model files directly
and uses the prebuilt Wasm package with its generic CPU kernel.
Run from the repository root with the local input and output directories,
the absolute BotPsy fixture path, and the absolute llama.cpp `bin` path.

```sh
python3 tests/qvac_enrichment_eval.py --models "$inputs" --llama-bin "$llama_bin" \
  --botpsy "$botpsy_model" --output "$samples"
node tests/qvac_enrichment_wasm.mjs translate "$inputs" "$samples"
node tests/qvac_enrichment_wasm.mjs ocr "$inputs" "$samples"
```

Keep the alternative weights and outputs in separate local directories.

```sh
python3 tests/qvac_enrichment_eval.py --models "$inputs" --llama-bin "$llama_bin" \
  --alternative-text "$alternative/qwen2.5-1.5b-instruct-q4_k_m.gguf" \
  --vision-model "$alternative/VisionPsy2-850M-q4_k_m-imat.gguf" \
  --vision-projector "$alternative/mmproj-VisionPsy2-850M-q8.gguf" --output "$comparison"
node tests/qvac_enrichment_wasm.mjs ocr "$inputs" "$comparison" "$alternative/eng-best.traineddata"
cmp "$samples/ticket.png" "$comparison/ticket.png"
cmp "$samples/sign.png" "$comparison/sign.png"
```

Compare generated text to the fixture's exact identifiers, intended
polarity, geometric attributes and source IDs. A zero runtime exit
certifies execution. Qualification depends on the manual result checks
listed above.
