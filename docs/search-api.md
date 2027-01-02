# Internal Search ABI 1

The CLI and desktop use the private `PlanB::Search` target from the app build.
Its C boundary is declared in `<planb/search.h>` and uses opaque handles, fixed
status and capability codes, and versioned structures on supported 64-bit
targets. Check `planb_search_get_abi_version()` against the header version.
Pass the same version in `planb_search_engine_options.abi_version`. Engine
open validates the installed backend build before allocating an engine.

Call `planb_search_get_capabilities()` to learn the path encoding and available
operations. Set `required_capabilities` to the features your client needs.
The folder provider works without AI, Recoll, network access, caches, or a
service. Opening a root scans a static folder on the calling thread under the
calling process's permissions. See the backend notices for its provenance.

## Structure sizes, errors, and ownership

- Set each structure's `size` to its available bytes. At least the size field
  must be readable. Undersized structures yield `INVALID_ARGUMENT`. ABI 1
  reads or writes its defined prefix and leaves trailing bytes alone.
  Successful capability reads set the size to the prefix actually written.
  Initialize reserved fields to zero.
- Compare `status.code` to the engine constants. A nonzero provider `domain`
  identifies the origin of the diagnostic `detail`. The detail is for logging
  and is independent of the engine result code. ABI mismatch and unavailable
  required capabilities have distinct codes. C++ exceptions inside engine
  operations are translated to status codes at the C boundary.
- The caller owns every input buffer and any output storage it supplies.
  Input arrays need only remain valid during their call. The engine owns the
  resources behind returned handles. Release each with its named release
  function exactly once. Release functions accept null. Errors from open
  clear the output handle when one was supplied. `PARTIAL` is a usable folder
  scan with incomplete coverage and transfers ownership of its root.
- An optional synchronous scan callback receives the borrowed context pointer.
  Return nonzero to cancel. Keep it short and ensure it returns normally.
  Wait for the scan to return before releasing the callback context.

## Names and paths

The engine uses platform-native UTF-16 code units for filename and path transport.
Lengths are in units and omit the terminator. Windows folder roots are absolute
local drive paths. Windows preserves its native code units, including unpaired
surrogates. Linux is a portable engine test target and uses libffssw's reversible
UTF-16 representation. Valid UTF-8 bytes map to ordinary UTF-16. An undecodable
byte in `80`–`FF` maps to the isolated code unit `DC80`–`DCFF`. Valid surrogate
pairs take precedence. Embedded NUL is invalid on both targets.

To display a filename as UTF-8, decode paired surrogates as their Unicode
scalar and render an isolated surrogate as U+FFFD or an explicit escape.
Keep the original units for file operations and round trips. Display strings
may collapse distinct names. On Linux, reconstruct original bytes using the
surrogate escape rule before calling native file APIs. Do not normalize the
transport string or use a rendered display label as a path or identifier.

Literal terms match substrings. Wildcards and regex use the pinned libffssw
pattern dialect. An empty literal matches all entries. A final extension
filter takes the suffix without the dot. Full-path queries use root-relative
paths with native separators. Case-insensitive matching uses Windows ordinal
rules on Windows and ASCII-only folding on the Linux scaffold.

## Pages and generations

- Read with `planb_search_query_next()` and at most
  `PLANB_SEARCH_PAGE_MAX` hit slots. Results are ordered by raw UTF-16
  basename, then the backend occurrence ID. A successful empty page means
  exhaustion. The engine borrows the hit buffer for the call and does not
  deliver a partial page on error.
- Get the query's immutable snapshot information with
  `planb_search_query_get_info()`. Compare its process-local root ID and
  provider generation together. Reopening a folder gives a new root ID even
  if the backend's static generation number matches. A nonzero skipped count
  indicates incomplete coverage. Occurrence IDs belong to the query that
  supplied them and are not persistent file identities.
