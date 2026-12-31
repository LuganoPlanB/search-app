# Optional BotPsy query filters

The `<planb/commands.h>` C API prepares an optional search interpretation.
It uses the verified local model registry or an explicit absolute, UTF-8 model
path. A null parser returns the unchanged request as a literal fallback. A
build without the GGUF backend returns `PLANB_LLM_PROVIDER_UNAVAILABLE` from
parser open. Build and runtime use local inputs. The backend is CPU-only,
independent of ONNX provider selection.

## Supported requests

The v1 grammar recognizes the following forms in four locales. Each supports
an extension followed by an optional quoted root-relative folder and an
optional inclusive date bound. For less common extensions, include a leading
dot to identify the extension explicitly. The spelling and case of quoted
folders are preserved.

| Locale | File form | Folder clause | Date clause |
|---|---|---|---|
| `en-US` | `Find PDF files` | `under "Reports"` | `modified since` or `modified through` |
| `de-DE` | `Finde PDF-Dateien` | `unter "Berichte"` | `geändert seit` or `geändert bis` |
| `fr-FR` | `Trouve les fichiers PDF` | `sous "Rapports"` | `modifiés depuis` or `modifiés jusqu'au` |
| `it-IT` | `Trova i file PDF` | `in "Rapporti"` | `modificati dal` or `modificati fino al` |

Supply a local reference date in ISO format and a zone of `UTC` or a signed
numeric offset. Date clauses use ISO dates, unambiguous locale-ordered slash
dates, or the locale's word for today or yesterday. A nonzero offset requires
clarification for a date clause because the search SDK uses UTC day bounds.
Ambiguous dates, unsupported fields, exclusions, unrecognized text and
additional intents request clarification and retain the whole original string.

The input guard recognizes the entire request, validates its fields, and
supplies the allowed predicate set to the inference grammar. The model
chooses a canonical filter object or clarification. The SDK compares the
complete response to the validated object before exposing conditions. Model
execution receives only the explicitly submitted query and its date context.
There is no document input, tool dispatch or execution capability.

Run parser calls off the typing path. For `READY`, map each field/value view
into `planb_search_predicate`, use `PLANB_SEARCH_PREDICATE_PROPOSED` and
`PLANB_SEARCH_DATE_ISO`, and pass it to
`planb_search_predicates_prepare`. Display the SDK preview to the user before
opening a query against their existing authorized roots. Keep the proposal
alive through preparation. For `CLARIFY`, obtain user input before retrying.
For `LITERAL_FALLBACK`, the empty set and exact original literal can be
passed to the same SDK preparation API. The SDK then enforces its existing
literal fallback and root admission rules. Cancellation returns
`PLANB_LLM_CANCELLED` and a null proposal.

## App deployment

The app and SDK consume verified, ready-to-run upstream model files.
The deployment set uses published ONNX artifacts for E5 embeddings and
mMARCO MiniLM reranking and the published BotPsy GGUF for query filters.
Resolve them through the local registry or an explicit local path. Users
can also authorize acquisition from the pinned upstream repositories
through the [model storage API](model-storage.md).

Building llama.cpp compiles the optional CPU inference library that
loads the supplied GGUF. App and SDK builds, tests and packaging need
no model export or model compilation pipeline, hosted model, or
inference server. The L9 Qwen graph exports are research candidates
for accelerator qualification and stay outside deployment.

## Pinned development artifacts

Provide the archives and fixture explicitly. Neither CMake nor inference
downloads dependencies or models.

| Artifact | Revision | SHA-256 |
|---|---|---|
| [llama.cpp source archive](https://codeload.github.com/ggml-org/llama.cpp/tar.gz/3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7) | [b12169](https://github.com/ggml-org/llama.cpp/releases/tag/b12169), `3ed7284f2d9e22b2d1a7d05c1416c00c5a9f0bc7` | `fd8177ae66451a6d10b4e37c3b96471728244bfc3485174c3bf08e2c6759520a` |
| [BotPsy 0.8B Q4_K_M importance-matrix GGUF](https://huggingface.co/qvac/BotPsy-0.8B-GGUFs/blob/17bb36aa29c58fcde8e321aaaad3f2f7372aa655/botpsy-0.8b-q4_k_m-imat.gguf) | `17bb36aa29c58fcde8e321aaaad3f2f7372aa655`, 529296960 bytes | `482db2dfdbc8ab7db3d3216fd8ef071d7381dd8547aff9933bc03312839d4d83` |

llama.cpp is distributed under the MIT license. The pinned QVAC model
repository supplies its [Apache 2.0 license](https://huggingface.co/qvac/BotPsy-0.8B-GGUFs/blob/17bb36aa29c58fcde8e321aaaad3f2f7372aa655/LICENSE)
and [attributions](https://huggingface.co/qvac/BotPsy-0.8B-GGUFs/blob/17bb36aa29c58fcde8e321aaaad3f2f7372aa655/ATTRIBUTIONS.md).
The SDK install includes the backend license when built with llama.cpp. Model
weights are resolved independently and are outside the SDK install.

Set `PLANB_LLM_LLAMA_ARCHIVE` to the verified local archive at configuration.
Set `PLANB_LLM_BOTPSY_TEST_MODEL` to the verified local GGUF when running
the four-language checks in a build with the search SDK. The focused CTest
selection is `-R 'sdk.(predicates|command|installed-consumers)'`. The installed
consumer relocates the package before repeating the ABI round trip.
