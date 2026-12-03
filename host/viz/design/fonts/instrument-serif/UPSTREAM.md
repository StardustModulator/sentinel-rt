<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Instrument Serif: upstream record

- Upstream project: <https://github.com/Instrument/instrument-serif> (SIL Open Font License 1.1, no Reserved Font Name; `OFL.txt` here is the Google Fonts repository's `ofl/instrumentserif/OFL.txt`, fetched 2026-12-01).
- Source: `InstrumentSerif-Regular.ttf` and `InstrumentSerif-Italic.ttf` (version 1.000, single weight 400) from <https://github.com/google/fonts/tree/0b58fb370093f9a9f4ff785d94405710b79de67c/ofl/instrumentserif>, the Google Fonts build of upstream commit `65c0ef2`.
- Files: WOFF2 **subsets** (Latin and Latin-Extended, see the ranges in `tools/subset-fonts.sh`) made with
  fontTools 4.69.1 `pyftsubset`: glyph coverage reduced and hinting dropped, outlines, metrics, OpenType
  features and names otherwise unchanged. The OFL allows this; with no Reserved Font Name the family keeps its name.
- Used by: `docs/assets/stylesheets/fonts.css` (its `unicode-range` values match the subset ranges).
- To update: change the pinned URL and SHA-256 in `tools/subset-fonts.sh`, run it, refresh the checksums below,
  and rebuild the docs. The script is deterministic: the same inputs give byte-identical files.

| File | SHA-256 |
| --- | --- |
| `instrument-serif-latin-ext-italic.woff2` | `06450f21d1e11d1bd56beaf59a61ba8ef718fc993c4c4a9134d81a43e76f25ea` |
| `instrument-serif-latin-ext-normal.woff2` | `85c895a88474f8e4c0d2230fa46b1520c11386e3d69d2942d2287083ffbe2ccf` |
| `instrument-serif-latin-italic.woff2` | `ff580e6674a08aee9cadda7c45fb5ae961be207a86192062c0f074d805edc073` |
| `instrument-serif-latin-normal.woff2` | `96811af0d583762bf60d8aabc4a0d5395dd7e7263249d954b7a6a580c935f6a3` |
