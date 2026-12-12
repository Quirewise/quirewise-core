#ifndef QUIREWISE_CORE_IR_H
#define QUIREWISE_CORE_IR_H

/*
 * Document IR v1 (V0.4_PLAN.md §5).
 *
 * One envelope owns up to four views:
 *   Flow         - sections, blocks, inline runs (reflowable documents);
 *   Fixed        - pages, coordinates, layers (PDF-like documents);
 *   Presentation - slides and shapes;
 *   Sheet        - worksheets and cells.
 *
 * A read produces views; a write consumes a view; a conversion is a
 * view-compatible projection. The IR is immutable after qw_document_builder_finish
 * and is owned by a single arena.
 *
 * Conventions used everywhere in this schema:
 *   - strings are UTF-8 and arena owned;
 *   - optional numbers are paired with has_* flags;
 *   - optional strings use NULL;
 *   - colors are 0xAARRGGBB, 0 means unspecified;
 *   - geometry is in points with the origin at the top-left of the page, y down;
 *   - no field ever contains the generation time, a random value or a UUID.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_IR_SCHEMA_VERSION "1.0"
#define QW_IR_JSON_FORMAT "json"

typedef enum QwViewKind {
    QW_VIEW_FLOW = 0,
    QW_VIEW_FIXED = 1,
    QW_VIEW_PRESENTATION = 2,
    QW_VIEW_SHEET = 3
} QwViewKind;

#define QW_VIEW_MASK(kind) (((uint32_t)1) << (uint32_t)(kind))
#define QW_VIEW_MASK_ALL (QW_VIEW_MASK(QW_VIEW_FLOW) | QW_VIEW_MASK(QW_VIEW_FIXED) | \
                          QW_VIEW_MASK(QW_VIEW_PRESENTATION) | QW_VIEW_MASK(QW_VIEW_SHEET))

typedef enum QwTier { QW_TIER_T1 = 1, QW_TIER_T2 = 2, QW_TIER_T3 = 3 } QwTier;
typedef enum QwQuality { QW_QUALITY_A = 0, QW_QUALITY_B = 1, QW_QUALITY_C = 2 } QwQuality;

typedef struct QwBBox {
    double x0;
    double y0;
    double x1;
    double y1;
} QwBBox;

/* ---------------------------------------------------------------- text ---- */

typedef enum QwTextStyleFlag {
    QW_STYLE_BOLD = 1u << 0,
    QW_STYLE_ITALIC = 1u << 1,
    QW_STYLE_UNDERLINE = 1u << 2,
    QW_STYLE_STRIKETHROUGH = 1u << 3,
    QW_STYLE_SUPERSCRIPT = 1u << 4,
    QW_STYLE_SUBSCRIPT = 1u << 5,
    QW_STYLE_SMALL_CAPS = 1u << 6,
    QW_STYLE_CODE = 1u << 7
} QwTextStyleFlag;

typedef struct QwTextStyle {
    const char *font_family;   /* NULL when unknown */
    const char *font_name;     /* resolved face name, NULL when unknown */
    const char *language;      /* BCP-47 tag, NULL when unknown */
    double font_size;          /* points, 0 = unspecified */
    uint32_t color;            /* 0xAARRGGBB, 0 = unspecified */
    uint32_t highlight_color;  /* 0 = unspecified */
    uint32_t flags;            /* QwTextStyleFlag bits */
} QwTextStyle;

typedef struct QwRun {
    const char *text;      /* UTF-8, never NULL after a successful build */
    QwTextStyle style;
    const char *href;      /* link target, NULL when the run is not a link */
    QwBBox bbox;           /* valid when has_bbox */
    int has_bbox;
    double confidence;     /* 0..1, valid when has_confidence */
    int has_confidence;
} QwRun;

/* --------------------------------------------------------------- image ---- */

typedef struct QwImage {
    const char *media_type;   /* e.g. "image/png", may be NULL when unknown */
    const char *name;         /* resource name inside the container, may be NULL */
    const char *href;         /* external reference, may be NULL */
    const uint8_t *data;      /* embedded bytes (arena owned), NULL when not embedded */
    size_t size;
    uint32_t pixel_width;
    uint32_t pixel_height;
    const char *alt;          /* alternative text, may be NULL */
} QwImage;

