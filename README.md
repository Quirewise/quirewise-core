# quirewise-core usage

Complete API reference and lifetime rules for `Quirewise::Core` v0.4.

## 1. Build and consume

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
```

In a consumer:

```cmake
find_package(QuirewiseCore CONFIG REQUIRED)
add_executable(tool main.c)
target_link_libraries(tool PRIVATE Quirewise::Core)
```

```c
#include "quirewise/core/core.h"
```

Options: `-DQUIREWISE_BUILD_SHARED=ON` builds a shared library,
`-DQUIREWISE_CORE_SANITIZE=ON` enables ASan/UBSan (non-MSVC).

## Protocol artefacts: IR, provider and corpus schemas

Core owns the public protocol documents and the JSON Schemas used to validate
them. They are installed with the package:

| Installed path | Content |
|---|---|
| `share/QuirewiseCore/schema/ir-v1.schema.json` | Document IR v1 schema |
| `share/QuirewiseCore/schema/provider-descriptor.schema.json` | `qw_registry_describe_json()` output schema |
| `share/QuirewiseCore/schema/corpus-manifest.schema.json` | Corpus manifest schema (authoritative for validation) |
| `share/doc/QuirewiseCore/ir-v1.md` | IR v1 specification |
| `share/doc/QuirewiseCore/provider-contract.md` | Provider contract, including conformance references |
| `share/doc/QuirewiseCore/corpus-policy.md` | Corpus, license and oracle policy |
| `share/doc/QuirewiseCore/adr/` | ADR-0002 and ADR-0003 |

`QwProviderConformance.corpus` is a logical reference
`corpus/<owner-repo>/<name>@<version>` (for example
`corpus/quirewise-pdf/pdf@1.0`) and `report` is
`reports/<owner-repo>/<name>.json`. Corpus files live in the owning feature
repository; `quirewise-cli/tests/conformance/corpus.lock.json` records owner
paths, versions and SHA-256 values. Libraries and providers must not hard-code
sibling repository directories.

Validation is performed by `quirewise-check corpus` (missing schema, missing
validator or missing manifest exits 2; bad hashes, duplicate ids, unknown
licenses and uncovered formats exit 1). See `schema/README.md` for the
migration provenance from the workspace plan documents and the retired
conformance repository.

## Container utilities

`quirewise/core/zip.h` and `quirewise/core/xml.h` expose the generic containers
that format providers build on:

- ZIP: single-disk, non-ZIP64 archives with stored/deflated entries, bounded
  entry/size budgets, CRC-32 verification and arena-owned metadata;
- XML: strict DOM with namespace resolution, UTF-8/UTF-16 input, entities,
  CDATA, comments, DOCTYPE skipping and depth/node budgets;
- ZIP writer: deterministic stored archives (fixed 1980 timestamps, insertion
  order, CRC-32) used by the Office and ebook writers.

Both are format-agnostic: the Office and ebook providers parse their own parts
with them, and the core never depends on a format package.

## 2. The three verbs

```c
QwReadOptions read;
qw_read_options_init(&read);
read.format_hint = "txt";              /* content detection always wins */
QwSource source;
qw_source_file("in.txt", &source, &error);
QwDocument *document = NULL;
QwReport *report = qw_report_create();
int status = qw_read(&source, &read, &document, report);
qw_source_close(&source);
```

```c
QwWriteOptions write;
qw_write_options_init(&write);
QwSink sink;
qw_sink_file("out.txt", 0 /* overwrite */, &sink, &error);
status = qw_write(document, "txt", &write, &sink, report);
qw_sink_close(&sink);
```

`qw_convert` is exactly read + view selection + write:

```c
QwConvertOptions convert;
qw_convert_options_init(&convert);
convert.format_hint = "txt";
status = qw_convert(&source, "txt", &convert, &sink, report);
```

Options are versioned by `struct_size`; `qw_*_options_init` must be called
before filling fields. `report` may be `NULL`.

When the selected writer accepts only Flow but the document has a Fixed view,
`qw_write` and `qw_convert` project the document through the layout engine (and
report `layout/structural`). This is what makes `quirewise convert in.pdf --to
txt` work.

## 3. Reading a document

```c
const QwMetadata *metadata = qw_document_metadata(document);
const QwSourceInfo *source_info = qw_document_source(document);
const char *id = qw_document_id(document);              /* "sha256:<hex>" */

const QwFlowView *flow = qw_document_flow(document);    /* NULL when absent */
const QwFixedView *fixed = qw_document_fixed(document);
const QwPresentationView *presentation = qw_document_presentation(document);
const QwSheetView *sheet = qw_document_sheet(document);

