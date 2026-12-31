# Search ABI 1

The public header is `<planb/search.h>`. The ABI uses opaque handles, fixed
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
- Compare `status.code` to the SDK constants. A nonzero provider `domain`
  identifies the origin of the diagnostic `detail`. The detail is for logging
  and is independent of the SDK result code. ABI mismatch and unavailable
  required capabilities have distinct codes. C++ exceptions inside SDK
  operations are translated to status codes at the C boundary.
- The caller owns every input buffer and any output storage it supplies.
  Input arrays need only remain valid during their call. The SDK owns the
  resources behind returned handles. Release each with its named release
  function exactly once. Release functions accept null. Errors from open
  clear the output handle when one was supplied. `PARTIAL` is a usable folder
  scan with incomplete coverage and transfers ownership of its root.
- An optional synchronous scan callback receives the borrowed context pointer.
  Return nonzero to cancel. Keep it short and ensure it returns normally.
  Wait for the scan to return before releasing the callback context.

## Names and paths

The SDK uses platform-native UTF-16 code units for filename and path transport.
Lengths are in units and omit the terminator. Windows folder roots are absolute
local drive paths. Windows preserves its native code units, including unpaired
surrogates. Linux is a portable SDK test target and uses libffssw's reversible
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
  exhaustion. The SDK borrows the hit buffer for the call and does not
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
`planb::search::error` on SDK failure and retain the original status in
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
the bundle and should be empty when first opened. The SDK creates the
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
child run and optionally pass a cancellation callback. The SDK starts the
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
The SDK reports `LOCATION_UNKNOWN` with zero if Recoll supplies no positive
location number. Positive locations are Recoll's passage coordinates.
Recoll may assemble a passage from text across a page boundary. Use the
reported page as a navigation hint when displaying such passages.

`planb_search_content_query` transfers a result handle even for a successful
empty page. Every field view is valid until `planb_search_content_results_release`.
The results can outlive their profile. Initialize the `size` field before
reading an individual hit. A provider output limit or invalid row returns an
error without transferring a result page.
