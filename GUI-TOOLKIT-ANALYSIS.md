# Mulberry GUI toolkit: analysis and options

*Written 2026-11-19, based on the `freebsd-build` branch of the Mulberry repository.
Section 11 (build system) added 2026-11-27. FOX Toolkit examined 2026-12-13 (section 8).*

## 1. Summary

Mulberry's Unix interface is built on **JX 2.5** (2005), a C++ toolkit drawing
directly with Xlib. Besides looking dated (Motif-style bevels), it has functional
limits: no text outside Latin-1, no HiDPI scaling, X11 only.

Options examined: **JX 4.2** (current upstream), **EFL**, **FLTK 1.4**,
**Qt 6**, plus wxWidgets, GTK4, web-based UIs and, later, the FOX Toolkit.

- **Recommended: Qt 6 (Qt Widgets)**, ported incrementally as a new UI layer next
  to the existing one. It is the only option that solves the look, Unicode,
  HiDPI, Wayland, accessibility and rich text (including inline images) at once,
  and one Qt UI could later replace the dead macOS and untested Windows layers.
- **Credible alternative: FLTK 1.4**, if minimal dependencies and the fastest
  mechanical port matter more than a native look. It is the closest to the
  current code (JX's layout files are XForms files, and FLTK grew out of
  XForms), but rich text with inline images must be built on top (section 7).
- **Not recommended:** JX 4.2 (big port, still looks old), EFL (C API,
  unstable C++ API, weak rich text) and FOX 1.7 (X11 and Windows only, no
  HiDPI or accessibility, plain-text editor only, one maintainer; section 8).
- **HTML mail display:** litehtml rather than Qt WebEngine, with either
  toolkit. Measured: 25–47 MB versus 225–243 MB for the same mails, and 1.3 MB
  of code versus a 209 MB library (section 9).
- **Build system:** move from autoconf and hand-written makefiles to **CMake**
  as part of this migration, with either toolkit. JX and ACE keep their own
  makefiles, called from CMake, until they are retired: their build is never
  ported (section 11).

All effort figures in this document are rough estimates for one experienced
developer, with low confidence. A 1–2 week prototype would turn them into
measurements (section 10).

## 2. Current state (measured)

| Layer | Lines of code | State |
|---|---|---|
| `Sources_Common`: protocols, model, formatting, `*Common` view logic | 267,000 | shared, actively maintained |
| `Linux/Sources`: JX 2.5 user interface | 190,000 | the only living UI (135 commits in 3 years) |
| `MacOS/Sources`: PowerPlant on Carbon | 191,000 | **dead**: Carbon's UI never went 64-bit, cannot be built on any current macOS |
| `Win32/Sources`: MFC | 187,000 | 44 commits in 3 years, untested |
| `Libraries` (CICalendar, vCard, XMLLib) | 30,000 | shared |
| `Plug-ins` | 47,000 | shared |

### Architecture (favourable for a port)

- **Clean separation:** only 16 files in `Sources_Common` include toolkit headers
  (JX, MFC or PowerPlant).
- **Shared logic with thin platform subclasses**, e.g. `CMailboxTableCommon`,
  `CMailboxViewCommon` and `CMailboxWindowCommon` in `Sources_Common`, under
  `CMailboxTable`, `CMailboxView` and `CMailboxWindow` in `Linux/Sources`.
- **The Linux UI sits on its own small framework.** A port reimplements these
  classes and keeps their interfaces, instead of rewriting all 190,000 lines one
  by one:

  | Mulberry class | What it is | Subclasses |
  |---|---|---|
  | `CDialogDirector` | dialog base | 62 |
  | `CTabPanel` | tab-page base | 44 |
  | `CTable`, `CTableDragAndDrop`, `CHierarchyTableDrag` | tables with drag and drop | |
  | `CTextDisplay` | styled text view | |
  | `CToolbar` | toolbars | |
  | `CCommander` | command routing | |
  | `CPrefsPanel` and related | preference panels | |

- **Text model is toolkit-friendly:** the core uses `cdstring` (UTF-8) and
  `cdustring` (UTF-16). The formatting engine (`Sources_Common/Formatting`)
  turns HTML, enriched and plain text into styled runs with clickable elements.

### Size of the UI work

- 208 `.fd` layout files, generating 458 dialog and panel layouts.
- Biggest areas (lines): Calendar 26,000, Preferences 25,000, Message 11,000,
  Letter (composer) 10,000, Address Book 10,000, Server 10,000, Three-pane
  window 8,000, Rules 7,000.
- Most used JX classes: `JXWidget` (6,570 references), `JXStaticText`,
  `JXContainer`, `JXTextCheckbox`, `JXTextButton`, `JXWindow`, `JXMenu`,
  `JXScrollableWidget`, `JXTEBase16`.

### Functional limits of JX 2.5 (not just looks)

- No text outside Latin-1, hence the emoji-to-ASCII workaround described in the README.
- No HiDPI scaling, X11 only, Motif-style 3D bevels.
- Mulberry carries its own JX patches (`JString16`, `JXTEBase16`, clipboard
  fixes) that never existed upstream.
- Uses ACE 5.4.7 (2005); Mulberry itself uses ACE only for threads and mutexes
  (13 files).

### Rich text today

- **Display:** HTML, enriched and plain text are converted to styled runs:
  fonts, sizes, colours, bold/italic/underline, alignment, quoted blocks, links.
- **Images are not displayed:** `CParserHTML::HandleImage` outputs only the `ALT` text.
- **Composer:** styled text, no images.
- An external-editor preference exists (`mUseExternalEditor`).

Inline images are therefore a **new feature** whichever toolkit is chosen.

## 3. Option: JX 4.2 (current upstream)

Upstream JX (github.com/jafl/jx_application_framework) is alive: commits from
August 2026, maintained by its original author, LGPL.

**It brings:**
- UTF-8 support;
- an event model built on fibers (Boost);
- a new layout editor (`.jxl` files) replacing `.fd`;
- a menu editor.

**It doesn't change:**
- **The look:** still Motif-style raised and sunken frames, still 75 dpi font logic.
- **Displays:** no HiDPI, no Wayland.
- **ACE:** still required.
- **FreeBSD:** its `configure` is a bash script that knows only Linux
  distributions and macOS.

**Breaking changes since 2.5:** 55 in libjx and 67 in libjcore, as explicitly
marked in the changelogs. They include:
- "Completely redesigned JString API": 1,368 uses in Mulberry, plus 334 uses
  of the Mulberry-only `JString16`;
- a text-editor rewrite: 927 uses;
- all dialogs now block, which affects the 62 dialog classes;
- `.fd` layouts replaced by `.jxl`.

**Verdict:** the port would touch most of the 190,000 lines (about 3–6
person-months) for Unicode, but the result would still look old-school, run on
X11 only, and depend on a toolkit with essentially one maintainer.

## 4. Option: EFL (Elementary)

- **API:** the stable widget API is C (`elm_genlist`, `elm_entry`, in
  `*_legacy.h` headers). The C++ bindings cover the newer `Efl.Ui` API, where
  125 of the 304 installed C++ widget headers require `EFL_BETA_API_SUPPORT`,
  i.e. unstable API (checked in the installed EFL 1.29).
- **Missing pieces Mulberry needs:**
  - a mature rich-text editor (the `elm_entry` markup editor is basic);
  - sortable, resizable multi-column tables;
  - a dialog designer;
  - thorough documentation.