/* --------------------------------------------------------------- table ---- */

typedef struct QwCell {
    size_t row;
    size_t column;
    size_t row_span;     /* >= 1 */
    size_t column_span;  /* >= 1 */
    int is_header;
    const char *text;
    QwRun *runs;
    size_t run_count;
    QwBBox bbox;         /* valid when has_bbox */
    int has_bbox;
} QwCell;

typedef struct QwTable {
    size_t row_count;
    size_t column_count;
    int has_header;
    QwCell *cells;       /* canonical order: row major, then column */
    size_t cell_count;
    QwBBox bbox;         /* valid when has_bbox */
    int has_bbox;
    double confidence;   /* valid when has_confidence */
    int has_confidence;
} QwTable;

/* ---------------------------------------------------------------- flow ---- */

typedef enum QwBlockKind {
    QW_BLOCK_PARAGRAPH = 0,
    QW_BLOCK_HEADING = 1,
    QW_BLOCK_LIST = 2,
    QW_BLOCK_TABLE = 3,
    QW_BLOCK_FIGURE = 4,
    QW_BLOCK_CAPTION = 5,
    QW_BLOCK_QUOTE = 6,
    QW_BLOCK_CODE = 7,
    QW_BLOCK_FOOTNOTE = 8,
    QW_BLOCK_HR = 9,
    QW_BLOCK_PAGE_BREAK = 10
} QwBlockKind;

typedef enum QwListKind { QW_LIST_UNORDERED = 0, QW_LIST_ORDERED = 1 } QwListKind;

typedef struct QwListInfo {
    QwListKind kind;
    int level;              /* 1 = top level */
    const char *marker;     /* e.g. "-", "1.", may be NULL */
    size_t ordinal;         /* 1-based index for ordered lists */
} QwListInfo;

typedef struct QwFigure {
    QwImage image;
    const char *caption;
} QwFigure;

typedef struct QwBlock {
    const char *id;         /* canonical "flow:block:<n>" written by the builder */
    QwBlockKind kind;
    QwRun *runs;
    size_t run_count;
    QwListInfo list;        /* QW_BLOCK_LIST */
    int heading_level;      /* QW_BLOCK_HEADING, 1..6 */
    QwTable table;          /* QW_BLOCK_TABLE */
    QwFigure figure;        /* QW_BLOCK_FIGURE */
    const char *language;   /* QW_BLOCK_CODE */
    QwBBox bbox;            /* valid when has_bbox */
    int has_bbox;
    double confidence;      /* valid when has_confidence */
    int has_confidence;
} QwBlock;

typedef struct QwSection {
    const char *id;         /* canonical "flow:section:<n>" */
    QwBlock *blocks;
    size_t block_count;
} QwSection;

typedef struct QwFlowView {
    QwSection *sections;
    size_t section_count;
} QwFlowView;

/* --------------------------------------------------------------- fixed ---- */

typedef struct QwMatrix {
    double a, b, c, d, e, f;
} QwMatrix;

typedef enum QwFixedBlockKind {
    QW_FIXED_TEXT = 0,
    QW_FIXED_IMAGE = 1,
    QW_FIXED_PATH = 2,
    QW_FIXED_TABLE = 3
} QwFixedBlockKind;

typedef struct QwFixedTextRun {
    const char *text;
    QwBBox bbox;
    const char *font_name;   /* NULL when unknown */
    double font_size;        /* 0 = unspecified */
    uint32_t color;          /* 0 = unspecified */
    QwMatrix transform;      /* valid when has_transform */
    int has_transform;
} QwFixedTextRun;

typedef struct QwFixedBlock {
    const char *id;              /* canonical "fixed:page:<p>:block:<n>" */
    QwFixedBlockKind kind;
    int layer;
    QwBBox bbox;
    QwFixedTextRun *text_runs;   /* QW_FIXED_TEXT */
    size_t text_run_count;
    QwImage image;               /* QW_FIXED_IMAGE */
    QwTable table;               /* QW_FIXED_TABLE */
    int has_table;
    const char *path_data;       /* QW_FIXED_PATH: SVG path commands */
    uint32_t stroke_color;
    uint32_t fill_color;
    double line_width;
    double confidence;           /* valid when has_confidence */
    int has_confidence;
} QwFixedBlock;