- Use `planb_search_hit_name()` and `planb_search_hit_path()` to retrieve
  the name and root-relative path of a returned ID. Pass a null buffer and
  zero capacity to measure. `BUFFER_TOO_SMALL` reports the required capacity
  including the terminator and preserves an undersized buffer.
- For a whole basename match, use a wildcard expression containing the
  literal name. Escape any wildcard metacharacters using the libffssw dialect.
  Folder and file filters use the provider's recorded kind.

The header `<planb/search.hpp>` provides move-only `engine`, `root` and
`query` owners in `planb::search`. The wrapper exposes the original C
handles with `get()` for interoperation. Operations throw
`planb::search::error` on engine failure and retain the original status in
`result()`. A partially covered root remains usable and reports `partial()`.
`query::next()` returns a span into the caller's hit buffer, and
`query::name()` and `query::path()` return owning UTF-16 strings.

## Lifetime and concurrency

Open an engine, open one or more folder roots, and create independent queries
on their snapshots. The engine handle owns admission for new roots and
queries. Shutdown closes admission without waiting. Work that passed the
admission check can finish and transfer its handle. Engine release also closes
admission. Queries that were already created retain their snapshots after
the root or engine is released.

Open calls on separate or shared live engine and root handles may overlap.
Use one reader per query for paging and name and path copies. Query info is
immutable, and `planb_search_query_cancel()` may overlap paging. The optional
page callback executes before delivery of a nonempty page and may cancel the
query by returning nonzero. It must not throw, read from, or release the
query. Cancelled queries cannot resume.

For replacement, open a fresh query with a separate buffer and cancel the
old one. Hold the old handle until its reader returns. Cancellation before
delivery suppresses the pending page. When posting results asynchronously,
check that the originating request is still current before displaying them
because a page may already have returned when replacement begins. A new
query has its own cursor and never receives pages from the old one.

Before releasing any handle, wait for all calls using that handle to return.
Native handle pointers are valid only in the process that opened them.

## Optional Recoll profile

The content API uses the Windows x64 Plan A bundle from tree
`f7f8622381577f6ac809ab5fb62dda60d2f840a0`. The SHA-256 of
`recoll-headless-windows-x86_64.zip` is
`bf72550f2d552ef538508a73e94d048b43b823ffa6d0e418017fe772fd7d24e7`.
Extract it to a trusted application-controlled location. Optional Plan A overlays
can be extracted there too. Keep each profile in a dedicated directory under
the current user's private application data directory. Pass both absolute paths
as native UTF-16 to `planb_search_content_open`. The profile must be outside
the bundle and should be empty when first opened. The engine creates the
configuration, private environment directories and index location there. Close
the handle before moving or deleting a profile. Its handle is exclusive to that
directory across processes.

`planb_search_content_open` verifies the pinned core manifest and bootstrap
files and checks the PE architecture before it creates the profile. Opening a
filename engine remains independent of content package availability. Content
open returns `UNSUPPORTED` on Linux. An architecture mismatch or missing core
file returns `UNSUPPORTED` with a Recoll detail code. File access and process
startup failures can carry a Win32 `GetLastError` detail.

Run `planb_search_content_probe` to obtain the bundle's schema-1 capability JSON
including per-pack availability, format state and probe diagnostics. Optional
pack absence appears in the report. Release the report when finished, including
when a provider error includes one. Set a deadline of 1–300000 ms for each
child run and optionally pass a cancellation callback. The engine starts the
child directly, restricts its environment and bounds process output. A timeout
or cancellation terminates the child and its job. A concurrent operation on
the same handle returns `BUSY`. Cancellation callbacks must avoid calling back
into the same handle. Wait for active calls to return before releasing it.

## Content indexing and retrieval

Call `planb_search_content_index` with up to 256 explicit absolute file paths
as native UTF-16. The files are read in place. The command updates the selected
files and their archive members in that profile. Recoll may commit some
changes before an error or cancellation, so retry the same selection when
appropriate. The filename cursor continues to represent physical files.