- **Ecosystem:** a small core team with roughly yearly releases (1.28, then
  1.29 in October 2026, per secondary sources).
- **Platforms:** Linux/BSD first; not a realistic route to Windows/macOS.
- **Look:** Edje-themed, native in Enlightenment but foreign elsewhere.

**Verdict:** the highest risk, and likely more effort than Qt.

## 5. Option: FLTK 1.4

### Facts (checked in the 1.4.5 sources and FreeBSD packages)

- **Releases:** 1.4.5 is current (25 April 2026). 1.4 is in maintenance mode;
  1.5 is in development, planned to be API-compatible with 1.4, CMake-only,
  possibly C++17.
- **Licence:** LGPLv2 with an exception allowing static linking.
- **FreeBSD:** package `fltk-1.4.5`, built with Wayland on and Cairo off.
  The installed copy on the development machine is the older 1.3.10.
- **Display:** X11 and Wayland back ends; HiDPI with a scale factor per screen;
  UTF-8 throughout; Windows and macOS back ends.
- **Widgets:**

  | Widget | What it is |
  |---|---|
  | `Fl_Table` | virtual table: draws only visible cells, good for huge mailboxes |
  | `Fl_Tree` | tree view |
  | `Fl_Flex`, `Fl_Grid` | layout managers (new in 1.4) |
  | `Fl_Native_File_Chooser` | desktop file dialog |
  | `Fl_Printer` | printing |
  | `Fl_Text_Display`/`Fl_Text_Editor` | styled text viewer/editor |
  | `Fl_Help_View` | small HTML viewer |
  | FLUID | dialog designer |

- **Look:** built-in schemes (`base`, `plastic`, `gtk+`, `gleam`, `oxy`) and
  anti-aliased fonts. No native theme, no automatic dark mode (colours set by hand).

### Why FLTK fits Mulberry's current code well

- **Same programming style as JX:** plain C++ widget classes, absolute
  positioning, self-drawn widgets, one event loop. Most classes map one to one:

  | JX | FLTK |
  |---|---|
  | `JXWidget` | `Fl_Widget` |
  | `JXWindow` | `Fl_Window` |
  | `JXTextButton` | `Fl_Button` |
  | `JXTextCheckbox` | `Fl_Check_Button` |
  | `JXTable` | `Fl_Table` |
  | `JXTextMenu` | `Fl_Menu_` |
  | `JXScrollbarSet` | `Fl_Scroll` |
  | `JBroadcaster` messages | callbacks |

- **The layout files are XForms files, and FLTK grew out of XForms.**
  - Mulberry's 208 `.fd` files use XForms classes (`FL_TEXT` 731×, `FL_BOX`
    552×, `FL_CHECKBUTTON` 547×, `FL_BUTTON` 434×, `FL_INPUT` 223×, …).
  - They use box types (`FL_UP_BOX`, `FL_FLAT_BOX`, `FL_NO_BOX`, `FL_DOWN_BOX`)
    and `FL_ALIGN_*` constants that FLTK still defines under the same names.
  - A converter from `.fd` to FLUID's `.fl` format, or straight to C++, would be
    close to one to one.
- **Footprint:** small, fast to build, no code generator, static linking allowed.

### Weaknesses for an email client

1. **Rich text.**
   - `Fl_Text_Display` gives every line the height of the tallest style in use
     (`mMaxsize` is computed over the whole style table), so one heading makes
     the whole text double-spaced.
   - No inline images, no paragraph alignment or indentation, no tables.
   - Styles are a table indexed by one byte per character.
   - `Fl_Help_View` supports only "most HTML 2.0 elements" (37 tags): no CSS,
     no `DIV`, `SPAN` or `BLOCKQUOTE`, one table level only (section 7,
     option G).
   - See section 7 for the ways around this.
2. **Missing glyphs on X11.** Without Pango (as in the FreeBSD package), the X11
   path draws each string with **one** Xft font and no per-character fallback,
   so CJK or emoji the font lacks appear as boxes. Pango (Wayland, or FLTK built
   with `FLTK_USE_PANGO=ON`) fixes this and adds right-to-left/complex-script shaping.
3. **No accessibility at all** (no AT-SPI, UI Automation or NSAccessibility code).
4. **Clipboard and drag and drop:** only plain text and images; no custom data types.
5. **Look:** cleaner and sharper than JX with `gleam`/`oxy`, but still FLTK's own plain look.
6. **Smaller ecosystem:** no table model framework, no spell-check widget, no
   translation framework, no HTML engine.

**Effort:** about 6–12 person-months. Dialogs, menus and tables are the
cheapest of all options; the message view and composer are the most expensive.

## 6. Option: Qt 6, Widgets (recommended)

- **Platform:** Qt 6.11.3 is in FreeBSD packages (`qt6-base`); Qt 6.12 LTS was
  released in September 2026. Qt is KDE's foundation and well tested on FreeBSD.
- **Look and display:** modern native look (Fusion or the desktop's style), dark
  mode, HiDPI, X11 and Wayland, accessibility through AT-SPI.
- **Text:** full Unicode including emoji and right-to-left scripts, so the
  emoji-to-ASCII workaround can be deleted.
- **How Mulberry maps onto Qt:**

  | Mulberry needs | Qt provides |
  |---|---|
  | mailbox lists sorted, filtered and threaded on the server | model/view tables loading rows lazily (`QAbstractItemModel`) |
  | styled-run formatting engine | `QTextDocument`; `QTextBrowser`/`QTextEdit` for viewing and composing, with inline images |
  | full HTML mail display | litehtml with a `QPainter` container (not Qt WebEngine: see section 9) |
  | dialog layouts | Qt Designer `.ui` files with HiDPI-safe layouts |
  | single-instance check (JX "MDI server") | `QLocalServer` |
  | custom drawing in calendar views, printing, drag and drop, clipboard | `QPainter`, `QPrinter`, Qt drag and drop, `QClipboard` |

- **Strategic gain: one UI instead of three.** The same layer later builds on
  macOS and Windows, replacing the dead PowerPlant layer and the untested MFC one.
- **Licence:** LGPLv3, compatible with Mulberry's Apache-2.0 licence when Qt is
  linked dynamically.
- **Costs:**
  - the largest rewrite, although Qt's richer widgets remove most of
    `Linux/Sources/Support` (about 30,000 lines);
  - Qt's code generator (moc), and practically a move to CMake for the new layer.
- **Effort:** about 8–15 person-months to reach full parity.

## 7. Rich text with inline images under FLTK

### Requirements

**Viewer:**
- show images from parts of the same message (`cid:`), from `data:` URIs, and
  from image attachments;
- block remote images by default;
- selection, copy, find, HiDPI.

**Composer:**
- insert images by file, drag or paste;
- send `multipart/related` with `cid:` references;
- undo/redo, input methods (IME), spell-check underline, quoting.

### FLTK 1.4 building blocks

- **Clipboard:** plain text and images only (pasting screenshots works, HTML
  from browsers does not).
- **Input methods:** `Fl::compose`, `Fl::insertion_point_location`,
  `Fl::reset_marked_text`.
- **Images:** PNG, JPEG, GIF (including animated), SVG, BMP and others; no WebP
  (would need `libwebp`).
- **Cairo:** `Fl::cairo_make_current`; the Wayland back end already draws
  everything with Cairo and Pango.
- **No existing FLTK rich-text editor was found.**

### Option A: patch `Fl_Text_Display`/`Fl_Text_Editor` (FLTK fork)

- **Approach:** per-line heights; each image as one special character (U+FFFC)
  whose style says "draw image N"; paragraph alignment.
- **Pro:** reuses FLTK's selection, keyboard, undo and input-method handling.
- **Cons:**
  - the fixed line height is assumed everywhere (`mMaxsize` is used 21 times in
    a 4,481-line file; scrolling counts lines);
  - variable heights mean rewriting the line cache, scrolling and hit-testing;
  - no shaping or font fallback on X11 without Pango;
  - a permanent fork.
- **Effort:** about 2–3 person-months, medium-high risk.

### Option B: custom rich-text widget on Pango + Cairo (best for the composer)

- **Model:** a list of paragraphs, each with styled text runs and inline
  objects. Maps directly onto Mulberry's `CFormatList` (`CFontFormatElement`,
  `CColorFormatElement`, `CAlignmentFormatElement`, `CExcerptFormatElement`, …).
