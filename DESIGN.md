# PlanB Search design

## Reading Room Index

The shell uses a deep petrol header over a pale sage toolbar and ivory results
surface. Search, scope, and filters sit together above one continuous list.
The index coverage line sits at the boundary between the toolbar and results.
During a scan, a short indeterminate rule shows activity until coverage is
known. Paused and incomplete coverage remain visible beside the folder path.

| Role | Color |
| --- | --- |
| Header | `#102f38` |
| Search toolbar and status footer | `#eaf0ec` |
| Result surface | `#fcfcf8` |
| Primary text | `#172d32` |
| Secondary text | `#415a5f` |
| Primary action and keyboard focus | `#126454` |
| Selected result | `#d8eee6` |
| Partial or paused coverage | `#78440c` |
| Error | `#9a302d` |

Inter uses regular and semibold weights. The default control and filename sizes
are 15 px, secondary paths and keyboard hints are 13 px, and the results heading
is 19 px. Noto Sans JP supplies additional glyphs for names and paths. Text
scales independently of the layout. With less horizontal room, the file type
column drops out and index status moves below the folder path. Filenames and
paths keep both ends visible when elided. Focus uses a full contrasting outline.

## Headless engine reuse

The private `PlanB::Search` target takes typed options and handles for
engines, snapshots and queries. The [engine contract](docs/search-api.md)
describes their ownership and cancellation rules. The CLI's `find` opens an
engine and folder snapshot through `open_root` for each invocation, selects a
hybrid query, and assembles the event stream into a JSON reply. The desktop's
`WorkspaceSearch::run` retains an engine and current snapshot while
`Providers::query` opens a cursor for each filter. Both paths use
`planb_search_hybrid_open` or its predicate and joint variants and consume
events with `planb_search_hybrid_next`.

A future local, same-user Windows named-pipe adapter could retain an engine
from `planb_search_engine_open`, a folder snapshot from
`planb_search_root_open`, and the selected local provider handles across
requests. It could reopen a snapshot when refreshing the watched folder.
For filename-only pages, `planb_search_query_open` and
`planb_search_query_next` use the same snapshot. For hybrid results, the
adapter can copy the views from `planb_search_hybrid_event_get` and
`planb_search_hybrid_event_get_ai` before releasing each event. Apply
insertions, enrichments and reorders using the query-local row anchors.

Use the caller-chosen `query_id` echoed on each hybrid event to correlate
requests. Track the current query and snapshot generation per client view,
discard events that no longer match, and cancel a superseded cursor with
`planb_search_hybrid_cancel`. Wait for its reader to finish before release.
The filename cursor has the corresponding `planb_search_query_cancel`.
The desktop already checks its query and scan counters during work and
checks the current query again before replacing the visible results.

Use the meanings of the [CLI JSON v1 fields](docs/cli.md#json-cancellation-and-status)
for replies, including `status`, `hits`, per-hit `path`, `name`, `kind`,
`sources`, `exact_filename`, `content`, `semantic`, and provider `health`.
The CLI currently owns pagination and JSON serialization. An adapter would
need to map events to that result shape and own same-user access, allowed
roots, connection and request lifetimes, and limits. Transport framing and
protocol remain future work.