For incremental indexing, call `planb_search_content_sync` with a fresh
profile and the absolute path of a local folder. Each managed profile is
bound to that folder and its filesystem identity. Keep the profile and
Recoll bundle outside the indexed folder. Only sync writes are admitted
after binding. ffssw supplies a bounded inventory of physical occurrences
without requiring elevation. Recoll receives targeted `-i` and `-e` batches.
The engine retains independent paths for hard-link occurrences and uses each
source's volume ID, file ID, size, last write and change times to skip
unchanged extraction.

The managed profile accepts regular readable files with these final extensions,
compared case-insensitively: CSV, DOCX, EML, EPUB, HTM, HTML, MD, ODF, ODP,
ODS, ODT, PDF, PPTX, RTF, TXT, XLSX, XML and ZIP. A format can still require
an optional Recoll overlay. Dot-prefixed, hidden and system descendants,
reparse points and indirect paths are excluded. The same source admission
checks apply during extraction and to the outer file of each returned hit.
The engine excludes absent, unreadable and changed source versions from pages
until the applicable successful index update. The offset and page limit
apply to the remaining hits.

Set `planb_search_content_sync_info.size` before calling. The processed
generation advances after a complete inventory is applied. The index commit
counter advances for completed provider batches. Per-call counts distinguish
source inspections, actual engine fingerprint reads (files and bytes), occurrences
submitted for Recoll extraction, and removals. The fingerprint counters exclude
Recoll's own reads. An ordinary unchanged pass reads no source bytes and
submits no Recoll work. Scheduled maintenance, an explicit maintenance request,
recovery after interrupted coverage, and live journal hints can trigger
fingerprint reads. A matching fingerprint on an otherwise unchanged source
avoids extraction during those checks.
An incomplete inventory can update covered paths and retains index records
for unconfirmed absences. A provider batch can commit partially before an
error. The engine records the pending versions before invoking Recoll and retains
failed or interrupted work for the next sync. Targeted Recoll commands do not
rebuild stemming or spelling dictionaries. Managed literal queries use the
existing non-stemming mode.
The profile keeps a durable managed binding independent of its index state.
If the state is missing or corrupt, queries and writes fail closed.

Source operations persist intent before calling Recoll and acknowledge each
targeted batch separately from the processed generation. Pending operations
replay against the current ffssw inventory. Failed provider operations retry
individually on the next sync, with three attempts per unchanged source
version. Successful removals retain tombstones. An offline or replaced root
retains its last committed records and suppresses its hits. Only a complete
inventory can confirm an absence. An incomplete inventory keeps unconfirmed
records, including disjoint inaccessible subtrees. Query admission still
checks the current source path and permissions.

Use the V2 sync options and info sizes to select recovery behavior and
receive recovery flags. `PLANB_SEARCH_CONTENT_SYNC_JOURNAL` opts into ffssw
NTFS journal observation when the host grants volume access. ffssw retains
the volume snapshot across calls and reports journal gaps. The engine limits
all content operations to the selected folder and uses an ordinary ffssw
folder inventory when the live source is unavailable. It never requests
elevation or changes the journal. Ordinary folder passes use live source
identity and timestamps to detect changes. The first complete generation
after an offline or partial inventory, detected journal gaps, and every
32nd complete generation revalidate source fingerprints. The engine also
validates live write hints when the source's ordinary metadata matches.
Identical validated sources need no Recoll extraction.

`PLANB_SEARCH_CONTENT_SYNC_MAINTENANCE` revalidates fingerprints now, retries
exhausted operations, and compacts tombstones after a successful complete
inventory. It issues the same targeted Recoll commands. A progress callback
can observe batch and generation commit boundaries and must return normally
without calling back into the content handle.

Use `planb_search_content_query` after indexing. Pass UTF-8 input of up to
4,096 bytes. `PLANB_SEARCH_CONTENT_LITERAL` searches all the supplied terms,
treats ASCII punctuation as separators and preserves Unicode text. For an
explicitly selected Recoll query mode, `PLANB_SEARCH_CONTENT_RECOLL_SYNTAX`
enables phrases and metadata fields such as `title:`. Both modes return
typed metadata and at most 128 hits per page. To fetch another page when
`has_more` is true, add the current hit count to the offset. Keep the profile
unchanged between page requests for consistent ordering.

