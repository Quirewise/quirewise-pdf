# T02 single-page layout sample (hand computed)

`page-sample.json` is the controlled single-page sample for the K1 unified
glyph layout model (`quirewise/pdf/pdf_layout.h`, layout model 1.0.0 / ABI 1).
It is authored by hand and is the reference for T04, T05, T06-T10 and T12:
the public builder must accept it, the immutable snapshot must hold it without
loss and the public accessors must return the same values (round-trip).

Machine-readable parts: `schema`, `model_version`, `abi_version`, `page`,
`scopes`, `fonts`, `sources`, `glyphs`, `clusters`, `unicode_pool`,
`logical_order`, `paint_order`. `description` and `case_index` are sample
metadata (the case index names the seven verified clusters).

## Conventions used by the sample

- Coordinates are **page user space** in PDF points, y up, after the Form
  local matrix; page /Rotate and /CropBox are not applied. The page is
  200 x 150 pt (MediaBox = CropBox [0,0,200,150], rotation 0, user_unit 1).
- Each scope owns the decoded content stream bytes in `content_hex`; a source
  `offset`/`span` indexes those bytes. All sample codes are literal, unescaped
  bytes, so `span == byte_length` and `content[offset..offset+span)` equals
  `code_bytes`; `code` is the big-endian value of `code_bytes`.
- `matrix` maps **em-normalised glyph space** (1.0 = one em) to page user
  space with the PDF convention `x' = a*x + c*y + e`, `y' = b*x + d*y + f`.
  It is composed as `CTM o Tm o scale(font_size)`, where `CTM` is the Form
  matrix inside a Form XObject (identity on the page).
- `origin = matrix * (0,0)`, `baseline = normalise(matrix_linear * (1,0))`,
  `advance = matrix_linear * (advance_em, 0)`, and with `up =
  matrix_linear * (0,1) * height_em` the selection quad is
  `[origin, origin+advance, origin+advance+up, origin+up]`.
  All sample glyphs use `height_em = 1.0`; ink bounds are the glyph outline
  ink envelope in page space (hand values, see each case).
- `glyphs[]` is in paint order (index == `paint_index`); `sources[]` is in
  content order; clusters carry both `logical_index` (reading order) and
  `paint_index`; both are permutations of 0..6.
- `visibility`: VISIBLE / INVISIBLE / BLANK / SEMANTIC_ONLY / UNKNOWN; for a
  cluster with glyphs it aggregates its glyphs (VISIBLE > INVISIBLE >
  SEMANTIC_ONLY > BLANK > UNKNOWN).
- A non-empty Unicode sequence requires `mapping_source != NONE` and
  `confidence != UNKNOWN`; an empty sequence requires `NONE` and `UNKNOWN`.
- The sample uses F1 (Helvetica-like TrueType, 1000 upem, embedded, two
  clusters of 10 pt and one rotated 12 pt in Form `Fm0`) and F2 (simple Type1
  ligature font, 12 pt) and F3 (Type0/CID, 10 pt); see `fonts`.

## Content bytes and source offsets

Page scope 0 (`PAGE_CONTENT`, 260 bytes):

| offset | bytes | meaning |
|---:|---|---|
| 32 | `01` | s0 code 0x0001 (one-to-many; 1 byte) |
| 73 | `66` | s1 code 0x0066 `f` |
| 74 | `69` | s2 code 0x0069 `i` (s1+s2 form one ligature glyph) |
| 115 | `00 04` | s3 code 0x0004 (zero-advance mark; 2 bytes) |
| 166 | `20` | s5 space, glyphless blank text |
| 208 | `00 05` | s6 code 0x0005 (drawable glyph without Unicode) |
| 251 | `41` | s7 `A`, glyphless semantic `/ActualText` "Hi" |

Form scope 1 (`FORM_XOBJECT`, `Fm0`, object 42 gen 0, 41 bytes, Form matrix
translate (10,20)):

| offset | bytes | meaning |
|---:|---|---|
| 32 | `52` | s4 code 0x0052 `R`, rotated 90 degrees counter-clockwise |

## Seven hand-computed cases

### 1. One-to-many — cluster 0 (s0, g0, g1)

`F1` 10 pt, `Tm = [1,0,0,1,20,100]`, no Form. Em matrix `[10,0,0,10,20,100]`;
`up = (0,10)`. Code 0x0001 maps to CID 11 and to two glyphs (GID 21, GID 22)
and two Unicode scalars `f` + `i` (`TO_UNICODE`, EXACT). Widths 0.5 em each:
g0 origin (20,100), advance (5,0); g1 origin (25,100), advance (5,0);
cluster advance (10,0), selection quad
`[(20,100),(30,100),(30,110),(20,110)]`.

### 2. Many-to-one — cluster 1 (s1, s2, g2)