- **Layout:** one Pango layout per paragraph; images reserve space through a
  Pango "shape" attribute (`pango_attr_shape_new_with_data`) and are drawn at
  the position Pango reports; alignment, indent and wrapping from Pango.
- **Editing primitives, all from Pango** (checked in the installed headers):

  | Need | Pango function |
  |---|---|
  | hit-testing (mouse position → text position) | `pango_layout_xy_to_index` |
  | caret position (handles bidirectional text) | `pango_layout_get_cursor_pos` / `get_caret_pos` |
  | arrow-key movement | `pango_layout_move_cursor_visually` |
  | word/character boundaries | `pango_layout_get_log_attrs` |

- **FLTK supplies** events, input-method hooks, clipboard, file drops, Cairo context.
- **Output:** HTML plus a plain-text alternative, as `multipart/related`.
- **Pros:** full Unicode with font fallback, emoji, right-to-left, HiDPI; one
  engine for viewing and composing; proven design (GTK's text widget works this way).
- **Cons:**
  - the editor logic must be written (selection, undo, clipboard, input
    methods, relayout, scrolling, spell-check squiggles), estimated
    8,000–15,000 lines;
  - FLTK must be built with Cairo and Pango;
  - Pango on Windows/macOS is possible but heavy;
  - no accessibility.
- **Effort:** about 3–5 person-months, medium risk.
- **Variant:** HarfBuzz + FreeType + libraqm with own line breaking avoids GLib
  but means more work. Not worth it.

### Option C: litehtml for the viewer (best for displaying HTML mail)

- **What it is:** an HTML/CSS layout engine (BSD-3, about 44,000 lines), very
  active (commits on 18 November 2026), no JavaScript, used in production (e.g.
  Qt Assistant).
- **Integration:**
  - it draws nothing itself; the application provides a drawing interface
    (`create_font`, `draw_text`, `load_image`, `draw_image`, …);
  - upstream ships ready **Cairo** and **Cairo+Pango** implementations;
  - `load_image` is the single point for resolving `cid:`/`data:` images and
    blocking remote ones.
- **Pros:** renders real HTML mail (table-based newsletters, CSS), an upgrade
  over Mulberry's current flattening to styled text; small and secure.
- **Cons:** read-only; selection, copy and find must be added; incomplete CSS
  (fine for email's table layouts); not packaged on FreeBSD (vendor as a submodule).
- **Measured footprint:** 1.3 MB of code; 25 MB for a small mail and 47 MB for a
  large newsletter, including Pango/Cairo (section 9).
- **Effort:** about 1–1.5 person-months, low risk.

### Option D: embed WebKitGTK (like Evolution's composer)

- **Pros:** full HTML/CSS; WYSIWYG editing with images (`contenteditable`);
  spell check, input methods and accessibility inside the web view; packaged on
  FreeBSD (`webkit2-gtk` 2.46).
- **Cons:**
  - two toolkits and two event loops;
  - embedding works only on X11 (Wayland doesn't allow embedding another
    application's window);
  - about 180 MiB of dependencies;
  - large attack surface (JavaScript and remote loading must be locked down);
  - no route to Windows/macOS.
- **Verdict:** possible but architecturally ugly; contradicts choosing FLTK.

### Option E: Skia with its paragraph module (`SkParagraph`)

- Like option B, with Skia: placeholders for inline images, shaping via
  HarfBuzz/ICU; render to an image (`fl_draw_image`) or via OpenGL.
- **Pro:** identical rendering on all platforms.
- **Cons:** heavy build (Skia's tools, ICU); fewer editing helpers than Pango;
  the FreeBSD `skia` package was not confirmed to include the paragraph module.
- **Effort:** about 4–6 person-months.

### Option F: Markdown composer with live preview (cheapest)

- Compose in `Fl_Text_Editor` with Markdown syntax highlighting.
- Dropping or pasting an image inserts `![alt](cid:img1)` and attaches the part.
- A preview pane uses the viewer (C or B).
- On send, `md4c` or `cmark-gfm` (both packaged) produce the HTML part; the
  Markdown source is the plain-text alternative.
- **Pros:** works with FLTK as-is; about 2–4 weeks; robust.
- **Cons:** not WYSIWYG; replying to rich HTML is awkward (lossy conversion or
  an opaque quoted block).

### Option G: extend `Fl_Help_View` (stopgap viewer)

*Analysed 2026-11-21 against the FLTK documentation and the `Fl_Help_View`
source of FLTK 1.4.5 (tag `release-1.4.5`) and of the 1.5 development branch
(commit `a28e392`, 2026-11-21).*

**Summary:**
- `Fl_Help_View` **cannot be extended by subclassing**: its parsing and
  layout are private and non-virtual in 1.4, and hidden behind a private
  implementation class in 1.5. The only route is a **copy (fork) of the widget's
  source** inside Mulberry.
- A fork can reach **conversational HTML mail** (replies, simple formatting,
  inline images) in **about 5–7 weeks**.
- It cannot reasonably reach **real-world HTML mail** (Outlook, newsletters):
  that needs CSS, nested tables and a box model, i.e. rewriting the widget's
  core into a new HTML engine, which is what litehtml (option C) already is.

#### What the widget supports (verified in the source)

The documentation describes it as supporting "most HTML 2.0 elements" plus "a
primitive implementation of tables".

| | Supported |
|---|---|
| Tags (37) | A, B, BODY, BR, CENTER, CODE, DD, DL, DT, EM, FONT, H1–H6, HEAD, HR, I, IMG, KBD, LI, OL, P, PRE, STRONG, TABLE, TD, TH, TITLE, TR, TT, U, UL, VAR |
| Attributes (16) | ALIGN, ALT, BGCOLOR, BORDER, COLOR, COLSPAN, FACE, HEIGHT, HREF, LINK, NAME, SIZE, SRC, START, TEXT, WIDTH |
| CSS | **none**: no `style` attribute, no `<style>` block |
| Entities | 89 Latin-1 names and numeric references; any other named entity is printed literally |
| Images | GIF/JPEG/PNG **from files only**: `src` → local path via the link callback → `Fl_Shared_Image` |
| Tables | one level only; no ROWSPAN, CELLPADDING, CELLSPACING or VALIGN; up to 200 columns |
| Built in | text selection, copy, find, links, named anchors, scrolling |

Other observed behaviour:
- Text inside `<HEAD>` is suppressed and comments are skipped, but the
  **content of unknown elements is drawn as text**: a `<style>` block in the
  body (common in newsletters and forwarded mail) or a `<script>` appears on
  screen as CSS or code.
- UTF-8 text is handled; glyph fallback depends on how FLTK is built (Pango,
  see section 5).
- The 1.5 branch refactors the code (private `Impl` class, standard
  containers) but supports the same tags and attributes.

#### What real HTML mail needs, and what is missing

| Needed for | Feature | In `Fl_Help_View` |
|---|---|---|
| Almost every mail (Gmail wraps everything in `<div dir="ltr">`, Outlook in `<div class=WordSection1>`) | **DIV, SPAN** | ✗: tag ignored; DIV does not even break the line |
| Replies (Gmail, Thunderbird `type=cite`, Apple Mail) | **BLOCKQUOTE**, usually with a `border-left` style | ✗: quoted text not indented |
| Almost every mail | **Inline `style`**: color, background-color, font-family/size/weight/style, text-decoration, text-align, line-height, margin/padding, width, `display:none` (hidden preview text) | ✗ |
| Outlook, newsletters | **`<style>` blocks** with class selectors (`MsoNormal`, …) | ✗, and the CSS text is shown when the block is in the body |
| Every newsletter, many signatures | **Nested tables**, CELLPADDING/CELLSPACING, VALIGN, percentage widths, cell backgrounds | ✗: one table level only (single table state in `format()`) |
| Common text markup | S/STRIKE/DEL, SUB/SUP, SMALL/BIG, TBODY/THEAD, CITE, Q | ✗ |
| Typography | `&rsquo; &ldquo; &mdash; &hellip; &euro; &bull; &zwnj;` | ✗: shown as raw `&rsquo;` |
| Embedded images | `cid:` (message parts), `data:` URIs, blocking remote images | ✗: files only (`cid:`/`data:` could be faked with temporary files via the link callback) |
| Security | ignore `<script>`, forms, `<iframe>` | partly: no JavaScript, but a script's content is shown as text |

#### Why a fork is hard to extend

The widget has **no document tree and no style model**:
- `format()` (838 lines) parses the raw HTML text and lays it out in a single
  pass, with one `if … else if` chain per tag (86 tag tests);
- `draw()` (547 lines) **parses the same HTML text again** (55 tag tests) to
  draw it;
- `format_table()` (417 lines) pre-scans tables for column widths (58 tag
  tests), and stops at an inner `<TABLE>`;
- styling is only a stack of *(font, size, colour)*.

Every new feature must therefore be added consistently in two or three places.
Anything CSS-like (margins, padding, borders and backgrounds per element,
inherited styles) has nowhere to live: it needs an element tree with computed
styles, which is the core of an HTML engine.

#### Effort for a forked widget (`CHTMLView`, copied from `Fl_Help_View`)

| Level | Content | Effort |
|---|---|---|
| **1. Conversational mail** (replies, simple formatting, signatures) | DIV/SPAN/BLOCKQUOTE (indent + quote bar), S/SUB/SUP/SMALL/BIG/TBODY…; suppress `<style>`/`<script>` content; full HTML5 entity table; inline `style` subset mapped to the font stack and block colours (color, background, font, text-decoration, text-align, `display:none`); `cid:`/`data:` images decoded in memory (FLTK 1.4 image classes accept memory buffers); remote-image blocking | **~5–7 weeks** |
| **2. Business / Outlook mail** | nested tables (table state as a stack in all three functions: a major refactor); CELLPADDING/SPACING/VALIGN/percentages; `<style>` blocks with simple selectors (tag, `.class`, `#id`); basic margins, padding, line-height | **+2–3 months** |
| **3. Newsletters** | full box model, borders and backgrounds per element, max-width, inline-block, floats, background images, media queries | rewriting the engine: not sensible |

Other costs:
- The fork no longer receives upstream fixes. Upstream is restructuring this
  very widget for 1.5, so a fork of 1.4 diverges immediately.
- The copied file stays under FLTK's LGPL (with its static-linking exception)
  inside the Apache-licensed project: legal, but a separately licensed file.

**Cheaper intermediate:** keep the stock widget and **pre-process** the mail in
Mulberry: convert inline styles to `FONT/B/I/U`, DIV to P/BR, entities to
numeric references; remove `<style>`/`<script>` and hidden elements; map `cid:`
images to temporary files. That gets about half of level 1 in **~2–3 weeks**, but
cannot fix nested tables or layout.

#### Comparison with litehtml (option C)

| | Fork of `Fl_Help_View` | litehtml |
|---|---|---|
| Replies and simple mail | ✓ after level 1 (~5–7 weeks) | ✓ |
| Outlook / business mail | after level 2 (+2–3 months), still approximate | ✓ (CSS 2.1, nested tables, `<style>`) |
| Newsletters | ✗ | ✓ (section 9: 120-block newsletter) |
| Selection, copy, find | ✓ built in | to be written (~3 weeks) |
| Upstream maintenance | none (own fork) | active upstream |
| Total for good results | ~3–4 months, still limited | ~1.5–2 months, full result |

**Conclusion:** option G only makes sense as a **short-term stopgap**
(pre-processing, or level 1) if an FLTK port must show something quickly. For a
viewer that displays HTML mail correctly, litehtml remains clearly cheaper, and
it works with FLTK too, through its Cairo+Pango container.

### Option H: external editor (complement only)

Already in Mulberry's preferences; fine for plain text or Markdown, no
inline-image experience.

### Comparison of rich-text options

| Option | Role | WYSIWYG editing | Images | Real HTML/CSS display | Unicode, right-to-left, font fallback | New dependencies | Wayland | Effort | Risk |
|---|---|---|---|---|---|---|---|---|---|
| A: patch `Fl_Text_*` | view + edit | ✓ (limited) | ✓ | ✗ | only with Pango | none (FLTK fork) | ✓ | 2–3 person-months | medium-high |
| **B: Pango/Cairo widget** | view + edit | ✓ | ✓ | ~ (Mulberry's parser) | ✓ | Pango, Cairo | ✓ | 3–5 person-months | medium |
| **C: litehtml** | view | ✗ | ✓ | ✓ | ✓ (Pango back end) | litehtml (vendored) | ✓ | 1–1.5 person-months | low |
| D: WebKitGTK | view + edit | ✓ | ✓ | ✓ | ✓ | about 180 MiB, GTK | ✗ (X11 only) | 2–3 person-months, ongoing pain | high |
| E: Skia | view + edit | ✓ | ✓ | ~ | ✓ | Skia, ICU | ✓ | 4–6 person-months | medium-high |
| **F: Markdown + preview** | edit | ✗ | ✓ | (via C/B) | ✓ | `md4c` | ✓ | 2–4 weeks | low |
| G: `Fl_Help_View` | view (stopgap) | ✗ | ~ (files only; `cid:`/`data:` need work) | ✗ (HTML 2.0, no CSS, one table level) | X11 issues | none (fork for level 1+) | ✓ | 2–3 weeks pre-processing; 5–7 weeks level 1 | low (stopgap) / high (beyond) |

### Recommended rich-text path if FLTK is chosen

1. **Build FLTK yourself with Pango and Cairo** (`FLTK_USE_PANGO=ON`,
   `FLTK_GRAPHICS_CAIRO=ON`, `FLTK_OPTION_CAIRO_EXT=ON`), vendored like JX
   today. This fixes the missing-glyph boxes everywhere, gives right-to-left and
   complex-script support, and is the base for B and C.
2. **Viewer:** litehtml (C) with its upstream Cairo+Pango back end.
3. **Composer, in stages:** first F (Markdown plus preview) for inline images
   quickly; then B (Pango/Cairo WYSIWYG) as the long-term editor. Both share the
   Pango/Cairo stack and the image pipeline (`Fl_Shared_Image`, plus `libwebp`,
   scaled for HiDPI).

**Total:** about 4–6 person-months for full WYSIWYG, or about 2 months for
viewer plus Markdown composer. In Qt, the editor and viewer come almost free
(`QTextEdit`/`QTextDocument` handle images; litehtml for HTML display, see
section 9). This rich-text work is the main reason FLTK's total effort ends up
close to Qt's.

## 8. Overall comparison

| | JX 4.2 | EFL 1.29 | FLTK 1.4 | **Qt 6** | FOX 1.7 |
|---|---|---|---|---|---|
| Modern look | ✗ Motif bevels | ~ Enlightenment look | ~ own plain styles, not native | ✓ native or Fusion | ✗ Windows-95 bevels, colours by hand |
| Follows desktop theme / dark mode | ✗ | ~ in Enlightenment only | ✗ manual colours | ✓ | ✗ (a dark colour scheme by hand) |
| Unicode / emoji | ✓ | ✓ | ~ boxes on X11 without Pango | ✓ | ~ UTF-8, but one Xft font per string: boxes |
| Right-to-left / complex scripts | ? | ✓ | ~ only with Pango | ✓ | ✗ no shaping |
| HiDPI | ✗ | ✓ | ✓ | ✓ | ✗ fonts only (one "screenres" setting) |
| Wayland | ✗ (XWayland only) | ✓ | ✓ | ✓ | ✗ X11 only |
| macOS / Windows from the same code | ~ / ✗ | weak | ✓ | ✓ | ~ macOS through XQuartz only / ✓ |
| Accessibility (screen readers) | ✗ | ~ | ✗ none | ✓ | ✗ none |
| Rich-text view and editor, inline images | partial | weak | ✗ must be built (section 7) | ✓ | ✗ `FXText`: colours and flags, one font, no images |
| Large-mailbox tables | ✓ | ✓ | ✓ `Fl_Table` | ✓ model/view | ~ `FXTable` holds an item per cell |
| Drag and drop, clipboard | ✓ | ✓ | ~ text and images only | ✓ any data type | ✓ any registered type |
| Closeness to today's JX code | same family, 122 breaking changes | ✗ C API | ✓ closest (XForms lineage) | medium | ~ self-drawn like JX; MFC-like message maps |
| C++ API | ✓ | C (C++ API is beta) | ✓ | ✓ | ✓ |
| Dependencies / footprint | ACE, Boost | large | minimal, static linking OK | large (moc, CMake) | small, static linking OK |
| FreeBSD package | ✗ | ✓ | ✓ (own build with Pango advised) | ✓ | ✓ `fox16`, `fox17` |
| Maintainers | ~1 person | small team | small, steady team | company + KDE | 1 person |
| Port effort (person-months) | ~3–6, little visible gain | very high | ~6–12 | ~8–15 | ~7–13, rich text and tables to build |

### Other toolkits considered and rejected

| Toolkit | Why rejected |
|---|---|
| wxWidgets 3.2/3.3 | MFC-like API with MFC porting guides, but that means starting from the untested Windows layer and losing the Linux fixes; weaker rich text; uses GTK3 on Unix. |
| GTK4/gtkmm | GNOME-centric, weak on Windows/macOS, frequent API churn. |
| Electron/Tauri (web-based UI) | Not appropriate for this codebase. |

### FOX Toolkit 1.7 (examined 2026-12-13)

**Facts** (checked in the 1.7.91 sources and the FreeBSD package list):

- **Releases:** 1.6.59 is the stable branch (November 2024, maintenance only);
  1.7 is the "development" branch, 1.7.91 released on 16 July 2026. 1.7 has
  been the development branch for many years, and its ABI changes with every
  release (FreshPorts: a rebuild is needed even for patch releases).
- **Licence:** LGPLv3 or later, with an addendum allowing static linking of an
  unmodified FOX.
- **FreeBSD:** packages `fox16-1.6.59` and `fox17-1.7.91`.
- **Platforms:** X11 and Windows. macOS only through XQuartz (X11). No Wayland
  back end at all (not even mentioned in the sources).
- **Size:** about 220,000 lines (388 source files), one developer (Jeroen van
  der Zijp).

**Positive points for Mulberry:**

1. **Same family as JX:** a C++ class library, self-drawn widgets, one event
   loop, Xlib underneath. Like FLTK, much of today's code maps one to one.
2. **Fixed positions are possible** (`LAYOUT_FIX_X`, `LAYOUT_FIX_Y` in its
   layout managers), so the 458 layouts generated from the `.fd` files could
   be converted mechanically, then moved to the layout managers (`FXPacker`,
   `FXMatrix`, `FXSpring`, frames) one dialog at a time.
3. **Message maps like MFC** (`FXDECLARE`, `FXMAPFUNC`, a target and a
   selector per message): close to Mulberry's Windows layer and its
   `CCommander` routing, closer than FLTK's callbacks.
4. **A rich widget set for a desktop client:** tables (`FXTable`), trees and
   folding lists, icon lists, tab books, splitters, dock bars and floating
   toolbars, a calendar widget (`FXCalendar`), spinners, an undo list,
   print dialog.
5. **Drag and drop and clipboard with any registered type**
   (`registerDragType`), as Mulberry needs for messages, addresses and
   attachments (FLTK: text and images only).
6. **Non-GUI facilities** that could replace ACE: threads, mutexes, conditions,
   semaphores, a thread pool and workers, an event dispatcher; also JSON and
   XML readers, PNG, JPEG, GIF and WebP images.
7. **Small footprint, no code generator,** static linking allowed, packaged
   for FreeBSD.

**Negative points:**

1. **No Wayland, and macOS only through X11.** It would keep Mulberry on
   XWayland, as JX does, and would not give the macOS port that Qt or FLTK
   give.
2. **No HiDPI.** Only font sizes follow a resolution setting (the registry
   entry `screenres`, default 100); widgets, borders and icons are in pixels,
   with no scale factor per screen.
3. **Text: the same gap as FLTK without Pango.** Strings are UTF-8, but each
   string is drawn with **one** Xft font (`XftDrawStringUtf8`), with no
   per-character fallback: emoji and scripts the font lacks appear as boxes.
   No bidirectional layout or shaping (there is a bidi property table, but no
   layout using it), no HarfBuzz or Pango.
4. **Rich text: weaker than FLTK.** `FXText` is a plain-text editor with a
   highlight style table (`FXHiliteStyle`: colours and a few style flags); one
   font for the whole text, no sizes, no inline images, no paragraph
   formatting, no HTML widget. The message view and composer would have to be
   written from scratch (section 7's options B or C, on top of FOX's drawing).
5. **Tables hold an object per cell** (`FXTableItem`): an 8,000-message
   mailbox means hundreds of thousands of objects, or a custom virtual table
   widget (FLTK's `Fl_Table` and Qt's model/view draw only visible rows).
6. **No accessibility** (no AT-SPI, no UI Automation).
7. **Look:** Windows 95 bevels by default; colours can be changed by hand (a
   dark scheme was added to its control panel in 1.7.91), no native or
   desktop theme.
8. **One maintainer and a perpetual development branch:** 1.6 receives only
   fixes, 1.7 breaks its ABI with every release; small community,
   documentation mostly from the reference pages and examples, no dialog
   designer.

**Effort:** about 7–13 person-months: dialogs, menus and lists cost about as
much as with FLTK, but the virtual table, the message view and the composer
must be built, and no HiDPI, Wayland or accessibility is gained for it.

**Conclusion:** not recommended. FOX would be a cleaner JX (a richer widget
set, threads, custom drag types, MFC-like message routing), but it misses
what the migration is for: Wayland, HiDPI, full Unicode, accessibility, and
rich text. FLTK 1.4 gets the first three for a similar effort, and Qt 6 all
of them (section 6).

### Polishing JX 2.5 instead

Flat frames, a new palette and a new icon set are possible in days, but that is
effort spent on code that will be replaced, and it doesn't fix Unicode or
HiDPI. At most, adjust default fonts.

## 9. HTML message viewer: litehtml vs Qt WebEngine (measured)

Both toolkits need an engine to display HTML mail. The two realistic choices
are **litehtml** (section 7, option C; usable with FLTK or Qt) and **Qt
WebEngine** (Chromium, Qt only). Both were measured on 2026-11-20 on the
development machine (FreeBSD 15.1, amd64).

### Method

- **Test mails:**
  - a typical small HTML mail: 1.7 KB, paragraphs, a list, a quoted reply;
  - a large newsletter: 83 KB, nested tables, a `<style>` block, inline
    styles, rounded badges, 120 product blocks; laid out at 800×16,000 px.
- **litehtml:** upstream master of 2026-11-20 (commit `efb0ec8`), built with
  GCC 14 (`MinSizeRel`), statically linked with its upstream Cairo+Pango
  container. Parse, lay out, and paint the visible 800×1000 viewport into a
  Cairo image surface. The rendering was checked visually: CSS classes,
  borders, rounded corners, colours, table layout and font shaping were correct.
- **Qt WebEngine:** 6.11.2 from FreeBSD packages, a minimal `QWebEngineView`
  (800×1000) calling `setHtml()`, measured 1.5 s after `loadFinished`, with
  `QT_QPA_PLATFORM=offscreen` and GPU disabled
  (`QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu`).
- **Memory:** from `procstat -v` for the program and all its child processes:
  private (anonymous) resident pages per process, plus file-backed pages
  (shared libraries) counted once per file. Plain RSS sums would count
  WebEngine's 209 MB library twice (it is mapped in both of its processes); they
  gave 532–542 MB.

### Results

| | **litehtml** (Cairo/Pango) | **Qt WebEngine** (`QWebEngineView`) |
|---|---|---|
| Code added to the application | **1.3 MB**, statically linked (Pango/Cairo come with any desktop) | `libQt6WebEngineCore.so` alone **209 MB**; package 293 MiB |
| Dependencies | litehtml (vendored) + Pango, Cairo, fontconfig | full dependency closure: 215 packages, 4.5 GB installed (Qt base and QML, ffmpeg, mesa, NSS, pipewire, …) |
| Processes | 1, inside the application | 2: application + Chromium renderer (+1 GPU process when GPU is enabled) |
| Memory, small mail | **25 MB** (7 MB private) | **225 MB** (44 MB private) |
| Memory, large newsletter | **47 MB** (30 MB private) | **243 MB** (63 MB private) |
| Time to display, small / large | 37 ms / 124 ms | 415 ms / 658 ms |

For reference: a plain Qt Widgets window (a `QLabel`) measured the same way
uses 34 MB, and Pango/Cairo/fontconfig drawing one paragraph uses 22 MB (peak
RSS). Today's Mulberry (JX) uses about 100 MB in normal use.

If another WebEngine application already runs on the desktop, its shared
libraries are paid once system-wide, and WebEngine's additional cost drops to
roughly its private 44–63 MB: still about 6× litehtml's.

### Capabilities

| | litehtml | Qt WebEngine |
|---|---|---|
| HTML/CSS | HTML + CSS 2.1, much of CSS 3 (flexbox, gradients, partial grid): enough for email, which is mostly table layouts with inline styles | complete modern web platform |
| JavaScript | none, ideal for mail | present, must be disabled for mail |
| Remote content / privacy | the application decides every image load (one `load_image` callback) | needs request interception (`QWebEngineUrlRequestInterceptor`) |
| Security updates | small code base, but less fuzz-tested | Chromium: frequent security fixes, so Qt WebEngine updates are mandatory |
| Selection, find, accessibility | to be written (selection/find about 1 person-month; no accessibility) | built in |
| Platforms | wherever Cairo/Pango or a Qt painter is available | Qt platforms where Chromium builds; on FreeBSD it depends on the ports' patches |

### Conclusion

- **Use litehtml for displaying HTML mail**, with FLTK or Qt alike. It keeps
  Mulberry in its current memory class; a WebEngine viewer would roughly
  triple the footprint and bring Chromium's security-update cadence, for
  features (JavaScript, web applications) a mail viewer must switch off anyway.
- **In a Qt port,** litehtml draws through a small `QPainter`-based container
  instead of Cairo/Pango (community Qt containers exist); the footprint stays
  similar, with Qt's text stack replacing Pango.
- **The only strong reason for WebEngine** would be a WYSIWYG composer using
  HTML's editable mode (section 7, option D). Under Qt that is not needed:
  `QTextEdit` covers composing.

## 10. Proposed plan (Qt)

0. **Preparation, independent of any toolkit (weeks):**
   - a CMake build next to autoconf (section 11, steps B1 and B2): the
     libraries, plug-ins and the JX application, with JX and ACE built by their
     own makefiles;
   - replace ACE in `Sources_Common` (13 files, threads and mutexes only) with
     `std::thread`/`std::mutex`;
   - separate "operating system" from "UI toolkit" in the 1,929 platform `#if`
     conditions (today `__linux_os` means both "Unix" and "JX");
   - split the 16 shared files that include toolkit headers.
1. **Qt skeleton** in a new `Qt/` directory next to `Linux/` (JX stays buildable),
   built by CMake only:
   - reimplement the Mulberry base classes (`CDialogDirector`, `CTable`,
     `CTextDisplay`, `CToolbar`, `CCommander`) on Qt;
   - build a read-only three-pane window (accounts, mailbox list, message view)
     on the existing `*Common` logic, to prove the architecture early; HTML
     messages are displayed with litehtml (section 9).
2. **Composer** (`QTextEdit`, with inline images), drag and drop, menus and
   toolbars mapped onto `QAction`.
3. **Dialogs:** a converter from `.fd` to Qt Designer `.ui` for the 208 layout
   files (fixed positions first, layouts gradually); then Preferences, Rules,
   Search, Address book, Calendar (custom-drawn with `QPainter`).
4. **Retire JX, ACE and `Linux/`,** with their makefiles and the remaining
   autoconf files (section 11, step B4). Later, macOS and Windows builds from
   `Qt/` with CMake, and removal of `MacOS/` and `Win32/`.

**First step:** a 1–2 week trial covering the ACE removal, a Qt skeleton
showing the mailbox list from a real IMAP account, and a prototype `.fd` →
`.ui` converter, to turn the estimates above into measurements.

If FLTK is chosen instead, the same steps 0 and 1 apply, with a `.fd` → `.fl`
converter in step 3 and the rich-text path of section 7.

## 11. Build system: CMake, introduced with the migration

Decided 2026-11-27: the build moves to CMake as part of the toolkit
migration, so that the build of JX and ACE never has to be ported.

### Current build (measured)

- **autoconf:** `configure.in` (660 lines, 18 options: HTML viewer, shared
  libraries, application identity, OpenSSL, Kerberos, LDAP, aspell, libxml2,
  folders) generates about 30 GNU makefiles.
- **Hand-written makefiles:** `Linux/Makefile.in` (1,004 lines) lists about
  900 object files by hand and tracks header dependencies with its own `.dd`
  rules.

| Part | Size | Built with today |
|---|---|---|
| Application (`Linux/` + `Sources_Common/`) | ~850 source files | `Linux/Makefile.in` |
| Plug-ins (about 20 shared modules) | ~100 files | one makefile each |
| CICalendar, vCard, XMLLib, OAuth2, HTMLView | ~120 files | small makefiles |
| **JX** (libjcore, libjx) and **ACE 5.4.7** | ~500 and ~400 files | their own 2005-era systems (`makemake`, ACE's platform makefiles), plus symbolic-link steps in `Libraries/Makefile.in` |
| pixman, cairo, harfbuzz (HTML viewer) | submodules | **Meson**, driven from make |
| litehtml (HTML viewer) | submodule | **CMake**, driven from make |
| `Win32/`, `MacOS/` | ~950 files | their own projects, not part of this build |

### Effort of a move to CMake

- **Mechanical:**
  - the five small libraries, the plug-ins and the application (a script can
    convert the makefile lists);
  - the configure checks (OpenSSL, curl, libsodium, X11, fontconfig,
    freetype, aspell, Kerberos, LDAP) → `find_package` and `pkg-config`;
  - the 18 options → CMake options;
  - the test scripts of OAuth2 and HTMLView → CTest;
  - the generated `xpms.res`;
  - the install rules.
- **Medium:**
  - the HTML viewer's libraries, still built as external projects;
  - packaging: `debian/rules`, `Build/mulberry.spec` and a future FreeBSD
    port (all support CMake);
  - the FreeBSD details already handled (`libdata/pkgconfig`, the compiler's
    language-standard flag).
- **Hard, and avoided: JX and ACE.** A native port means about 900 files of
  old code with their own configuration machinery, and both disappear with
  the new toolkit. Until then CMake runs their existing makefiles, as make does
  today for the HTML viewer's libraries.
- **Rough effort:** 1–2 weeks with JX and ACE called through their makefiles;
  another 1–2 weeks would have been needed to port them, which this plan
  avoids. Main risks: small differences in compile and link flags, and the
  packaging.
- **Gains:** builds outside the source tree, Ninja parallel builds, reliable
  header dependencies, `compile_commands.json` for editors (clangd, VS Code),
  CTest, and later the same build for Windows and macOS.

### CMake or Meson

| | CMake | Meson |
|---|---|---|
| Qt 6 | Qt's recommended build system; automatic `moc`, `uic`, `rcc` | supported through its Qt module, with less documentation and tooling |
| FLTK 1.4 / 1.5 | FLTK builds with CMake, 1.5 will be CMake-only; a bundled FLTK is one `add_subdirectory()`; `fltk_wrap_ui()` for FLUID files | no Meson build in FLTK: its CMake package, or bundled through Meson's CMake-subproject support; FLUID files need a hand-written rule |
| Bundled libraries | litehtml is CMake; cairo and pixman are Meson-only, built as external projects | pixman, cairo and harfbuzz fit directly as subprojects; litehtml through the CMake-subproject support |
| JX and ACE makefiles, until retired | easy (external project) | possible, but stiffer |
| Language, speed | clumsier, known everywhere | cleaner and faster; needs Python and Ninja (already needed for the HTML viewer) |
| Editors, CI, packaging | best supported | good, less common |
| Windows, macOS later | Visual Studio and Xcode generators | Ninja; Visual Studio generator |

**Conclusion:** CMake with either toolkit; clearly with Qt 6, and also with
FLTK, which is itself CMake-native. Meson's only real advantage here is the
three Meson-built HTML libraries; it would only be worth it if JX stayed for
good, which section 8 advises against.

### Steps (alongside section 10)

- **B1 (with plan step 0):** a top-level `CMakeLists.txt` building the five
  small libraries and the plug-ins, with their tests in CTest. autoconf stays
  the reference build.
- **B2 (with plan step 0):** the JX application (`Linux/`) with CMake. JX and
  ACE, and the HTML viewer's libraries, are built by their own systems as
  external projects. The two builds run in parallel until they give the same
  results: the same programs and plug-ins, the same tests passing, the same
  installed files.
- **B3 (with plan step 1):** the new toolkit layer (`Qt/`, or `FLTK/`) is built
  by CMake only: Qt through `find_package(Qt6)`; FLTK 1.4 as a submodule through
  `add_subdirectory()` (system packages vary: FreeBSD has 1.4.5, the
  development machine has 1.3.10 installed).
- **B4 (with plan step 4):** with JX retired, remove the JX and ACE external
  projects, the makefiles and `configure.in`; packaging builds with CMake
  only. The build of JX and ACE is never ported.

## 12. Sources

- [JX Application Framework (GitHub)](https://github.com/jafl/jx_application_framework), [libjx on SourceForge (licence)](https://sourceforge.net/projects/libjx/)
- [Qt 6.12 LTS released (Phoronix)](https://www.phoronix.com/news/Qt-6.12-LTS-Released), [FreshPorts devel/qt6](https://www.freshports.org/devel/qt6/)
- [Enlightenment 0.28 / EFL 1.29 (OMG! Ubuntu)](https://www.omgubuntu.co.uk/2026/11/enlightenment-0-28-features), [EFL news](https://enlightenment.org/news)
- [FLTK roadmap](https://www.fltk.org/roadmap.php), [FLTK 1.4.5 release announcement](https://groups.google.com/g/fltkcoredev/c/_oY4fKlTYxw), [RFC: FLTK 1.4 maintenance mode and 1.5 development](https://groups.google.com/g/fltkcoredev/c/7oADtBkmLGw), [FLTK 1.4 text editor documentation](https://www.fltk.org/doc-1.4/editor.html)
- [FLTK 1.4 `Fl_Help_View` documentation](https://www.fltk.org/doc-1.4/classFl__Help__View.html), [FLTK 1.5 `Fl_Help_View` documentation](https://www.fltk.org/doc-1.5/classFl__Help__View.html)
- [litehtml (GitHub)](https://github.com/litehtml), [litehtml attribution in Qt 6 docs](https://doc.qt.io/qt-6/qtassistant-attribution-litehtml.html)
- [FOX Toolkit news](http://www.fox-toolkit.org/news.html), [Fox toolkit (Wikipedia)](https://en.wikipedia.org/wiki/Fox_toolkit), [FreshPorts x11-toolkits/fox17](https://www.freshports.org/x11-toolkits/fox17/), [FOX releases (freshcode.club)](https://freshcode.club/projects/fox-toolkit); verified locally: FOX 1.7.91 sources (`fox-1.7.91.tar.gz` from fox-toolkit.org) and the FreeBSD packages `fox16-1.6.59`, `fox17-1.7.91` (2026-12-13)
- [wxWidgets 3.3.0 released](https://www.wxwidgets.org/news/2025/06/wxwidgets-3.3.0-released/), [wxWidgets MFC porting guide](https://www.wxwidgets.org/news/2023/10/mfc-porting-guide)
- Verified locally: Mulberry sources, JX 4.2 upstream, FLTK 1.4.5 sources (tag
  `release-1.4.5`), litehtml upstream, installed EFL 1.29 and Pango headers,
  FreeBSD package listings.
- Measured locally (section 9): litehtml upstream commit `efb0ec8` with its
  Cairo+Pango container, Qt WebEngine 6.11.2 from FreeBSD packages.
- Verified locally (section 7, option G): `Fl_Help_View` source of FLTK 1.4.5
  (tag `release-1.4.5`) and of the 1.5 development branch (commit `a28e392`).
- Build system (section 11): [Qt 6: Build with CMake](https://doc.qt.io/qt-6/cmake-manual.html),
  [Meson Qt 6 module](https://mesonbuild.com/Qt6-module.html),
  [Meson CMake module](https://mesonbuild.com/CMake-module.html),
  [CMake FindFLTK (`fltk_wrap_ui`)](https://cmake.org/cmake/help/latest/module/FindFLTK.html);
  measured locally: `configure.in`, the makefiles and the source counts of the
  repository (2026-11-27).

## 10. Notes for the migration

- **Layouts in pixels with font sizes in points** (noted 2026-12-11). JX
  dialogs place every widget at fixed pixel positions and sizes, but fonts
  are sized in points, so their pixel size grows with the screen's
  resolution (`Xft.dpi`; 102 on the developer's screen). Text then no
  longer fits its box and is cut off. Seen: the "Mulberry Status" window's
  label "Network:" shown as "Networ" (10-point bold in a 55-pixel box,
  `CStatusWindow.cpp`), left as it is until the migration; the OAuth2 sign-in
  dialog's code (20 points in 30 pixels), fixed on 2026-12-11 by sizing the
  box from the font's measured line height. In the new toolkit: layouts
  computed from the text (no fixed geometry), and every window checked at
  96 dpi and at a higher resolution.
- **Sanitize text input fields in all forms** (noted 2026-12-04). JX's input
  fields are multi-line editors: Return, or a paste with line ends, puts line
  breaks into values that must be one line. Found with an account's server
  name stored as `"\nhost\nhost"` (the field looked empty, the DNS lookup
  failed). Until the migration only the server name (`CINETAccount::SetServerIP`,
  also when read from the preferences file) and the OAuth2 e-mail address
  (`CAuthenticatorOAuth2::SetUID`) are cleaned. In the new toolkit, single-line
  fields are single-line widgets, and every value read from a form goes
  through the GUI-free `textinput::SingleLine()`
  (`Sources_Common/Utilities/CTextInput.h`), or a sibling function for
  multi-line values.
- **Credentials over unencrypted connections** (noted 2026-12-05, extended
  the same day): a preference for every credential sent to a server,
  passwords (plain text, LOGIN, PLAIN...) and OAuth2 tokens, choosing where
  one may go over a connection without TLS. Three settings:
  - **local and listed**: the loopback (127.0.0.0/8, IPv6 ::1) and the
    ranges listed by hand;
  - **private, local and listed** (the default): also the private networks
    of RFC 1918 (10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16) and the IPv6
    unique local addresses of RFC 4193 (fc00::/7, decided 2026-12-05);
  - **all**: no restriction when connecting.

  The ranges listed by hand (address/prefix, IPv4 and IPv6) are for known
  servers of a private network that have public addresses. With the first
  two settings, a credential for any other
  address is refused when connecting, with a message saying why and where to
  change it. With every setting, the account management window shows an
  alert at OK when an account is set up without TLS for a server outside the
  local and private addresses and the listed ranges (with "all": the only
  warning, the connection is then made). Today: OAuth2 tokens are
  refused without TLS everywhere but to 127.x.x.x (IMAP, POP3, ManageSieve
  since 2026-12-05; SMTP since task 4.4 of OAUTH2-PLAN.md, also for
  passwords); other passwords are still sent without TLS when the account
  says so.
- **Deleting messages** (noted 2026-12-06, to be reviewed with the
  preferences): in the mailbox list, Delete marks the selected messages
  deleted (they go at expunge), **Shift-Delete** moves them to the account's
  Trash at once (the mailbox the server marks `\Trash`; IMAP MOVE, else copy,
  mark deleted and expunge only them), **Ctrl-Shift-Delete** deletes them for
  good at once, without the Trash and without confirmation (marked deleted and
  expunged, only them). Fixed keys today (`CMailboxTable::HandleChar`,
  `DoMoveToTrash`, `DoDeleteNow`); with the new preferences: which action each
  key does, a default "move to Trash on delete" as other clients have, a
  confirmation for permanent deletion, the Trash chosen by hand when the
  server marks none, and the same keys in the message window.
- **A persistent envelope cache for online IMAP mailboxes** (noted
  2026-12-07): sorting a large mailbox by anything but the message number
  needs every message's envelope; without server `SORT` (Gmail has none),
  Mulberry downloads them into memory only (`CMbox::ValidSort`,
  `CacheAllMessages`), asking first above the "Sort Warning" preference
  (default 100), so every start asks or downloads again (an 8,008-message
  Gmail INBOX). To do with the mailbox code refactoring: keep the envelopes,
  flags and body structures of each mailbox on disk, keyed by UIDVALIDITY and
  UID, and update them incrementally with `CONDSTORE`/`QRESYNC` (Gmail has
  CONDSTORE) instead of downloading them again; "Allow Disconnected
  Operations" keeps a copy for working offline only, not used as a cache
  while connected. Workarounds today: a higher "Sort Warning", or sorting by
  message number.
- **Alerts and modal dialogs are not real dialogs for the window manager**
  (noted 2026-12-17). Seen on 2026-12-15 under pekwm with picom, in a
  session where mouse clicks were sometimes lost: Mulberry looked frozen at
  startup, and a plain `kill` did not end it, only `kill -9`. It was waiting
  in the "Protocol logging is turned on…" alert (`CMulberryApp.cpp`,
  `Alerts::General::LoggingInsecure`). That alert comes before any main
  window, and its button could not be clicked. What the inspection showed:
  - **The X side:** the alert window ("Warning", class
    `"Do_not_display_in_taskbar" "Miscellaneous"`) was mapped and accepted
    input. It had no `WM_TRANSIENT_FOR`, `_NET_WM_WINDOW_TYPE_NORMAL`, and no
    `_NET_WM_STATE_MODAL`. The window manager therefore treated it as an
    ordinary window and left keyboard focus on another program, so Enter or
    Esc could not answer it either.
  - **Mulberry's side:** the modal loop (`CDialogDirector::DoModal` →
    `JXApplication::HandleOneEventForWindow`) only takes events for the
    dialog's own window. It kept polling X every 50 ms and nothing arrived.
    No main window existed yet to fall back on.

  In the new toolkit:
  - every alert and modal dialog is transient for its parent window, and an
    alert without a parent (at startup) gets the dialog window type;
  - each is marked modal (`_NET_WM_WINDOW_TYPE_DIALOG`, `_NET_WM_STATE_MODAL`);
  - each takes keyboard focus when shown, with a default button for Enter and
    Cancel on Esc;
  - a termination signal ends Mulberry cleanly, even while a modal loop runs.

  Qt does the first three when a dialog has a parent. Startup alerts should
  have none of these issues once the main window exists before them, or once
  they move into a first-run or startup window.