typedef struct QwFixedPage {
    size_t index;                /* 0-based page order */
    double width;                /* points */
    double height;               /* points */
    int rotation;                /* normalized to 0 on read */
    QwFixedBlock *blocks;
    size_t block_count;
    size_t *reading_order;       /* indices into blocks, valid when count > 0 */
    size_t reading_order_count;
    double reading_order_confidence; /* valid when has_reading_order_confidence */
    int has_reading_order_confidence;
} QwFixedPage;

typedef struct QwFixedView {
    QwFixedPage *pages;
    size_t page_count;
} QwFixedView;

/* -------------------------------------------------------- presentation ---- */

typedef enum QwShapeKind {
    QW_SHAPE_TEXT = 0,
    QW_SHAPE_IMAGE = 1,
    QW_SHAPE_TABLE = 2,
    QW_SHAPE_CHART = 3,
    QW_SHAPE_PATH = 4
} QwShapeKind;

typedef struct QwShape {
    const char *id;          /* canonical "slide:<n>:shape:<n>" */
    QwShapeKind kind;
    const char *name;
    QwBBox bbox;             /* valid when has_bbox */
    int has_bbox;
    int z_order;
    QwRun *runs;             /* QW_SHAPE_TEXT */
    size_t run_count;
    QwImage image;           /* QW_SHAPE_IMAGE */
    QwTable table;           /* QW_SHAPE_TABLE */
    int has_table;
    const char *chart_kind;  /* QW_SHAPE_CHART, e.g. "bar" */
    const char *chart_title;
    const char *path_data;   /* QW_SHAPE_PATH */
    uint32_t fill_color;
    uint32_t stroke_color;
} QwShape;

typedef struct QwSlide {
    size_t index;
    double width;
    double height;
    QwShape *shapes;
    size_t shape_count;
    const char *notes;
} QwSlide;

typedef struct QwPresentationView {
    QwSlide *slides;
    size_t slide_count;
} QwPresentationView;

/* --------------------------------------------------------------- sheet ---- */

typedef enum QwSheetValueKind {
    QW_SHEET_VALUE_EMPTY = 0,
    QW_SHEET_VALUE_TEXT = 1,
    QW_SHEET_VALUE_NUMBER = 2,
    QW_SHEET_VALUE_BOOLEAN = 3,
    QW_SHEET_VALUE_ERROR = 4,
    QW_SHEET_VALUE_DATE = 5
} QwSheetValueKind;

typedef enum QwCellAlignment {
    QW_ALIGN_DEFAULT = 0,
    QW_ALIGN_LEFT = 1,
    QW_ALIGN_CENTER = 2,
    QW_ALIGN_RIGHT = 3
} QwCellAlignment;

typedef struct QwCellStyle {
    const char *number_format;
    int bold;
    int italic;
    uint32_t font_color;
    uint32_t fill_color;
    int alignment;   /* QwCellAlignment */
} QwCellStyle;

typedef struct QwSheetCell {
    size_t row;
    size_t column;
    QwSheetValueKind kind;
    const char *text;     /* display value for TEXT/DATE/ERROR, cached text otherwise */
    double number;        /* QW_SHEET_VALUE_NUMBER */
    int boolean;          /* QW_SHEET_VALUE_BOOLEAN */
    const char *formula;  /* NULL when the cell has no formula */
    QwCellStyle style;
    size_t row_span;      /* >= 1 */
    size_t column_span;   /* >= 1 */
} QwSheetCell;

typedef struct QwCellRange {
    size_t first_row;
    size_t last_row;
    size_t first_column;
    size_t last_column;
} QwCellRange;

typedef struct QwWorksheet {
    const char *name;
    size_t row_count;
    size_t column_count;
    QwSheetCell *cells;
    size_t cell_count;
    QwCellRange *merges;
    size_t merge_count;
} QwWorksheet;

