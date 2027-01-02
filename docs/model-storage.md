# Shared model storage

PlanB Search uses the C++20 `<planb/models.hpp>` API from the
[PlanB AI v0.1.0 release](https://github.com/LuganoPlanB/ai-sdk/releases/tag/v0.1.0).
Build Search with the [pinned AI archives](../README.md#build-and-install).
For standalone AI consumers, use the matching AI package and its
[model storage guide](https://github.com/LuganoPlanB/ai-sdk/blob/v0.1.0/docs/model-storage.md).
The static AI package uses Windows CNG on Windows and OpenSSL Crypto on Linux.

```cmake
find_package(PlanBAI 0.1.0 EXACT CONFIG REQUIRED)
target_link_libraries(my_client PRIVATE PlanB::AI)
```

Give `resolve_model` a trusted manifest with a full lowercase Hub commit ID
and each file's portable relative name, byte count and lowercase SHA-256.
The result contains verified canonical paths in manifest order. File names
use ASCII letters, digits, hyphens, underscores and dots within path components,
joined with `/`. Native selection and storage paths support Unicode.

An explicit path is authoritative. Select a file for a single-file model
or a directory for a complete set. Otherwise the resolver checks the
configured shared registry, then the pinned Hub snapshot. Both use
`models--owner--name/snapshots/<commit>/`. An incomplete snapshot
cannot be combined with files in another folder. A complete pinned snapshot
that fails integrity checking reports an error. For a missing Hub snapshot,
the resolver can reuse a digest-named blob for a single-file manifest, or
a complete older snapshot, after checking every expected byte count and
digest. It reports the actual snapshot revision when known. A ref or blob
name by itself establishes no integrity.

The Windows registry defaults to `%LOCALAPPDATA%/local-ai/models`. On Linux
it defaults to `$XDG_DATA_HOME/local-ai/models` or
`$HOME/.local/share/local-ai/models`. The Hub precedence is an explicit
override, `HF_HUB_CACHE`, `HUGGINGFACE_HUB_CACHE`, `HF_HOME/hub`, then
`.cache/huggingface/hub` in the user's home. Use `model_storage` for
defaults and configure explicit roots when applications share storage.
Resolution only reads local files. It does not create, copy or alter weights.
Treat its paths as local files that must stay stable from verification through
use. A cache miss tells callers to select or import a pinned file set.

`compiled_cache` returns the provider's directory below the separate
`local-ai/compiled` root by default. Keep private search indexes in the
search application profile and manage their lifetime separately from weights
and provider state.

## Import and acquisition

Put the model's applicable license and attribution text in the manifest
`notice` before offering installation. Display the notice to the user before
requesting download consent. `import_model` takes an explicit local file or
directory and verifies both the selected input and the staged copy. It works
offline. The registry publishes the license text as `.planb-notice.txt` alongside
the verified weights.

`acquire_model` first tries to reuse verified local data. On a cache miss the
Windows AI package fetches the exact manifest files from the pinned Hugging Face
revision over HTTPS only after the caller passes `DownloadConsent::granted`.
The portable Linux build supports local resolution and import. Turning on
`offline`, `HF_HUB_OFFLINE` or `TRANSFORMERS_OFFLINE` prevents acquisition and
returns local remediation for a miss. The optional bearer token goes to the
Hugging Face origin only. It is omitted from progress, notices and diagnostics.

The shared registry must be separate from the Hub and compiled-state directories.
Installs of the same revision coordinate through an OS file lock. The installer
checks available space, bounds transfer by the manifest byte counts, verifies
SHA-256 for the complete file set and publishes the snapshot with a single
directory rename. It reuses existing verified snapshots and refuses to replace
incomplete or corrupt published directories. Failed or cancelled operations
remove their staging directory. A process killed during staging can leave an
inert `.planb-partial-*` directory. Resolve and acquisition never load from it.
Keep lock files in place so multiple applications coordinate on the same entry.

`ModelInstallOptions` accepts a stop token and a progress observer. The observer
receives phase changes and throttled byte counts for the pinned file set. Observer
exceptions are ignored. Request cancellation through the stop token. An active
Windows network call observes cancellation after it returns or reaches its
I/O timeout. Keep the shared registry outside application installation paths
so removing an app or its provider state preserves reusable snapshots.

Cache semantics reference `native/models.cpp`, `native/hub_download.cpp`
and the pinned GGML resolution path in `native/ggml_models.cpp` from Local AI
Transcribe at `26503a2` (GNU Affero General Public License version 3, see that
repository's `NOTICE.txt`). The implementation contains no Transcribe source
or model files. Model licenses and notices come from the respective model owners.