The pair `url` and `ipath` identifies a hit within a profile. Preserve both
as supplied by Recoll, including the complete member path for nested archives.
An empty `ipath` represents the outer file. `mime_type` describes the hit
itself. Title, filename and passage can be empty. Passages are plain UTF-8 text
with display control characters neutralized. Pass strings to the host's text
rendering API. Request a page or line location when supported by the format.
The engine reports `LOCATION_UNKNOWN` with zero if Recoll supplies no positive
location number. Positive locations are Recoll's passage coordinates.
Recoll may assemble a passage from text across a page boundary. Use the
reported page as a navigation hint when displaying such passages.

`planb_search_content_query` transfers a result handle even for a successful
empty page. Every field view is valid until `planb_search_content_results_release`.
The results can outlive their profile. Initialize the `size` field before
reading an individual hit. A provider output limit or invalid row returns an
error without transferring a result page.

## Hybrid matching

A physical result is a named occurrence in a pinned ffssw root. Each query
uses one generation per root opening. The canonical absolute path and
comparable source identity identify an occurrence across overlapping roots.
The pinned Windows folder provider uses volume and file IDs. The pinned
Linux folder provider supplies scan-local namespaces, so the cross-root
comparison at the same path uses its inode component. The engine retains the
whole identity with the selected snapshot.
The row retains the lowest root ID that supplied the occurrence and its
generation and reversible root-relative path. Hard links share a source
identity and retain separate rows for their distinct paths. Content adapters
use the same inventory occurrence for an outer-file hit and add the complete
internal path within the resolved physical occurrence for a nested hit. A nested result has its own
row and navigation target.

Each adapter contributes its best one-based rank for an occurrence. Duplicate
hits from one adapter add no extra weight. The engine sums reciprocal ranks
using integer floor division of 1,000,000,000 by 60 plus the source rank.
It sorts literal whole-basename matches from the filename source first, then
by decreasing fused score and increasing occurrence key. Case-insensitive
literal matching follows the filename backend's ordinal policy. Path,
wildcard and regex searches do not confer whole-basename priority.

## Progressive hybrid queries

Open `planb_search_hybrid_query` with a caller-provided nonzero query ID,
one to eight pinned roots, and filename options. Assign a new ID when the
input changes. For Recoll results, attach the content profile to its root
entry and supply separate content query options, with the offset and limit
set to zero. Set a content budget from 1 to 300,000 milliseconds. The engine
copies option text and pins the folder snapshots. Root and engine handles
can close once the query opens. Keep content profiles open until release.
Closing engine admission prevents subsequent opens on its root handles.

Pull events with one reader using `planb_search_hybrid_next`. A timeout of
zero polls; a positive timeout is in milliseconds. Each event carries
the query ID. Insert at the supplied position, update an enriched row by
its anchor, and apply a reorder from the previous position to the supplied
position. Positions are zero-based. The anchor stays stable when another
provider or an overlapping root enriches a row. Reorders carry position
and identity fields. Read the row's event to obtain its string views.
Keep an event alive while using its views, and release it after consumption.
An event can outlive the query.

The name and content workers have independent bounded queues. The capacity
is 1 to 64 packets per worker. The ordinary candidate budget is 1 to 256
per provider across the selected roots. Literal name searches can supply
up to the same number of additional exact matches after the ordinary name
budget fills. The filename worker delivers ordinary results immediately
while a separate pass finds any remaining exact matches. Content ranks
are assigned before root-admission filtering. A content row must match a
regular ffssw occurrence at its current local path and file identity.
The existing managed-profile checks also apply. The adapter reports a
provider error if the content fields of one row exceed 64 KiB.