`F2` 12 pt, `Tm = [1,0,0,1,50,100]`; em matrix `[12,0,0,12,50,100]`;
`up = (0,12)`. Codes 0x0066 + 0x0069 (`f`, `i`) map to one ligature glyph
(GID 9, no CID) and one cluster with Unicode `[f, i]` (`GLYPH_NAME`,
DERIVED). Width 0.8 em: advance (9.6,0), origin (50,100), quad
`[(50,100),(59.6,100),(59.6,112),(50,112)]`, ink `[50.6,100,59.0,108.4]`.

### 3. Zero advance — cluster 2 (s3, g3)

`F3` (Type0/CID) 10 pt, `Tm = [1,0,0,1,80,100]`; em matrix
`[10,0,0,10,80,100]`; `up = (0,10)`. Code `00 04` -> code 0x0004, CID 4,
GID 31, Unicode U+0301 (combining acute), `TO_UNICODE`, EXACT; advance
(0,0), so the next pen origin equals (80,100). Because the advance is zero
the selection quad is degenerate: `[(80,100),(80,100),(80,110),(80,110)]`.
Ink is still sharp: the mark outline occupies em `x[-0.1,0.1]`,
`y[0.4,0.8]`, i.e. page `[79,104,81,108]`. This is the required separation
between selection region and ink bounds.

### 4. Rotation + Form scope — cluster 3 (s4, g4)

Form `Fm0` has matrix `[1,0,0,1,10,20]`; inside it `F1` 12 pt with
`Tm = [0,1,-1,0,40,30]`. Composition:
`Form o Tm o scale(12) = [0,12,-12,0,50,50]`. Origin (50,50);
`baseline = normalise((0,12)) = (0,1)`; `advance = (0, 0.6*12) = (0,7.2)`;
`up = (-12,0)`; quad `[(50,50),(50,57.2),(38,57.2),(38,50)]`.
Glyph ink em `x[0.05,0.55]`, `y[0,0.7]` maps to
`X = 50 - 12y in [41.6,50]`, `Y = 50 + 12x in [50.6,56.6]`.

### 5. Glyphless blank — cluster 4 (s5)

Space U+0020 at page offset 166, `F1` 10 pt, origin (100,100), advance
(2.5,0) (0.25 em), `visibility = BLANK`, `ink = EMPTY`, no glyph record.
Selection quad `[(100,100),(102.5,100),(102.5,110),(100,110)]`.

### 6. Drawable glyph without Unicode — cluster 5 (s6, g5)

Code `00 05` at page offset 208 -> 0x0005, CID 5; `F3` 10 pt at (130,100);
GID 33; advance (5,0); glyph ink `[130.5,100,134.5,107]`; selection quad
`[(130,100),(135,100),(135,110),(130,110)]`. Unicode sequence is empty and
`mapping_source = NONE`, `confidence = UNKNOWN`; the glyph is still VISIBLE,
paintable and locatable.

### 7. Semantic-only /ActualText — cluster 6 (s7)

Raw code `A` at page offset 251 is replaced semantically by `/ActualText`
"Hi". No glyph is painted: cluster `glyph_count = 0`,
`visibility = SEMANTIC_ONLY`, `ink = EMPTY`; source keeps its raw code
mapping (`ENCODING_BASE`, DERIVED, U+0041) while the cluster carries
`[H, i]` from `ACTUAL_TEXT`, EXACT. Origin (110,100), advance (8,0)
(the chosen semantic selection width), selection quad
`[(110,100),(118,100),(118,110),(110,110)]`.

## Ordering

Reading order: c0 (x20), c1 (x50), c2 (x80), c4 (x100), c6 (x110), c5 (x130),
then the Form text c3 at (50,50):
`logical_order = [0,1,2,4,6,5,3]`. Paint order follows the content stream:
`paint_order = [0,1,2,3,4,5,6]`. Glyphs g0..g5 belong to clusters
0,0,1,2,3,5 with logical indices 0,0,1,2,6,5.

## Reproduce and verify

- The geometry numbers in `page-sample.json` are hand constants; only the byte
  offsets inside the literal content streams are derived mechanically. The
  public tests `tests/pdf_layout_test.c` and
  `tests/pdf_layout_negative_test.c` cover the same four hand cases, the
  glyphless and Unicode-less text forms and the failure contract in CTest.
- A minimal consumer that includes only `quirewise/pdf/pdf.h` builds this page
  through the public builder and reads it back through the public accessors;
  an independent checker recomputes matrix composition (`Form o Tm o scale`),
  baseline, advance, quad, ink/selection separation, cluster aggregates and
  mapping rules from the hand constants. Both tools are kept with this
  repository's change-review material, not in the installed package; this
  file is the authoritative derivation for the sample.
- Tracked text is UTF-8 without BOM and LF, and JSON data is pinned to LF
  (`*.json text eol=lf`). Every `offset`/`span` in `sources` refers to the
  decoded content streams stored in `content_hex`, not to byte or line
  offsets in the JSON file, so a CRLF checkout or archive cannot change the
  layout or this derivation.
