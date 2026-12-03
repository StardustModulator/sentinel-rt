<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Geist Mono: upstream record

- Upstream project: <https://github.com/vercel/geist-font> (SIL Open Font License 1.1, no Reserved Font Name; `OFL.txt` here is `geist-font/OFL.txt` from the release archive, fetched 2026-12-01).
- Source: `GeistMono[wght].ttf` (version 1.900, variable, wght 100–900) from the release archive `geist-font-v1.9.2.zip` (<https://github.com/vercel/geist-font/releases/tag/v1.9.2>). The italic is not vendored: code is never set in italics here.
- Files: WOFF2 **subsets** (Latin and Latin-Extended, see the ranges in `tools/subset-fonts.sh`) made with
  fontTools 4.69.1 `pyftsubset`: glyph coverage reduced and hinting dropped, outlines, metrics, OpenType
  features and names otherwise unchanged. The OFL allows this; with no Reserved Font Name the family keeps its name.
- Used by: `docs/assets/stylesheets/fonts.css` (its `unicode-range` values match the subset ranges).
- To update: change the pinned URL and SHA-256 in `tools/subset-fonts.sh`, run it, refresh the checksums below,
  and rebuild the docs. The script is deterministic: the same inputs give byte-identical files.

| File | SHA-256 |
| --- | --- |
| `geist-mono-latin-ext-wght-normal.woff2` | `992b94ba23a1e0ed2268200fb2f4fdce99d42e9b14001c93dafc2020d7b24b08` |
| `geist-mono-latin-wght-normal.woff2` | `5d835c790ef96a3060012f3f455fe84fa38038b6846a73fc32c2651d0b61d82b` |
