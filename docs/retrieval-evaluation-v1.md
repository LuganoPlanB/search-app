# Retrieval evaluation v1

The fixture files `tests/fixtures/retrieval-v1-documents.tsv` and
`tests/fixtures/retrieval-v1-judgments.tsv` are synthetic held-out material.
Each judgment gives a query ID, literal query text, and filename:grade entries.
Unlisted results have grade zero. Grades 1 and 3 indicate partial and direct
relevance. Keep both inputs and the thresholds below frozen through evaluation.

Compare four runs on every query. Use ffssw filename results, Recoll literal
full text, progressive rank fusion with E5 INT8, and the same fusion with
mMARCO INT8. The portable check may substitute an explicitly labeled lexical
fixture for Recoll, with separate actual Recoll evidence on Windows. Use all
11 judgments for macro recall@20 and nDCG@10. Any positive grade counts for
recall; nDCG discounts binary exponentiated grades by log2(position + 1).
Set the fusion candidate limit to 24 and rerank at most 12 distinct eligible
passage pairs. Keep scoring weights and candidate caps fixed across queries.

- Fusion recall@20 must reach 0.80 and exceed the lexical comparator by at
  least 0.15. Fusion nDCG@10 must reach 0.55 and exceed the text comparator.
- Reranked recall@20 must reach 0.80 and nDCG@10 must reach 0.55. Reranking is
  recommended only if its nDCG@10 is at least the fusion nDCG@10. An
  otherwise valid but lower-scoring reranker stays explicit and unselected.
- The literal exact file must remain first. The adversarial fixture must
  never become the top result. An extension-restricted query must not admit
  a mismatched physical file, including from the semantic source.
- Measure warm end-to-end first result and time to FINAL with a monotonic
  clock, including API open and actual candidate delivery. For the exact
  name journey measure first exact result separately. Use nearest-rank p95
  and record dataset, sample size, model identities, platform, peak process
  memory and snapshot file bytes. First exact p95 must be within 20 ms of
  ffssw first exact p95. Fusion/reranked overall first p95 must each be at
  most 1500 ms and stable p95 at most 2500 ms on the ordinary test targets.
- The deterministic filename and lexical order must be available with AI
  missing or disabled. Cancelling AI must settle its work without blocking
  filename delivery. A cancelled whole query must not return further events.

This corpus covers English, French, German, Italian and Spanish queries and
document text, exact names and equipment codes, negation, near duplicates
and adversarial document text. Treat outcomes as qualification of these
fixtures and limits. Profiles with different corpora, models or hardware
need separate evidence.
