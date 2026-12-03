<!-- SPDX-License-Identifier: CC-BY-4.0 -->

# Geist: upstream record

- Upstream project: <https://github.com/vercel/geist-font> (SIL Open Font License 1.1, no Reserved Font Name; `OFL.txt` here is `geist-font/OFL.txt` from the release archive, fetched 2026-12-01).
- Source: `Geist[wght].ttf` and `Geist-Italic[wght].ttf` (version 1.900, variable, wght 100–900) from the release archive `geist-font-v1.9.2.zip` (<https://github.com/vercel/geist-font/releases/tag/v1.9.2>).
- Files: WOFF2 **subsets** (Latin and Latin-Extended, see the ranges in `tools/subset-fonts.sh`) made with
  fontTools 4.69.1 `pyftsubset`: glyph coverage reduced and hinting dropped, outlines, metrics, OpenType
  features and names otherwise unchanged. The OFL allows this; with no Reserved Font Name the family keeps its name.
- Used by: `docs/assets/stylesheets/fonts.css` (its `unicode-range` values match the subset ranges).
- To update: change the pinned URL and SHA-256 in `tools/subset-fonts.sh`, run it, refresh the checksums below,
  and rebuild the docs. The script is deterministic: the same inputs give byte-identical files.

| File | SHA-256 |
| --- | --- |
| `geist-latin-ext-wght-italic.woff2` | `838dd8b591e555e77cd810d9aa747fc9db5461f8e4bf408831983a1e702776cf` |
| `geist-latin-ext-wght-normal.woff2` | `4472b71c9ba4074c271d62d0792967f7b4f168b1e335e0f251a428e6cd9c5d41` |
| `geist-latin-wght-italic.woff2` | `7bdd4307e2c243fe1c28613ff5911ad9d96d1a31df0b57f67ef1ecb443a15970` |
| `geist-latin-wght-normal.woff2` | `496d00ea5ee8bdeed4418af52823150a7ad17868b157501ed70035aa0e52788b` |
