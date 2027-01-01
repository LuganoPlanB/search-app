# Copyright (C) 2026-2027 Denis Roio, Plan B foundation
# SPDX-License-Identifier: GPL-3.0-or-later

"""Generate fixed-width token fixtures from v2/v3 and a separate synthetic load."""

import argparse
import hashlib
import json
from pathlib import Path
import random

FIXTURES = Path(__file__).resolve().parents[3] / "tests/fixtures"
WIDTH = 128
LOAD = 2400
PROFILES = ("bge", "e5half", "bgr", "mmfull")

TOPICS = [
('Library archives','Bibliothèque municipale','Stadtbibliothek','Biblioteca civica','Biblioteca pública'),
('Public transport','Transports publics','Nahverkehr','Trasporti pubblici','Transporte público'),
('Theatre workshops','Ateliers de théâtre','Theaterkurse','Laboratori teatrali','Talleres de teatro'),
('Water services','Service des eaux','Wasserversorgung','Servizio idrico','Servicio de agua'),
('School enrolment','Inscriptions scolaires','Schulanmeldung','Iscrizioni scolastiche','Matrícula escolar'),
('Community sports','Sports de quartier','Vereinssport','Sport di quartiere','Deportes de barrio'),
('Waste collection','Collecte des déchets','Abfallentsorgung','Raccolta rifiuti','Recogida de residuos'),
('Housing office','Bureau du logement','Wohnungsamt','Ufficio alloggi','Oficina de vivienda'),
('Museum tours','Visites du musée','Museumsführungen','Visite al museo','Visitas al museo'),
('Street maintenance','Entretien des rues','Straßenunterhalt','Manutenzione stradale','Mantenimiento de calles')]
TEMPLATES = [
['Registration for {a} in {town} closes on {date}. Bring the original receipt to room {room} before {hour}.','The {b} desk now handles changes for groups of {n} people or more.','Applications sent after the deadline will be reviewed next month by office {code}.','A paper copy of the previous schedule remains available in the main hall.'],
['Les inscriptions pour « {a} » à {town} se terminent le {date}. Le guichet {room} ferme à {hour}.','Le service « {b} » accepte les demandes de groupes à partir de {n} personnes.','Le dossier {code} sera examiné le mois prochain si le justificatif manque.','Un exemplaire du calendrier précédent reste disponible à la réception.'],
['Die Anmeldung für {a} in {town} endet am {date}. Bitte die Quittung vor {hour} Uhr in Zimmer {room} abgeben.','Das Team für {b} bearbeitet Änderungen für Gruppen ab {n} Personen.','Fehlende Unterlagen zum Vorgang {code} können nächsten Monat nachgereicht werden.','Eine Kopie des alten Terminplans liegt im Eingangsbereich aus.'],
['Le iscrizioni per {a} a {town} chiudono il {date}. Consegnare la ricevuta allo sportello {room} prima delle {hour}.','Il settore {b} gestisce le modifiche per gruppi di almeno {n} persone.','La pratica {code} sarà riesaminata il prossimo mese se mancano documenti.','Una copia del vecchio calendario è disponibile in portineria.'],
['El plazo para {a} en {town} termina el {date}. Entregue el recibo en la sala {room} antes de las {hour}.','El departamento de {b} gestiona los cambios para grupos de al menos {n} personas.','El expediente {code} se revisará el próximo mes si falta documentación.','Hay una copia del calendario anterior en recepción.']]


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def read_sets(fixtures):
    sets = []
    for version in (2, 3):
        data = {"version": version, "source_sha256": {}}
        for kind, width in (("documents", 2), ("judgments", 3)):
            name = f"retrieval-v{version}-{kind}.tsv"
            path = fixtures / name
            rows = [line.split("\t") for line in path.read_text(encoding="utf-8").splitlines()]
            if len(rows) != (30 if kind == "documents" else 11) or any(len(row) != width for row in rows):
                raise ValueError(f"Unexpected v{version} {kind} fixture")
            data[kind] = rows
            data["source_sha256"][name] = digest(path)
        sets.append(data)
    return sets


