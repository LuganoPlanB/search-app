// Copyright (C) 2026-2027 Denis Roio, Plan B foundation
// SPDX-License-Identifier: GPL-3.0-or-later

import { readFile } from "node:fs/promises";
import { createRequire } from "node:module";
import { join, resolve } from "node:path";
import { Worker as NodeWorker } from "node:worker_threads";
import { fileURLToPath, pathToFileURL } from "node:url";
import { performance } from "node:perf_hooks";

const [mode, inputDirectory, outputDirectory, ocrData] = process.argv.slice(2);
if (!["translate", "ocr"].includes(mode) || !inputDirectory || !outputDirectory)
    throw new Error("Usage: node qvac_enrichment_wasm.mjs translate|ocr INPUT_DIR SAMPLE_DIR [ENG_TRAINEDDATA]");
const fixture = fileURLToPath(new URL("fixtures/qvac-enrichment.json", import.meta.url));
const data = JSON.parse(await readFile(fixture, "utf8"));
const inputs = resolve(inputDirectory);
const output = resolve(outputDirectory);
globalThis.fetch = () => { throw new Error("Network fetch disabled in local samples"); };
const started = performance.now();

function result(id, text, sampleStarted, initMs) {
    console.log(JSON.stringify({id, text, init_ms: initMs.toFixed(2),
        elapsed_ms: (performance.now() - sampleStarted).toFixed(2),
        peak_rss_kib: process.resourceUsage().maxRSS, observed_utc: new Date().toISOString()}));
}

if (mode === "translate") {
    const {BatchTranslator, TranslatorBacking} = await import(
        pathToFileURL(join(inputs, "translation-runtime/package/translator.js")));
    // Bergamot 0.4.9's distributed worker uses CommonJS. The fixture
    // preparation recipe puts its unmodified bytes in a .cjs sibling.
    globalThis.Worker = class {
        constructor(url) {
            const worker = new URL("translator-worker.cjs", url);
            this.inner = new NodeWorker(worker);
        }
        addEventListener(event, callback) {
            this.inner.on(event, value => callback({data: value}));
        }
        postMessage(message) { this.inner.postMessage(message); }
        terminate() { return this.inner.terminate(); }
    };
    async function bytes(name) {
        const input = await readFile(join(inputs, "translation-model", name));
        return input.buffer.slice(input.byteOffset, input.byteOffset + input.byteLength);
    }
    class LocalBacking extends TranslatorBacking {
        async loadModelRegistery() { return [{from: "xx", to: "en"}]; }
        async loadTranslationModel() {
            return {
                model: await bytes("model.intgemm.alphas.bin"),
                vocabs: [await bytes("vocab.spm")],
                shortlist: await bytes("lex.50.50.xxen.s2t.bin"),
            };
        }
    }
    const options = {workers: 1, useNativeIntGemm: false, cacheSize: 0};
    const translator = new BatchTranslator(options, new LocalBacking(options));
    try {
        for (const [index, item] of data.translations.entries()) {
            const sampleStarted = performance.now();
            const translated = await translator.translate({from: "xx", to: "en", text: item.query, html: false});
            result(item.id, translated.target.text, sampleStarted, index === 0 ? sampleStarted - started : 0);
        }
    } finally {
        await translator.delete();
    }
} else if (mode === "ocr") {
    const require = createRequire(import.meta.url);
    const createTess = require(join(inputs, "ocr-runtime/package/tesseract-core-lstm.wasm.js"));
    const tess = await createTess();
    tess.FS.writeFile("/eng.traineddata", await readFile(ocrData ?? join(inputs, "eng.traineddata")));
    const api = new tess.TessBaseAPI();
    try {
        if (api.Init(null, "eng", 1, undefined) !== 0) throw new Error("Failed to load local eng OCR model");
        api.SetPageSegMode(11);
        const init = performance.now() - started;
        for (const image of data.images) {
            const sampleStarted = performance.now();
            tess.FS.writeFile("/input", await readFile(join(output, image.id + ".png")));
            if (api.SetImageFile(1, 0) === 1 || api.Recognize(null) !== 0) throw new Error("OCR failed");
            result(image.id, api.GetUTF8Text(), sampleStarted, init);
        }
    } finally {
        api.End();
    }
}
