# Held-out retrieval evaluation v2

Version 2 evaluates new tasks and documents in
`tests/fixtures/retrieval-v2-documents.tsv` and
`tests/fixtures/retrieval-v2-judgments.tsv`. Tasks cover rescheduling museum
admission, locating a pharmacy at night, disposing of batteries, identifying
fire exits, reducing window condensation, isolating a water leak, preparing
a passport photograph, music curfews, and new equipment, name and permission
examples. The fixtures include near duplicates, a negated authorization and
document text that tells the reader to ignore instructions.

Version 1 remains frozen as a regression suite. Four of its query strings
match L7 E5 tests and other tasks overlap L7 material. Version 1 results are
regression evidence. Use v2 for the held-out comparison.

Apply the exact thresholds, candidate limits, weights, four comparators and
metrics in [the frozen v1 evaluation contract](retrieval-evaluation-v1.md) to
version 2. First-page p95 measures the time to ten distinct rows, or FINAL
when the page has fewer than ten rows. No-result queries have no first-page
sample and still contribute to stable time and quality. Use 20 exact-name
samples. Record all provider results against the frozen gates. If fusion
misses its gates, select the deterministic filename and lexical mode. If
reranking misses its gates or lowers nDCG@10 relative to qualified fusion,
select qualified fusion alone. Do not tune against this corpus.