typedef struct QwSheetView {
    QwWorksheet *worksheets;
    size_t worksheet_count;
} QwSheetView;

/* ----------------------------------------------------- links and proofs --- */

typedef enum QwLinkKind {
    QW_LINK_FLOW_TO_FIXED = 0,
    QW_LINK_FLOW_TABLE_TO_SHEET = 1,
    QW_LINK_SLIDE_TO_FIXED = 2
} QwLinkKind;

typedef struct QwLink {
    QwLinkKind kind;
    const char *flow_block_id;   /* source flow/target id, may be NULL */
    size_t fixed_page;           /* valid when has_fixed_page */
    int has_fixed_page;
    QwBBox bbox;                 /* valid when has_bbox */
    int has_bbox;
    size_t slide_index;          /* valid when has_slide_index */
    int has_slide_index;
    const char *sheet_name;      /* may be NULL */
    QwCellRange range;
} QwLink;

typedef struct QwByteRange {
    uint64_t offset;
    uint64_t size;
} QwByteRange;

typedef struct QwProvenance {
    const char *reader_id;
    const char *reader_version;
    const char *options_hash;    /* "sha256:<hex>" */
    double confidence;           /* valid when has_confidence */
    int has_confidence;
    QwByteRange *ranges;
    size_t range_count;
} QwProvenance;

typedef enum QwLossFeature {
    QW_FEATURE_TEXT = 1u << 0,
    QW_FEATURE_LAYOUT = 1u << 1,
    QW_FEATURE_STYLE = 1u << 2,
    QW_FEATURE_TABLE = 1u << 3,
    QW_FEATURE_IMAGE = 1u << 4,
    QW_FEATURE_LINK = 1u << 5,
    QW_FEATURE_FOOTNOTE = 1u << 6,
    QW_FEATURE_FORMULA = 1u << 7,
    QW_FEATURE_METADATA = 1u << 8
} QwLossFeature;

#define QW_FEATURE_ALL ((uint32_t)((QW_FEATURE_TEXT | QW_FEATURE_LAYOUT | QW_FEATURE_STYLE | \
                                    QW_FEATURE_TABLE | QW_FEATURE_IMAGE | QW_FEATURE_LINK | \
                                    QW_FEATURE_FOOTNOTE | QW_FEATURE_FORMULA | \
                                    QW_FEATURE_METADATA)))

typedef enum QwLossSeverity {
    QW_LOSS_NONE = 0,
    QW_LOSS_COSMETIC = 1,
    QW_LOSS_STRUCTURAL = 2,
    QW_LOSS_CONTENT = 3
} QwLossSeverity;

typedef struct QwLoss {
    QwLossFeature feature;
    QwLossSeverity severity;
    const char *detail;
} QwLoss;

typedef struct QwWarning {
    const char *code;
    const char *message;
    const char *location;
} QwWarning;

/* ------------------------------------------------------------- envelope --- */

typedef struct QwSourceInfo {
    const char *format;   /* canonical lowercase format id, e.g. "txt" */
    uint64_t size;
    const char *path;     /* optional; never used for detection */
    const char *sha256;   /* "sha256:<hex>" of the source bytes */
} QwSourceInfo;

typedef struct QwMetadata {
    const char *title;
    const char *author;
    const char *subject;
    const char *keywords;
    const char *language;
    const char *creator;
    const char *producer;
    const char *created;   /* ISO-8601 string found in the source; never generated */
    const char *modified;
    size_t page_count;     /* valid when has_page_count */
    int has_page_count;
} QwMetadata;

/* QwDocument is an opaque handle declared in base.h. */

/* View access. Returns NULL when the view is absent. */
QW_API const QwFlowView *qw_document_flow(const QwDocument *document);
QW_API const QwFixedView *qw_document_fixed(const QwDocument *document);
QW_API const QwPresentationView *qw_document_presentation(const QwDocument *document);
QW_API const QwSheetView *qw_document_sheet(const QwDocument *document);

QW_API const QwSourceInfo *qw_document_source(const QwDocument *document);
/* Original bytes when the reader preserved them for a lossless write-through.
 * Returns 0 and leaves the outputs untouched when absent. */
