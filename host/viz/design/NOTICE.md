# Design assets: notices

The Sentinel-RT dashboard (`host/viz/`) is MIT-licensed (see `LICENSE` at the repository root).
The files in this directory come from elsewhere and keep their own licences:

| File(s) | Origin | Licence | Changes |
| --- | --- | --- | --- |
| `tokens.css` | Benchtop Lab design tokens ("athrix" palette: paper, sand, charcoal, blue, coral, sage ramps; type scale; spacing), © 2026 Benchtop Lab contributors | Apache-2.0 (SPDX header kept in the file) | none; one provenance line added to the header comment |
| `fonts.css` | Benchtop Lab `fonts.css` (self-hosted `@font-face` rules with metric-matched fallbacks), © 2026 Benchtop Lab contributors | Apache-2.0 (SPDX header kept) | `url()` paths changed from `../fonts/` to `fonts/`; header notes the change |
| `fonts/instrument-serif/*.woff2` | Instrument Serif, © The Instrument Serif Project Authors; Latin / Latin-Ext subsets | SIL Open Font License 1.1: `fonts/instrument-serif/OFL.txt` | subset only, see `UPSTREAM.md` |
| `fonts/geist/*.woff2` | Geist, © The Geist Project Authors (Vercel); subsets | SIL Open Font License 1.1: `fonts/geist/OFL.txt` | subset only, see `UPSTREAM.md` |
| `fonts/geist-mono/*.woff2` | Geist Mono, © The Geist Project Authors (Vercel); subsets | SIL Open Font License 1.1: `fonts/geist-mono/OFL.txt` | subset only, see `UPSTREAM.md` |
| `../static/Dune_Rise.woff2` | Dune Rise, © 2021 Fontswan, Reserved Font Name "Dune Rise" | SIL Open Font License 1.1: `../static/License.txt` | none |
| `../static/Roboto-Regular.ttf`, `Roboto-Medium.ttf`, `Roboto-Bold.ttf` | Roboto | Apache-2.0: `../static/Roboto-LICENSE.txt` | none |
| `../static/timeline.js` | Bundle of `../ui/` with OpenUI, React and Zod | see `../static/timeline-LICENSES.txt` | bundled and minified |

`cobalt.css` is part of Sentinel-RT (MIT). Each Geist and Instrument Serif directory keeps its `OFL.txt` and `UPSTREAM.md` (source release, subsetting, SHA-256
of every file) with the fonts; none of those has a Reserved Font Name. All fonts are
served by `viz.py` from `design/` and `static/` only; the dashboard loads nothing from a CDN.

The Apache License 2.0 text is in `LICENSE-Apache-2.0.txt` (also <https://www.apache.org/licenses/LICENSE-2.0>).