Provider errors identify the source and, when available, the affected root.
The remaining source can continue. The final event provides each worker's
state, admitted candidate count and first error. A limited state indicates
that a provider stopped at its candidate budget. EOF follows the final
event. A timed-out read can be retried on the same query. Cancellation
permanently stops the stream and wakes pending readers and writers.
There are no user callbacks. Finish active calls before releasing the
query. Release cancels and joins its workers.

### Semantic passage profiles

The separate `<planb/semantic.h>` C API enables offline CPU search for one
user profile. Opening the existing filename or hybrid APIs leaves AI off.
Supply the pinned local E5 runtime and model selected through the L7 provider.
The installed Search library contains the adapter. Existing deterministic
calls also work in builds compiled without the optional CPU runtime.

Give each profile its own dedicated directory under a trusted, current-user
private application data directory. The engine creates the semantic directory
with a protected owner-only Windows DACL or POSIX mode 0700 and checks it on
every open. The directory must already have an existing trusted parent. An
exclusive process lock prevents two handles from opening the same profile.
Keep the access callback and its context valid through all index calls. Apply
the current selected-root access, authorization, file-type, exclusion and
revision policy in it. The engine independently opens the physical file for
reading and checks that it is regular. An application's allow rules are checked
before extraction, before commit, during search and when an individual hit is
read. A result becomes inaccessible on index release or snapshot replacement.
Content already copied by a consumer remains under the consumer's control.

Supply a complete snapshot of allowed source versions to
`planb_search_semantic_refresh` from the background indexing worker. Use
canonical absolute UTF-8 physical paths and Recoll's original member
`ipath` for nested documents. The opaque revision must change with the
verified source identity or version and with any change to extraction. A
producer can list the indexed document metadata using the pinned Recoll
binding and supply stored plain text lazily through the extraction callback.
Use Recoll's `Doc.text` with `fetchtext=True` or `Db.getDoc(udi)`. Lexical query
snippets are partial and have their own coordinates. Give the callback the
exact extracted UTF-8 bytes and keep all views valid for their documented
lifetimes. Decline a refresh when the producer cannot establish a full
snapshot. A source absent from the submitted snapshot is deleted. A profile
stores sources independently of other profiles, libraries and model caches.

Passages use UTF-8 byte offsets from the provided extraction, a maximum of
480 bytes and 64 bytes of overlap adjusted for code-point and whitespace
boundaries. Each passage owns its bytes and one 384-element float32
normalized vector. Semantic lookup scans the vectors and keeps a bounded
heap of the requested nearest passages. Similarity is a cosine-style dot
product and is meaningful only within the committed model generation.
Equal scores are ordered by source, member and byte offset. Resolve the
returned source and byte range against the same extraction revision.

The v1 store is an engine-owned exact flat snapshot. It needs no additional
third-party vector-store dependency, license or redistribution approval.
Full exact scanning avoids approximate recall loss and uses bounded
additional query memory. Approximate graph indexing would add graph memory,
index tuning and deletion/rebuild complexity for the initial local snapshot.
The exact implementation favors reproducible rankings and simple deletion,
with linear scan work per query. Budget roughly 1,536 bytes per vector plus
the passage bytes and 8 bytes of framing, with metadata stored once per
document. A focused five-document run used 8,843 snapshot bytes and matched
all three independent brute-force neighbors. Focused test output also reports
process peak RSS with the actual inference model loaded. Dataset-scale quality
and latency are measured separately with the retrieval evaluation.

For unchanged revisions under an identical provider signature, the engine reuses
the vectors and only reads text for new or changed versions. A model change
builds the whole candidate on the worker with no incompatible-vector reuse.
Readers keep using the committed generation until the staged file has been
flushed and atomically renamed. A stopped, failed or over-quota refresh leaves
the previous snapshot readable. An abandoned staging file is discarded on
open. When reopening with another model, queries report a rebuild requirement
until the new complete generation commits. Reopening with the original model
recovers the prior compatible snapshot if no replacement committed.