QwBlockIter iterator;
if (qw_flow_blocks(document, &iterator) == QW_STATUS_OK) {
    const QwBlock *block;
    while ((block = qw_flow_block_next(document, &iterator)) != NULL) {
        /* block->kind, block->runs, block->table, block->figure ... */
    }
}
```

`qw_fixed_pages`/`qw_fixed_page_next`, `qw_presentation_slides`/`qw_slide_next`
and `qw_sheet_sheets`/`qw_sheet_next` follow the same pattern.

Warnings, losses and links:

```c
size_t count = 0;
const QwWarning *warnings = qw_document_warnings(document, &count);
const QwLoss *losses = qw_document_losses(document, &count);
const QwLink *links = qw_document_links(document, &count);
const QwProvenance *provenance = qw_document_provenance(document);
```

Serialization:

```c
QwBuffer json;
qw_buffer_init(&json);
qw_document_serialize(document, QW_IR_FORMAT_JSON, &json);
/* ... */
qw_buffer_free(&json);
```

## 4. Writing a provider

A provider is a static `QwProvider` descriptor plus a read function and
optionally a write function. It must not keep global mutable state, must read
through `QwSource`, write through `QwSink`, and report through `QwReport`.

```c
static int my_read(const QwProvider *provider, QwSource *source,
                   const QwReadOptions *options, QwDocumentBuilder *builder,
                   QwReport *report)
{
    QwArena *arena = qw_document_builder_arena(builder);
    QwSection *section = qw_builder_add_flow_section(builder);
    QwBlock *block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    QwRun *run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "hello");
    return QW_STATUS_OK;
}

static const QwProvider provider = {
    "demo", "1",
    (const char *const[]){ "demo" }, 1,
    (const QwExtension[]){ { ".demo", "demo" } }, 1,
    { QW_VIEW_MASK(QW_VIEW_FLOW), QW_TIER_T2, QW_QUALITY_B, 0, my_read },
    { 0 },
    { 0 },
    { 0 },
    { NULL, NULL, 0, NULL },
    NULL, 0
};

int register_demo(void) { return qw_registry_register(&provider, NULL); }
```

Rules enforced by the core and by conformance:

- `Document.id` is computed by the core from the source hash and the canonical
  options hash; providers never set it while reading.
- Warnings and losses written through `report` are copied into the document at
  finish, so the serialized document and the report agree.
- The requested repair level is downgraded to `none` with a warning when the
  provider does not declare it, so providers never see an unsupported level.
- Cancellation is checked by the core's guarded source at every read/seek.

## 5. Layout and reading order

`qw_layout_fixed_to_flow` turns the Fixed view of a document into a Flow view.
It is the core of every Fixed -> Flow conversion (PDF text layer, later XPS) and
produces deterministic output:

```c
QwLayoutOptions layout;
qw_layout_options_init(&layout);       /* tolerances, gutter, max columns */
layout.detect_columns = 1;

QwDocumentBuilder *builder = qw_document_builder_create(&error);
QwLayoutStats stats;
QwReport *report = qw_report_create();
status = qw_layout_fixed_to_flow(fixed_document, builder, &layout,
                                 &stats, report);
QwDocument *flow_document = qw_document_builder_finish(builder, &error);
```

What it does:

- clusters text runs into lines by baseline (font-relative tolerance) and splits
  a band into separate lines when a horizontal gap exceeds a gutter;
- merges consecutive lines in the same column into paragraphs when the vertical
  gap is below `paragraph_gap_factor * line height`;
- detects columns from empty vertical bands wider than `column_gutter`
  (up to `max_columns`) and orders lines column-major, top-to-bottom;
- emits a `page_break` block between pages, keeps font name/size/color on runs,
  sets `bbox` and `confidence` on every block, and records a `flow -> fixed`
  link for each block;
- reports line/block/column counts and confidence in `QwLayoutStats`.

Table reconstruction and heading detection are later G2/G3 refinements; the
engine never fabricates structure it cannot prove.

## 6. Errors and reports

```c
const QwError *error = qw_report_error(report);
if (qw_report_failed(report)) {
    fprintf(stderr, "%s: %s (%s)\n", qw_status_name(error->status),
            error->message, error->code);
}
```

Categories: `INPUT`, `FORMAT`, `UNSUPPORTED`, `RESOURCE`, `IO`, `SECURITY`,
`INTERNAL`. Repair actions are read with `qw_report_repair_action`, losses with
`qw_report_loss_severity`.

## 7. Determinism

The canonical IR JSON has fixed key order, fixed float formatting (up to six
decimals, trailing zeros trimmed) and document-order arrays. It never contains
the generation time, a random value or a UUID. `qw_document_serialize` called
twice on the same document returns identical bytes; `qw_document_parse` followed
by serialization returns the same bytes again.
