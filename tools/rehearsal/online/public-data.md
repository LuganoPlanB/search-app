# Supplemental public data comparisons

Use separately approved, pre-supplied public files in a private evaluation
directory. Do not fetch them from the tools or include the source data,
derived token rows, or corpus contents in a distributed kit. Use no
customer data. Record source and tokenizer provenance with your matrix.
These evaluations supplement the unchanged retrieval judgments, synthetic
sustained load, numerical tolerances and production acceptance gates.

| Dataset | Source and attribution | Pinned local layout |
|---|---|---|
| XQuAD | Artetxe, Ruder and Yogatama, derived from SQuAD v1.1 by Rajpurkar and colleagues. [XQuAD at revision 7d30520c717524000f0d9d2f9c10a069acd9d285](https://github.com/google-deepmind/xquad/tree/7d30520c717524000f0d9d2f9c10a069acd9d285). [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). | The publisher README and original English, German and Spanish JSON files. Exact SHA-256 values are in `public_eval.py`. |
| FLORES-200 | NLLB Team and their human translation contributors, [original FLORES-200 release](https://github.com/facebookresearch/flores/tree/main/flores200) and [dataset attribution and license](https://github.com/facebookresearch/flores#licenses). [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). | Original release archive named `f200.tar.gz`, plus `flores200_dataset/devtest/{ita,deu,fra}_Latn.devtest` already extracted locally. The script verifies the archive and each selected file. |

Preserve these attributions and the publisher licensing notices with any
locally retained derived fixtures. The tokenization here adds model
prefixes, pads and truncates to 128 tokens, and reformats the selected
public examples for the direct OpenVINO benchmark.

## Prepare and score

Run with the existing approved local Python dependencies. The reproduced
evidence used tokenizers 0.21.4 and NumPy 2.2.6. Supply the verified local
tokenizer JSON for the selected [model profile](README.md#matched-fixtures).
These commands write only to the fresh output directories you supply.

```text
python public_eval.py prepare xquad e5half <source-root> <tokenizer.json> <new-full-input-dir>
python public_eval.py prepare xquad e5half <source-root> <tokenizer.json> <new-cpu-input-dir> --leading-count 480
python public_eval.py prepare flores200 bge <source-root> <tokenizer.json> <new-full-input-dir>
python public_eval.py score <manifest.json> <probe-report.json> <output.f32>
python public_eval.py score <manifest.json> <probe-report.json> <output.f32> --cpu <cpu-manifest.json> <cpu-report.json> <cpu-output.f32>
```

Preparation writes `tokens.tsv` and `manifest.json`. Use the same verified
graph and tokenizer hashes, shape, runtime, and token rows per compared
device. Bind both manifests and TSVs to the reviewed command matrix and keep
them available during scoring. Scoring verifies full-token identity and
compares CPU token bytes to the exact leading bytes of the device input
before reporting paired metrics. Run the existing direct OpenVINO probe for
each input file, with its own stdout report and binary output. Keep CPU
subset results labeled with their actual fixture counts.

**XQuAD cross-language passage identification.** Match the first English
question ID across the aligned English, German and Spanish paragraphs.
Run English-to-German, German-to-Spanish and Spanish-to-English, with 240
questions per direction. The embedding path compares each question against
240 normalized passage vectors. The reranker compares five passages from
the corresponding article for each question. Report stable-tie top-1,
reciprocal rank, nDCG@10, recall@20, and tie counts separately for the two
tasks. The sole label is the original paragraph. Other passages may contain
the answer and truncation can remove supporting text. These are passage
identification results and do not measure answer extraction or open-corpus
ranking. An embedding CPU prefix of 480 fixtures is one complete direction.
A reranker CPU prefix of 300 fixtures is 60 five-passage groups from the
first direction. The tool also accepts longer leading complete groups.

**FLORES-200 parallel sentence matching.** Use the 1,012 aligned devtest
sentences in each of Italian, German and French. Prepare query-role vectors
and passage-role vectors in that language order. Score all six directed
pairs by cosine similarity, with the parallel sentence at the same line
index as the single match. Report top-1, top-5 and reciprocal rank per pair.
This measures parallel sentence matching and does not measure translation
generation or quality. A leading 4,048-fixture CPU subset includes only the
Italian and German blocks, so it supports the two corresponding directions.
The full comparison uses 6,072 fixtures.
