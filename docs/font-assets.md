# Font assets and font source policy

This document records the provenance, license, real table/cmap facts and
packaging path of the fonts bundled with `quirewise-pdf`, and describes the
internal font-source provider used by the reader side.  Audit logs, JSON
reports and local build transcripts are kept outside the source package and
are not part of the distribution.

## 1. Bundled font assets

Three font programs are bundled as compiled byte arrays. None is installed
as a standalone font. The Arabic face is reserved for the Flow writer.
The read-side provider continues to enumerate its original two faces.

| Asset | SHA-256 | Bytes | Family / style (from name table) | Units/em | Glyphs | Mapped code points |
|---|---|---|---:|---|---:|---:|---:|
| `assets/font.ttf` | `bfb7bb691513f12e734dc346c03a03f784912432d7e3fa8e56efcf906fe86b3d` | 2,049,096 | Noto Sans Regular (variable: wght 100..900 default 400, wdth 62.5..100 default 100); version 2.015 | 1000 | 4,515 | 3,094 |
| `assets/cjk.ttf` | `f348f9897fc2e703dfdaefedf28110135bf9f5b64fc9ee60c8b9949bb26d79e1` | 2,455,820 | Noto Sans SC Thin (typographic family "Noto Sans SC", subfamily "Thin"); version 2.004-H2 | 1000 | 8,386 | 7,710 |
| `assets/arabic.ttf` | `63111b5b2e074dd48cc67692e0a2726d86ee94c1c37fe8598257b7b4e87e869e` | 844,676 | Noto Sans Arabic Regular 2.012 (variable) | 1000 | 1,711 | 1,561 |