def synthetic_load():
    rng = random.Random(30101)
    towns = "Lugano Como Zürich Madrid Dijon Trento Bonn Sevilla Nîmes Bern Lyon Bilbao Torino".split()
    load = []
    for index in range(LOAD):
        lang = index % len(TEMPLATES)
        a, b = rng.sample(TOPICS, 2)
        parts = [TEMPLATES[lang][0], *rng.sample(TEMPLATES[lang][1:], rng.randint(1, 3))]
        load.append(" ".join(parts).format(
            a=a[lang], b=b[lang], town=rng.choice(towns),
            date=f"{rng.randint(1, 28):02}.{rng.randint(1, 12):02}.2027",
            hour=f"{rng.randint(8, 19)}:30", room=rng.randint(1, 405),
            n=rng.randint(3, 30), code=f"R-{index:04}"))
    if len(set(load)) != LOAD:
        raise ValueError("Synthetic passages are not unique")
    return load


def generate(profile, tokenizer, fixtures, output):
    import tokenizers

    sets = read_sets(fixtures)
    load = synthetic_load()
    embed = profile in {"bge", "e5half"}
    engine = tokenizers.Tokenizer.from_file(str(tokenizer))
    engine.enable_truncation(max_length=WIDTH)
    pad, pad_id = ("[PAD]", 0) if profile == "bge" else ("<pad>", 1)
    if engine.token_to_id(pad) != pad_id:
        raise ValueError("Publisher tokenizer padding differs from the frozen profile")
    engine.enable_padding(length=WIDTH, pad_token=pad, pad_id=pad_id)

    def encode(query, document):
        if not embed:
            return engine.encode(query, document)
        prefix = ""
        if profile == "e5half":
            prefix = "query: " if query else "passage: "
        if profile == "bge" and query:
            prefix = "Represent this sentence for searching relevant passages: "
        return engine.encode(prefix + (query or document))

    rows = []
    queries = []
    for group in sets:
        docs = [text for _, text in group["documents"]]
        prompts = [text for _, text, _ in group["judgments"]]
        queries.extend(prompts)
        if embed:
            rows.extend([encode("", doc) for doc in docs])
            rows.extend([encode(query, "") for query in prompts])
        else:
            rows.extend(encode(query, doc) for query in prompts for doc in docs)
    judged_count = len(rows)
    rows.extend(encode("" if embed else queries[index % len(queries)], doc) for index, doc in enumerate(load))
    distinct = len({tuple(row.ids) for row in rows[judged_count:]})
    if distinct < 2000:
        raise ValueError("Too few distinct tokenized sustained fixtures")
    output.mkdir()
    with (output / "tokens.tsv").open("x", encoding="ascii", newline="\n") as stream:
        for row in rows:
            if len(row.ids) != WIDTH:
                raise ValueError("Unexpected token width")
            values = [("input_ids", row.ids), ("attention_mask", row.attention_mask)]
            if embed:
                values.append(("token_type_ids", row.type_ids))
            for name, vector in values:
                stream.write(name + " " + " ".join(map(str, vector)) + "\n")
    load_data = json.dumps(load, ensure_ascii=False).encode("utf-8")
    (output / "load.json").write_bytes(load_data)
    metadata = {"schema": 1, "profile": profile, "kind": "embedding" if embed else "reranking", "sequence": WIDTH,
                "judged_count": judged_count, "load_count": LOAD, "distinct_load_tokens": distinct, "sets": sets,
                "tokenizer_version": tokenizers.__version__, "tokenizer_sha256": digest(tokenizer),
                "tokens_sha256": digest(output / "tokens.tsv"), "load_sha256": digest(output / "load.json")}
    (output / "manifest.json").write_text(json.dumps(metadata, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", choices=PROFILES)
    parser.add_argument("tokenizer", type=Path)
    parser.add_argument("output", type=Path, help="Fresh private output directory.")
    parser.add_argument("--fixtures", type=Path, default=FIXTURES)
    args = parser.parse_args()
    generate(args.profile, args.tokenizer, args.fixtures, args.output)


if __name__ == "__main__":
    main()
