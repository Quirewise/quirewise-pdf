# Forward shaping in Flow output

When the Font, Shaping and Layout integrations are all enabled, the Flow
writer uses the embedded Latin and Devanagari face for runs requiring
non-WinAnsi glyphs outside the CJK face. The writer measures the visual
glyphs in 1/1000 em before wrapping, then assigns stable CIDs in F10 and
maps them to the same embedded font program as F8 after final subsetting.
The marked-content ActualText carries the logical UTF-16BE source. The
ToUnicode table describes the painted glyphs. Read the logical clusters
through qw_pdf_layout_extract_page.

The shaping library provides basic Latin ligatures within selected runs,
paired-bracket bidi ordering, scalar mirroring, and a pre-base vowel move
for single Indic bases. Font coverage still determines the visible result.
A missing Hebrew or Arabic glyph in the bundled face yields a substitution
warning and a question mark. The original logical span is preserved.
This path does not implement arbitrary OpenType features, script-specific
joining, paragraph-wide bidi, or mixed-font fallback within one shaped run.
WinAnsi, CJK, code and positioned output retain their existing routes.

With the UAX 14 line-break option enabled, a soft hyphen at a discretionary
break is hidden inside the line. A hyphen is drawn at a selected break if
it fits. No language-specific dictionaries are used.
