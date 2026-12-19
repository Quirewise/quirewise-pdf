# Third-party notices for corpus samples and assets

The repository source code is MIT licensed (see `LICENSE`). Bundled font
programs are OFL-1.1; their notices are in `assets/OFL.txt` and
`assets/NOTICE-fonts.txt` and are installed to `share/doc/QuirewisePdf`.

Two real corpus samples are third-party documents included unmodified as
read-only test inputs:

| File | SHA-256 | Source | License / terms |
|---|---|---|---|
| `tests/fixtures/real/pdf/rfc2616.pdf` | `4b992042e3a18f1bb8cebbd0916c66b89b4ab179d75d552a85f48f83a222e631` | https://www.rfc-editor.org/rfc/rfc2616.pdf (RFC 2616, HTTP/1.1, 1999) | IETF Trust Legal Provisions; RFCs may be copied and distributed unmodified (https://www.rfc-editor.org/series/rfc-use/, https://trustee.ietf.org/license-info/) |
| `tests/fixtures/simple-tounicode.pdf` (corpus entry `real-w3c-dummy`) | `3df79d34abbca99308e79cb94461c1893582604d68329a41fd4bec1885e6adb4` | https://www.w3.org/WAI/ER/tests/xhtml/testfiles/resources/pdf/dummy.pdf | W3C test document; W3C Test Suite License / 3-clause BSD terms (https://www.w3.org/copyright/test-suites-licenses/) |

The RFC is redistributed unmodified; the W3C file is redistributed unmodified
with its source URL and attribution retained. Both entries are declared
`redistributable` in `corpus-manifest.json` (`real-pdf-rfc2616` and
`real-w3c-dummy`). The full upstream license texts are not reproduced here;
copyright holders retain all rights not expressly granted. If a takedown or a
stricter distribution policy is required, the entries can be reclassified to
`hash-only` in `corpus-manifest.json` without changing the rest of the
corpus.

## Asset license gap: `assets/sRGB.icc`

`assets/sRGB.icc` (3,144 bytes, SHA-256
`2b3aa1645779a9e634744faf9b01e9102b0c9b88fd6deced7934df86b949af7e`) is
embedded by the PDF/A writer (`src/pdf_write.c`, `src/pdf_write_document.c`).
Its `cprt` tag reads `Copyright (c) 1998 Hewlett-Packard Company`; the
repository records no upstream provenance or license text for it. Its
redistribution status is therefore **unverified** and it is listed as a release
blocker in the G04 evidence: either record a verified license/provenance or
replace it with a self-authored profile before a public binary/package release
that includes it. It is not a font asset (T05 flagged it as outside its scope).