QW_API int qw_document_raw_source(const QwDocument *document,
                                  const uint8_t **data, size_t *size);
QW_API const QwMetadata *qw_document_metadata(const QwDocument *document);
QW_API const QwProvenance *qw_document_provenance(const QwDocument *document);
QW_API const QwLink *qw_document_links(const QwDocument *document, size_t *count);
QW_API const QwWarning *qw_document_warnings(const QwDocument *document, size_t *count);
QW_API const QwLoss *qw_document_losses(const QwDocument *document, size_t *count);
QW_API const char *qw_document_id(const QwDocument *document);
QW_API const char *qw_document_schema_version(const QwDocument *document);
/* Bitmask of present views; QW_VIEW_MASK(QwViewKind). */
QW_API uint32_t qw_document_view_mask(const QwDocument *document);
/* The view a writer should prefer when the target declares no preference. */
QW_API QwViewKind qw_document_native_view(const QwDocument *document);
QW_API size_t qw_document_view_count(const QwDocument *document);
QW_API QwViewKind qw_document_view_kind(const QwDocument *document, size_t index);
/* Metrics captured while the document was read; zeroed for parsed IR. */
QW_API void qw_document_metrics(const QwDocument *document, QwMetrics *metrics);
/* Bytes held by the document arena. */
QW_API size_t qw_document_bytes(const QwDocument *document);
QW_API void qw_document_free(QwDocument *document);

/* Iterators (V0.4_PLAN.md §5.8). Each returns QW_OK and fills the iterator. */
typedef struct QwBlockIter {
    size_t section;
    size_t block;
} QwBlockIter;

typedef struct QwPageIter {
    size_t page;
} QwPageIter;

typedef struct QwSlideIter {
    size_t slide;
} QwSlideIter;

typedef struct QwSheetIter {
    size_t sheet;
} QwSheetIter;

QW_API QwStatus qw_flow_blocks(const QwDocument *document, QwBlockIter *iter);
QW_API const QwBlock *qw_flow_block_next(const QwDocument *document, QwBlockIter *iter);
QW_API QwStatus qw_fixed_pages(const QwDocument *document, QwPageIter *iter);
QW_API const QwFixedPage *qw_fixed_page_next(const QwDocument *document, QwPageIter *iter);
QW_API QwStatus qw_presentation_slides(const QwDocument *document, QwSlideIter *iter);
QW_API const QwSlide *qw_slide_next(const QwDocument *document, QwSlideIter *iter);
QW_API QwStatus qw_sheet_sheets(const QwDocument *document, QwSheetIter *iter);
QW_API const QwWorksheet *qw_sheet_next(const QwDocument *document, QwSheetIter *iter);

/* -------------------------------------------------------------- builder --- */

/*
 * Providers build a Document through the builder, then finish it. The builder
 * owns an arena; finish transfers it to the document. Pointers returned by the
 * add_* functions stay valid until the next add on the same parent container.
 */
typedef struct QwDocumentBuilder QwDocumentBuilder;

QW_API QwDocumentBuilder *qw_document_builder_create(QwError *error);
/* Discards a partially built document. */
QW_API void qw_document_builder_destroy(QwDocumentBuilder *builder);
/* Arena owned by the builder; providers use it for every string they store. */
QW_API QwArena *qw_document_builder_arena(QwDocumentBuilder *builder);

QW_API QwMetadata *qw_document_builder_metadata(QwDocumentBuilder *builder);
/* Copies the original source bytes into the document arena. Providers that can
 * write their own format losslessly use this for a byte-exact passthrough. */
QW_API QwStatus qw_document_builder_set_raw_source(QwDocumentBuilder *builder,
                                              const void *data, size_t size);
QW_API QwStatus qw_document_builder_set_source(QwDocumentBuilder *builder,
                                          const char *format, uint64_t size,
                                          const char *path);
/* reader_id/version and options hash are copied. */
QW_API QwStatus qw_document_builder_set_provenance(QwDocumentBuilder *builder,
                                              const char *reader_id,
                                              const char *reader_version,
                                              const char *options_hash,
                                              double confidence,
                                              int has_confidence);
