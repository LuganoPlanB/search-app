# Joint semantic retrieval qualification v3

The joint configuration retrieves with multilingual E5 small INT8 and scores
with mMARCO INT8. Open the progressive query with a per-source limit of 24 and
a private scoring cap of 12 distinct semantic document or member candidates.
Inspect at most 256 nearest authorized passages in cosine order. Use the best
passage for each candidate and resolve it against the current physical file,
selected root, pinned ffssw occurrence and explicit restrictions. Score all
eligible buffered pairs in one mMARCO batch. Order these candidates by
descending logit with stable input order on ties. Use that ordinal in the
existing fixed-point reciprocal rank fusion with filename and lexical lanes.
Keep exact filename priority. Expose semantic rows only after a successful
batch. Failed, missing or cancelled scoring returns the deterministic filename
and lexical stream.

Run ffssw, lexical, unscored legacy fusion and joint ranked search on both
the unchanged v2 regression fixture and the distinct v3 held-out judgments.
Retain the v1 regression and original v2 failed fusion observations. Report
recall@20, nDCG@10, first result, first-page and stable p95, 20-sample exact
name p95, peak process bytes and snapshot bytes. A first page is ten
results, or FINAL when fewer are available. Measure all ten-row or partial
pages available, and state the count. Linux uses the labeled portable
lexical fixture. Native Windows x64 uses actual pinned Recoll text results.

On each dataset and target the joint configuration must reach recall@20
0.80 and beat lexical recall by at least 0.15. Its nDCG@10 must reach 0.55,
beat lexical nDCG@10 and equal or exceed unscored fusion. An adversarial
document must never appear first in joint mode, including transiently after
any INSERT or REORDER. The exact filename must stay protected even after
all other sources complete. Explicit restrictions must remain in force.
Joint first-result and first-page p95 must each be at most 1500 ms and its
stable p95 at most 2500 ms. Exact filename p95 must be within 20 ms of ffssw.
Whole-query cancellation must suppress further events, and cancelling or
failing the scorer must produce only the deterministic baseline. Missing
models must also produce the baseline. Verify these runtime rules through
the installed SDK before enabling its public joint mode.

The v3 corpus adds wheelchair access, defective product returns, a pool
schedule, tea preparation, an elevator outage, animal adoption, keyboard
cleaning and pupil photography. It uses additional equipment and filename
identifiers, near duplicates, positive versus negated recording permission,
and adversarial document text. Treat v3 as held-out material. Keep the tests,
weights, caps, inputs and gates fixed through evaluation. If qualification
fails, the shipping SDK keeps deterministic hybrid retrieval.
