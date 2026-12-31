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