The unmodified [Arabic font](https://github.com/google/fonts/blob/8b0a1d0f5983c89bc2b93f1b5fb55f9e252744b5/ofl/notosansarabic/NotoSansArabic%5Bwdth%2Cwght%5D.ttf)
is distributed under [OFL 1.1](https://github.com/google/fonts/blob/8b0a1d0f5983c89bc2b93f1b5fb55f9e252744b5/ofl/notosansarabic/OFL.txt).
The two original assets have the provenance limitations described below.

License and notice files:

- `assets/OFL.txt` (4,489 B, SHA-256 `bf51547e7634b219e85d0391a5836850696497e0cef079857978f286b5d9377f`):
  SIL Open Font License 1.1 with `Copyright 2022 The Noto Project Authors
  (https://github.com/notofonts/latin-greek-cyrillic)`.
- `assets/NOTICE-fonts.txt`: all three fonts' copyright notices (name ID 0)
  and identity facts.  `OFL.txt` carries the Noto Sans (Latin/Greek/Cyrillic)
  copyright line only; the CJK asset's copyright is Adobe's, so the notice
  file was added to satisfy OFL condition 2 for the bundled fonts.  Both
  files are installed to `${CMAKE_INSTALL_DATADIR}/doc/QuirewisePdf`.

## 2. Provenance and license findings

- **Repository history**: `assets/font.ttf`, `assets/cjk.ttf`, `assets/OFL.txt`
  and `assets/sRGB.icc` were all introduced by the single package import
  commit `ac0f4304cbdca54cd02290a2e3c68db5037dea53` ("Quirewise 0.5.0: pdf
  package", 2026-11-28).  No earlier history, download script, upstream URL,
  pinned upstream hash or subsetting script is tracked in this repository.
- **Project records**: `docs/reports/P0_CJK_2026-11-23.md` states that the
  writer embeds "Noto Sans (OFL-1.1)" for Latin and "Noto Sans SC
  common-character subset (OFL-1.1, ~2.45 MB)" for CJK.
- **Font name tables** (records stored inside the assets):
  - `font.ttf`: name ID 0 `Copyright 2022 The Noto Project Authors
    (https://github.com/notofonts/latin-greek-cyrillic)`; name ID 13
    "licensed under the SIL Open Font License, Version 1.1"; name ID 3
    `2.015;GOOG;NotoSans-Regular`; vendor `GOOG`.  Head timestamp:
    modified 2024-11-20.  Tables include `fvar/gvar/HVAR/MVAR/avar/STAT`
    (variable font).  No sign of local modification, but there is no upstream
    hash to confirm byte identity.
  - `cjk.ttf`: name ID 0 `(c) 2014-2021 Adobe (http://www.adobe.com/), with
    Reserved Font Name 'Source'.`; name ID 13 "licensed under the SIL Open
    Font License, Version 1.1"; name ID 3 `2.004;ADBO;NotoSansSC-Thin;ADOBE`;
    vendor `ADBO`.  Head timestamps: created 2021-04-29, modified
    2026-11-23.  This is a **Modified Version** (common-character subset,
    6,763 CJK ideographs + kana/bopomofo/fullwidth) of Noto Sans SC Thin
    produced locally on 2026-11-23.  It does not use the reserved name
    "Source" in its primary name, and it stays under the OFL.
- **License conclusion**: all three assets may be redistributed with the package
  under the SIL Open Font License 1.1, provided the copyright notices and the
  license accompany the fonts and they are not sold by themselves.  The
  in-tree `OFL.txt` lacked the Adobe copyright notice for the CJK asset and
  the package had no install rule for either file; this change added
  `assets/NOTICE-fonts.txt` and installs both notice files.  No third-party
  font package was introduced, no system font is copied into the package, and
  no external shaping/typography engine is invoked.
- **Remaining provenance gaps** (not license failures):
  - for the original two assets, no upstream acquisition record (URL/hash/date) or subsetting script is
    retained, so "byte-identical to upstream" is not established and the CJK
    subset cannot be reproduced from this repository alone.  The name-table
    version strings and timestamps above are the available records;
  - `OFL.txt` itself was left unchanged; `NOTICE-fonts.txt` supplies the
    missing CJK copyright and reserved-name statement.  Updating the license
    file's copyright block is left to the product owner if a single-file
    notice is preferred.
- **Weight risk**: `cjk.ttf` identifies itself as **Thin** (name IDs 1/4/6/17:
  Noto Sans SC Thin / NotoSansSC-Thin) while its OS/2 `usWeightClass` is 400.
  The provider reports both facts (subfamily `Thin`, weight class 400) so
  callers can distinguish the nominal weight from the names.  Rendering CJK
  body text with the bundled Thin face may look lighter than expected; this
  is a capability gap for font selection and visual acceptance, not a license
  issue.

## 3. Real table and cmap facts

- `font.ttf`: sfnt TrueType; tables `GDEF GPOS GSUB HVAR MVAR OS/2 STAT avar
  cmap fvar gasp glyf gvar head hhea hmtx loca maxp name post prep`;
  `unitsPerEm=1000`, `maxp.numGlyphs=4515`, `OS/2.usWeightClass=400`,
  `fsType=0`; cmap subtables format 4 (3,1 and 0,3; 3006 mapped) and format
  12 (3,10 and 0,4; 3094 mapped); 64 merged ranges, 3006 BMP + 88 non-BMP;
  ASCII 0x20..0x7E all mapped (Basic Latin also maps U+0000 and U+000D, 97
  code points).  Coverage: 96 Latin-1 Supplement, 128 Latin Extended-A, 208
  Latin Extended-B, 121 Greek, 256 Cyrillic, 111 General Punctuation, 33
  Currency, 80 Letterlike; **zero** CJK/Hangul/kana/emoji; U+2014 and U+00A0
  are mapped.
- `cjk.ttf`: sfnt TrueType; tables `GDEF GPOS GSUB OS/2 STAT cmap gasp glyf
  head hhea hmtx loca maxp name post prep vhea vmtx`; `unitsPerEm=1000`,
  `maxp.numGlyphs=8386`, `OS/2.usWeightClass=400`, `fsType=0`; cmap format 4
  (3,1 and 0,3; 7710 mapped) plus format 14 variation selectors (not counted
  as default mappings); 3,632 merged ranges, all BMP; ASCII 0x20..0x7E all
  mapped.  Coverage: 6763 CJK Unified Ideographs (GB2312 level 1+2 common
  set), 83 Hiragana, 87 Katakana, 37 Bopomofo, 224 Halfwidth/Fullwidth
  Forms, 64 CJK Symbols and Punctuation, 76 Box Drawing; **zero** Hangul
  Syllables, Ext-A/Ext-B, emoji; U+2014, U+00A0, U+00B7, U+20AC and U+FFFD
  are **not** mapped; U+3000 (ideographic space) is mapped.  Both 26-character
  and 14-character Chinese samples in the project test corpus, and the common
  contract string `中文测试：合同、条款、签名。`, are fully covered.
- Other tables in the repository that could be mistaken for bundled font or
  metric assets:
  - `src/pdf_write.c` `qw_pdfw_helvetica_widths[95]`: Helvetica advance
    widths for ASCII 32..126 in 1/1000 em, written into the source as a
    constant and used only for the writer's own base-14 Helvetica layout.
    It is not a font program and carries no separate license; it is part of
    the Apache-2.0-licensed source.  No other standard-14 width table is bundled.
  - `src/pdf_encoding.c`: in-source WinAnsi (CP1252 high range), PDFDoc
    Encoding, Adobe glyph-name-to-Unicode subset and simple-font encoding
    tables derived from PDF 32000 Annex D and the Adobe Glyph List; source
    code under the repository Apache-2.0 license; no external generated table file.
  - `assets/sRGB.icc` (3,144 B, SHA-256
    `2b3aa1645779a9e634744faf9b01e9102b0c9b88fd6deced7934df86b949af7e`):
    an sRGB IEC61966-2.1 monitor profile whose `cprt` tag says
    `Copyright (c) 1998 Hewlett-Packard Company` (CMM `Lino`, platform
    `MSFT`).  It is embedded for PDF/A output, not a font.  Its provenance
    and license text are not recorded in this repository and should be
    resolved before release packaging; it was not modified or replaced here.
- No `*.ttf/*.otf/*.ttc/*.woff` or other font packs exist elsewhere under
  `libraries/` outside `libraries/quirewise-pdf/assets/` (a `.pfm` test
  sample under `quirewise-conformance`/`quirewise-image` is an image format
  sample, not a font).  The PDF SDK repository bundles no font files and
  embeds none of its own.

## 4. Build and packaging path

- `CMakeLists.txt` runs `tools/embed_font.py` at build time to turn
  `assets/font.ttf` → `font_data.c` (`qw_pdf_embedded_font_bytes/_size`),
  `assets/cjk.ttf` → `cjk_data.c` (`qw_pdf_cjk_font_bytes/_size`), and
  `assets/arabic.ttf` → `arabic_data.c` (`qw_pdf_arabic_font_bytes/_size`).
  All three arrays are compiled into `quirewise_pdf`.
- The writer uses F8 for the Latin subset and F9 for the CJK subset.
  F10 shares the F8 program using a CID encoding. F11 embeds the Arabic
  program when needed. The subsetter in `src/font/pdf_font.c` rebuilds only `cmap/glyf/head/hhea/hmtx/
  loca/maxp`, so variation tables (`fvar/gvar/...`) are dropped and the
  default instance (wght 400, wdth 100) is used for `font.ttf`.
- `quirewise_pdf_font_test` compiles with `QW_PDF_FONT_ASSET=assets/font.ttf`.
  The font-source tests are registered as `quirewise_pdf_font_source` and
  `quirewise_pdf_font_source_negative`; their synthetic fixtures are generated
  at build time under the build tree (see §6) and the tests also read the real
  assets through `QW_PDF_T05_ASSET_DIR`.
- Installed artifacts: the fonts are inside the static/shared library binary,
  not as separate files.  `assets/OFL.txt` and `assets/NOTICE-fonts.txt` are
  installed under `share/doc/QuirewisePdf`; release packaging must carry that
  directory into every distributed product.  The fonts themselves are not
  installed as files, and system fonts are never copied into the build tree
  or package.

## 5. Font source provider (`src/font/pdf_font_source*.{c,h}`)

Internal module (not installed; public document-level configuration is out of
scope for this change).  Resolution order for a request:

1. a valid embedded font program supplied by the document — a bare CFF/Type1
   program is accepted as an opaque embedded program with unknown coverage;
2. explicit user directories, in configured order;
3. host system directories, only when enabled (configured directories, else
   platform defaults: Windows `%WINDIR%\Fonts` and
   `%LOCALAPPDATA%\Microsoft\Windows\Fonts`; Linux XDG/user dirs plus
   `/usr/local/share/fonts`, `/usr/share/fonts`; macOS user and system
   library font dirs);
4. built-in assets (`noto-sans`, `noto-sans-sc`).

Default policy: configured user directories allowed, **system fonts off**.
`QW_PDF_FONT_POLICY_DETERMINISTIC` ignores user and system directories
entirely, so only document and built-in programs are consulted.  Two provider
handles are fully isolated (configuration, catalog, cache, diagnostics).
Every effective configuration change bumps `config_generation`, drops the
catalog/loaded bytes and diagnostics, and invalidates previously returned
face pointers; `refresh()` re-probes without changing configuration.

- **Parsing**: TrueType/OpenType sfnt and TTC collections are probed by
  reading only the table directory and metadata tables (head/hhea/maxp/OS2/
  post/name/cmap/fvar tags); outlines are not interpreted.  Directory scans
  recurse up to 3 levels, walk sorted paths, ignore non-font extensions, and
  diagnose corrupt files individually without failing the catalog.  Files
  larger than `max_font_bytes` (default 64 MiB) are skipped with
  `pdf/font/too_large`; `max_dir_entries` and `max_faces` bound scans.
- **Matching**: PDF subset prefixes are stripped; ASCII case is folded and
  spaces/hyphens/underscores/dots ignored; family, legacy family, full name,
  PostScript name and family+style composites are compared.  Requests may
  carry `weight` (1..1000) and `italic`; style preference breaks ties and the
  earlier source/directory wins, so order is stable.  Same-name candidates
  skipped by order are counted in `resolution.shadowed` and reported as
  `pdf/font/conflict`.
- **Coverage/blank distinction**: `QwPdfFontGlyphStatus` separates `MAPPED`,
  `WHITESPACE_MAPPED` (real blank with a space glyph), `WHITESPACE_UNMAPPED`
  (real blank, glyph not needed), `MISSING` (non-whitespace unmapped) and
  `UNKNOWN` (opaque program).  `QwPdfFontCoverage` aggregates these counts.
  Missing characters never reject a face; callers decide fallback per glyph.
- **Layout-model mapping**: `resolution.source` is the actual face origin
  (EMBEDDED/USER_DIRECTORY/SYSTEM/BUILTIN); `qw_pdf_font_source_layout_source()`
  recommends `SUBSTITUTE` when `substituted` is set (a requested name was not
  used).  `used_embedded`, `fallback` and `shadowed` give the trace needed
  for the layout model's font source and flags; license, path and hash stay
  in this module's records and diagnostics because the layout model does not
  carry them.
- **Diagnostics**: stable `pdf/font/*` tokens (see `pdf_font_source.h`):
  `dir_missing`, `dir_unreadable`, `limit`, `empty`, `too_large`,
  `unreadable`, `not_font`, `truncated`, `corrupt_metrics`, `corrupt_name`,
  `corrupt_cmap`, `corrupt_outline`, `changed`, `embedded_corrupt`,
  `embedded_not_font`, `embedded_no_coverage`, `glyph_missing`, `no_match`,
  `no_resources`, `conflict`, `fallback`, `deterministic`, `system_disabled`,
  `builtin_missing`.  Unresolved requests return
  `QW_STATUS_ERR_UNSUPPORTED` with error code `pdf/font/not_found` and a
  zeroed resolution (`source=UNRESOLVED`); the reason is in diagnostics.
  Diagnostics are per provider, appended by scan/resolve, cleared explicitly,
  on refresh or on configuration change.

## 6. Tests and verification

- `tests/pdf_font_source_test.c` (CTest `quirewise_pdf_font_source`):
  built-in manifest/integrity, offline resolution and cmap coverage of the
  real assets, embedded priority/corruption/partial coverage/opaque programs,
  user-directory order and same-name conflicts, style selection, recursive
  scan, ignored non-font files, missing/corrupt diagnostics, changed-file
  refresh, system on/off and deterministic mode, two-handle isolation,
  missing/substitute/real-blank classification.
- `tests/pdf_font_source_negative_test.c` (CTest
  `quirewise_pdf_font_source_negative`): API misuse, malformed requests,
  byte/face/entry budgets, corrupt-only catalog, refresh/diagnostics clearing,
  accessing a regular file as a directory.
- `tests/tools/make_t05_fixtures.py` generates the synthetic fixtures at
  build time under the build tree (`t05-fixtures`).  They are self-authored
  minimal sfnt files; no third-party font data is involved.  Damaged
  fixtures cover not-a-font, empty, truncated, bad cmap and bad name.
- Local verification: the full SDK CTest suite passes 90/90 tests (86
  pre-existing, 2 layout-model tests, 2 font-source tests); the library
  build and the test executables were produced with GCC 15.2.0 on Windows
  x64.

## 7. Capability and gap list for font selection and fallback

Available from the provider (verified by the tests):

- Built-in Latin: Noto Sans Regular, 3,094 code points — Latin, Greek,
  Cyrillic, punctuation/currency; no CJK/kana/Hangul/emoji.
- Built-in CJK: Noto Sans SC Thin, 7,710 code points — 6,763 GB2312 common
  ideographs, kana, bopomofo, fullwidth forms, ASCII; no Hangul syllables,
  no Ext-A/Ext-B/rare ideographs, no emoji, no em dash/euro/nbsp; Thin weight.
- Optional user directories and host system fonts (toggle; never copied).
  On the Windows test host, 854 font files were indexed in about 0.6 s
  (885 faces from 2 directories); Arial, Times New Roman, Courier New,
  Microsoft YaHei and SimSun resolved with the expected coverage.  Two
  >64 MiB commercial fonts were skipped with `too_large`, and `mstmc.ttf`
  (non-font bytes) was diagnosed `not_font`.
- Gaps that font selection must decide (no new font packs are shipped):
  - **Standard 14**: no bundled outlines for Helvetica/Times/Courier/Symbol/
    ZapfDingbats.  Latin text can substitute built-in Noto Sans, metrics come
    from PDF widths/AFM; Symbol and ZapfDingbats have no built-in coverage —
    offline deterministic rendering of those needs self-developed glyphs or
    an explicit user/system font.  This is the main standard-14 gap.
  - **CJK**: Thin weight, GB2312-level coverage only; Hangul and rare/
    traditional characters fall to user/system fonts or remain missing.
  - **Fallback selection**: with system fonts enabled, coverage fallback over
    all sources is order-dependent (on the test host it picked DengXian for
    a CJK request).  Callers should request explicit families (`Noto Sans SC`)
    or use deterministic mode for reproducible substitutes; the provider's
    `ALLOW_FALLBACK` is a last resort, not a script shaper.
  - **Coverage introspection**: embedded bare CFF/Type1 programs are opaque
    to this module (`UNKNOWN` coverage); glyph presence is determined through
    the PDF encoding/CMap/charstrings and the existing outline readers.
  - **Bidi/shaping/vertical metrics** are outside this module.
- `fsType` from OS/2 is exposed on every face.  Bundled assets are
  `fsType=0`; typical host fonts report `fsType=8` (editable embedding).
  Since only host fonts are read for on-the-fly rendering and never embedded
  or redistributed, this does not change reading policy, but any later
  writer/embedding path must respect `fsType` and must not package host fonts.

## 8. Reproduce

Build and test `libraries/quirewise-pdf` following the project README, with
the sibling package source directories supplied as in the README's example;
the font-source tests are then available as `quirewise_pdf_font_source` and
`quirewise_pdf_font_source_negative`.  In short:

```powershell
cmake -S libraries/quirewise-pdf -B build -G Ninja -DCMAKE_BUILD_TYPE=Release `
  -DQUIREWISE_TYPES_SOURCE_DIR="$PWD/libraries/quirewise-types" `
  -DQUIREWISE_CORE_SOURCE_DIR="$PWD/libraries/quirewise-core" `
  -DQUIREWISE_DEFLATE_SOURCE_DIR="$PWD/libraries/quirewise-deflate" `
  -DQUIREWISE_CRYPTO_SOURCE_DIR="$PWD/libraries/quirewise-crypto" `
  -DQUIREWISE_JBIG2_SOURCE_DIR="$PWD/libraries/quirewise-jbig2" `
  -DQUIREWISE_CCITT_SOURCE_DIR="$PWD/libraries/quirewise-ccitt" `
  -DQUIREWISE_JPEG_SOURCE_DIR="$PWD/libraries/quirewise-jpeg" `
  -DQUIREWISE_PNG_SOURCE_DIR="$PWD/libraries/quirewise-png" `
  -DQUIREWISE_JP2_SOURCE_DIR="$PWD/libraries/quirewise-jp2"
cmake --build build
ctest --test-dir build --output-on-failure
```

The synthetic fixtures are generated during the build; no local absolute
paths or pre-existing build directories are required.