/* Declaration of the byte ranges the provider consumed. */
QW_API QwStatus qw_document_builder_add_provenance_range(QwDocumentBuilder *builder,
                                                    uint64_t offset, uint64_t size);
/*
 * Reader confidence in the produced document (0..1). The core writes the
 * reader id/version/options hash; a provider refines only the confidence.
 */
QW_API QwStatus qw_document_builder_set_provenance_confidence(
    QwDocumentBuilder *builder, double confidence, int has_confidence);
/* Fingerprint inputs; the builder hashes source_hash || 0x00 || options_hash. */
QW_API void qw_document_builder_set_fingerprint(QwDocumentBuilder *builder,
                                                const char *source_sha256,
                                                const char *options_hash);
/* Explicit id; overrides the computed fingerprint. */
QW_API QwStatus qw_document_builder_set_id(QwDocumentBuilder *builder, const char *id);
QW_API QwStatus qw_document_builder_add_warning(QwDocumentBuilder *builder,
                                           const char *code, const char *message,
                                           const char *location);
QW_API QwStatus qw_document_builder_add_loss(QwDocumentBuilder *builder,
                                        QwLossFeature feature,
                                        QwLossSeverity severity,
                                        const char *detail);
QW_API QwStatus qw_document_builder_add_link(QwDocumentBuilder *builder,
                                        const QwLink *link);

/* Views. Enabling a view twice is a no-op. */
QW_API QwStatus qw_document_builder_enable_view(QwDocumentBuilder *builder,
                                           QwViewKind kind);
QW_API QwSection *qw_builder_add_flow_section(QwDocumentBuilder *builder);
QW_API QwBlock *qw_flow_section_add_block(QwSection *section, QwBlockKind kind);
QW_API QwRun *qw_block_add_run(QwBlock *block);

QW_API QwFixedPage *qw_builder_add_fixed_page(QwDocumentBuilder *builder,
                                              double width, double height,
                                              int rotation);
/* Reserves space for `count` blocks in one pass, so the block vector is
 * allocated once instead of through repeated doublings. */
QW_API QwStatus qw_fixed_page_reserve_blocks(QwFixedPage *page, size_t count);

QW_API QwFixedBlock *qw_fixed_page_add_block(QwFixedPage *page,
                                             QwFixedBlockKind kind);
QW_API QwFixedTextRun *qw_fixed_block_add_text_run(QwFixedBlock *block);

QW_API QwSlide *qw_builder_add_slide(QwDocumentBuilder *builder, double width,
                                     double height);
QW_API QwShape *qw_slide_add_shape(QwSlide *slide, QwShapeKind kind);
QW_API QwRun *qw_shape_add_run(QwShape *shape);

QW_API QwWorksheet *qw_builder_add_worksheet(QwDocumentBuilder *builder,
                                             const char *name);
QW_API QwSheetCell *qw_worksheet_add_cell(QwWorksheet *worksheet, size_t row,
                                          size_t column);
QW_API QwStatus qw_worksheet_add_merge(QwWorksheet *worksheet, QwCellRange range);

/* Table payload for a block/shape/fixed block. Replaces any previous table. */
QW_API QwStatus qw_block_init_table(QwBlock *block, size_t rows, size_t columns,
                               int has_header);
QW_API QwCell *qw_table_cell(QwBlock *block, size_t row, size_t column);

/* Figure payload. Copies the image bytes into the document arena. */
QW_API QwStatus qw_block_set_figure(QwBlock *block, const QwImage *image,
                               const char *caption);

/* Sets the reading order of a page from an array of block indices. */
QW_API QwStatus qw_fixed_page_set_reading_order(QwFixedPage *page,
                                           const size_t *order, size_t count,
                                           double confidence,
                                           int has_confidence);

/* Seals the document; the builder must not be used afterwards. */
QW_API QwDocument *qw_document_builder_finish(QwDocumentBuilder *builder,
                                              QwError *error);

/* Internal helper used by the core serializer to rebuild an immutable view. */
QW_API QwArena *qw_document_arena(const QwDocument *document);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_IR_H */