The quota covers the combined active and staged snapshot bytes, up to 512 MiB
per profile. Leave room for both versions during replacement. Purge removes
the semantic snapshot and old result handles stop returning passages. Keep
the model registry and Recoll profile separate so they can be managed
independently. Use `planb_search_semantic_purge_directory` on a closed profile
to remove its active and staging files without loading a model or reading the
snapshot. The engine verifies the private directory and existing lock marker and
returns BUSY if a handle still holds the profile. A missing directory is a
successful no-op. Filesystem-level secure erasure depends on the storage device.

### Progressive semantic retrieval and reranking

Use `planb_search_hybrid_open_joint` in `<planb/semantic.h>` to opt in to
offline joint retrieval. Supply a profile using the pinned E5 INT8 embedding
model and a warmed mMARCO INT8 reranker. Choose a per-source limit of 24 and a
private scoring limit of 12. The legacy `planb_search_hybrid_open_ai` continues
to return deterministic filename and Recoll results. The test executable
retains earlier configurations for comparison under the fixed
[joint evaluation](retrieval-joint-v3.md).

The filename and Recoll workers remain independent. Semantic occurrences must
resolve to the current local file and its pinned ffssw entry under a selected
root. Extension, file kind and explicit path, wildcard or regex restrictions
apply to content sources in this mode. A plain name term remains an independent
retrieval lane. Semantic lookup examines at most 256 nearest authorized
passages before root and filename restrictions and selects at most 12 distinct
documents or members. It scores the complete private batch on the worker, then
publishes semantic candidates in descending logit order with stable ties.
Each active provider contributes one reciprocal rank to a row. A literal
exact basename remains ahead of all other rows.

Use `planb_search_hybrid_event_get_ai` for semantic passage identity, byte
offset, similarity and AI worker status. The event owns its views and uses
the existing INSERT and ENRICH contract. An incompatible or unqualified
embedding generation, missing model, failed batch or AI-only cancellation
during scoring leaves the deterministic providers available. Whole-query
cancellation suppresses further events and release joins every worker.

### Structured predicates

Use `<planb/predicates.h>` to prepare an immutable set of literal or proposed
conditions. Preparation and preview use only supplied strings. Pass the
preview to the caller before opening a query with
`planb_search_hybrid_open_predicates`. Validation never starts inference.

| Field | Accepted value |
|---|---|
| `extension` | Final extension without a dot, using letters, digits, underscores or hyphens. |
| `kind` | `file` or `directory`. |
| `under` | Root-relative directory or path prefix with slash-separated segments. Applies to that path and its descendants. |
| `modified_from` | First eligible UTC calendar day, inclusive. |
| `modified_through` | Last eligible UTC calendar day, inclusive. |

Dates take `YYYY-MM-DD` or, with an explicit date order, `DD/MM/YYYY` or
`MM/DD/YYYY`. The preview renders dates in ISO form. Each query intersects
the prepared conditions with its existing restrictions. Unsupported fields,
invalid values and conflicting conditions prevent execution. A proposed
condition with a missing value also prevents execution. An empty proposal
can explicitly fall back to the original literal query. The engine requires
the exact same literal in the existing filename and optional literal content
query, preserves the existing filters and roots, and starts no AI work.
Raw Recoll syntax keeps its existing query restrictions and disables joint
semantic admission.

The engine validates the complete effective filename query before starting
providers for predicate, joint, and AI entry points. Structured predicates
charge only admitted filename and lexical hits against the per-source result
limit. A typed query inspects up to 4,096 filename candidates per ordinary or
exact-name pass and up to 256 raw Recoll candidates across its selected roots.
Exhausting that scan budget reports LIMITED. The original hybrid entry point
uses the original raw content candidate limit.

Hybrid producers check the selected root, current file identity and read
access before queuing results. The reader repeats those checks before
publishing any queued filename, lexical or semantic result. Queued semantic
passages also recheck their profile policy, revision and snapshot. Revocation,
purge or generation replacement can suppress queued passages. Events already
delivered own their data until the caller releases them.
## Transcription capability

Include `<planb/media.h>` and call `planb_search_media_probe` with the absolute
path, release version, byte count and SHA-256 of an approved Local AI Transcribe
production executable. Get the version and identity from trusted release
provenance and keep the installation stable throughout use. The probe verifies
the executable and invokes its documented `--help`. The capability flag
reports the presence of the offline GGML and SRT command contract. The probe
receives no media or model paths and performs no inference. Preview and legacy
OpenVINO-only executables do not satisfy this contract.

Open a dedicated private media profile with `planb_search_media_index_open`.
Use an existing trusted local parent for the profile directory and supply
every local watched root. Keep the profile outside model caches, installations
and watched roots. One profile owns the index lock until its index and result
handles are released. Opening or querying a profile does not launch Transcribe.

Call `planb_search_media_transcribe` on a worker with the source path and
revision from discovery and the approved executable identity. The access
callback must check that the source version is still current and eligible.
The engine also checks OS read access and the file identity and change metadata.
The job resolves the selected pinned multilingual Whisper GGML file from the
shared PlanB model registry and Hugging Face cache, or verifies an explicit
local model path. A cache miss requires a local remedy. The engine runs one
offline CPU process with one absolute input, SRT output, closed stdin and a
private output directory. Output diagnostics stay bounded within the job.
Separate jobs use separate directories even when their source names match.
The engine releases each directory when the job returns.

The private index atomically publishes a validated SRT document after the
helper exits successfully. Interrupted checkpoints, malformed timestamps and
failed or cancelled runs publish no cues. The engine uses a cooperative
interrupt on Linux and terminates the private process job on Windows when it
cancels. This path uses `planb_llm_cancel_create` from the pinned
[PlanB AI dependency](https://github.com/LuganoPlanB/ai-sdk/releases/tag/v0.1.0).
The process timeout covers the helper after local verification. Changes during
a job block publication.

Query the saved index with `planb_search_media_query` using an exact UTF-8
substring with ASCII case folding. Each result includes the absolute source
path, its revision, cue text and start and end milliseconds. Existing
result handles recheck access and current index membership when a hit is
read. On media removal, pass its discovery path to
`planb_search_media_index_remove` to remove its cues and invalidate an
in-flight publication. The private snapshot survives engine close and reopen and
has a 32 MiB logical size limit, with up to 2 MiB of SRT for a source.

### Production verification

The ordinary tests use a model-free CLI fixture. For an explicitly authorized
production check, use a separately supplied approved executable and its
release version, byte count and SHA-256 from trusted provenance. Use the
published pinned Tiny or Turbo GGML weights and a locally installed FFmpeg
with the `flite` filter. Keep media and a separate profile directory in
disposable scratch storage. Run the installed app with the approved helper
identity and local model file.

```sh
ffmpeg -f lavfi -i "flite=text='The garden gate is open. Please return to the garden.':voice=slt" \
  -ar 16000 -ac 1 -c:a pcm_s16le "/absolute/scratch/media/garden speech.wav"
planb-search-app transcript-index --root /absolute/scratch/media --profile /absolute/scratch/profile \
  --input "/absolute/scratch/media/garden speech.wav" \
  --transcribe-cli /absolute/approved/local-ai-transcribe --transcribe-version RELEASE_VERSION \
  --transcribe-bytes BYTE_COUNT --transcribe-sha256 SHA256 \
  --speech-model whisper-tiny --speech-model-file /absolute/weights/ggml-tiny.bin
planb-search-app transcript-search --root /absolute/scratch/media --profile /absolute/scratch/profile -- garden
```

Check the source path and cue times in the returned JSON. Record the app,
helper, model and input digests, host architecture, command, exit code and
observed timestamps. If the Tiny tier fails the quality check, repeat with
the approved Turbo tier and retain both results. The model-free integration
tests also cover cancellation and invalidation.
