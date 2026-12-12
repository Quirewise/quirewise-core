#include <stdio.h>
#include <string.h>

#include "quirewise/core/api.h"
#include "quirewise/core/layout.h"
#include "quirewise/core/registry.h"
#include "internal.h"

/* --------------------------------------------------------------- init ---- */

void qw_read_options_init(QwReadOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->repair_level = QW_REPAIR_NONE;
    qw_limits_init(&options->limits);
}

void qw_write_options_init(QwWriteOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->view = -1;
    qw_limits_init(&options->limits);
}

void qw_convert_options_init(QwConvertOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->view = -1;
    options->repair_level = QW_REPAIR_NONE;
    qw_limits_init(&options->limits);
}

static int qw_check_struct_size(size_t struct_size, size_t expected) {
    return struct_size == 0 || struct_size >= expected;
}

/* -------------------------------------------------------- option hash ---- */

static void qw_hash_options_text(const char *text, char out[65]) {
    qw_sha256_hex(text, strlen(text), out);
}

static void qw_read_options_hash(const QwReadOptions *options, char out[65]) {
    char text[512];
    QwLimits limits = options->limits;
    qw_limits_apply_defaults(&limits);
    snprintf(text, sizeof(text),
             "read|pw=%d|hint=%s|range=%d:%llu:%llu|repair=%d|views=%u|"
             "bytes=%llu|pages=%llu|blocks=%llu|depth=%llu|inflate=%llu|mem=%llu",
             options->password != NULL,
             options->format_hint != NULL ? options->format_hint : "",
             options->has_page_range, (unsigned long long)options->page_first,
             (unsigned long long)options->page_last, options->repair_level,
             (unsigned)options->view_hints,
             (unsigned long long)limits.max_bytes,
             (unsigned long long)limits.max_pages,
             (unsigned long long)limits.max_blocks,
             (unsigned long long)limits.max_depth,
             (unsigned long long)limits.max_inflate_ratio,
             (unsigned long long)limits.max_memory);
    qw_hash_options_text(text, out);
}

/* ------------------------------------------------------------- metrics --- */

static QwMetrics *qw_report_metrics_mut(QwReport *report, QwMetrics *local) {
    if (report != NULL) {
        return qw_report_metrics(report);
    }
    return local;
}

static void qw_count_document(const QwDocument *document, QwMetrics *metrics) {
    size_t i;
    size_t j;

    if (document == NULL || metrics == NULL) {
        return;
    }
    if (document->view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) {
        metrics->pages += document->fixed.page_count;
        for (i = 0; i < document->fixed.page_count; i++) {
            const QwFixedPage *page = &document->fixed.pages[i];
            metrics->blocks += page->block_count;
            for (j = 0; j < page->block_count; j++) {
                metrics->runs += page->blocks[j].text_run_count;
            }
        }
    }
    if (document->view_mask & QW_VIEW_MASK(QW_VIEW_PRESENTATION)) {
        if (metrics->pages == 0) {
            metrics->pages = document->presentation.slide_count;
        }
        for (i = 0; i < document->presentation.slide_count; i++) {
            const QwSlide *slide = &document->presentation.slides[i];
            metrics->blocks += slide->shape_count;
            for (j = 0; j < slide->shape_count; j++) {
                metrics->runs += slide->shapes[j].run_count;
            }
        }
    }
    if (document->view_mask & QW_VIEW_MASK(QW_VIEW_FLOW)) {
        for (i = 0; i < document->flow.section_count; i++) {
            const QwSection *section = &document->flow.sections[i];
            metrics->blocks += section->block_count;
            for (j = 0; j < section->block_count; j++) {
                metrics->runs += section->blocks[j].run_count;
            }
        }
    }
    if (document->view_mask & QW_VIEW_MASK(QW_VIEW_SHEET)) {
        for (i = 0; i < document->sheet.worksheet_count; i++) {
            metrics->blocks += document->sheet.worksheets[i].cell_count;
        }
    }
}

/* ------------------------------------------------------------ features --- */

static void qw_scan_runs(const QwRun *runs, size_t count, uint32_t *features) {
    size_t i;
    for (i = 0; i < count; i++) {
        const QwRun *run = &runs[i];
        if (run->href != NULL && run->href[0] != '\0') {
            *features |= QW_FEATURE_LINK;
        }
        if (run->style.font_family != NULL || run->style.font_name != NULL ||
            run->style.font_size > 0 || run->style.color != 0 ||
            run->style.flags != 0) {
            *features |= QW_FEATURE_STYLE;
        }
    }
}

static void qw_scan_table(const QwTable *table, uint32_t *features) {
    size_t i;
    if (table == NULL || table->cell_count == 0) {
        return;
    }
    *features |= QW_FEATURE_TABLE | QW_FEATURE_TEXT;
    for (i = 0; i < table->cell_count; i++) {
        qw_scan_runs(table->cells[i].runs, table->cells[i].run_count, features);
    }
}

static uint32_t qw_document_features(const QwDocument *document) {
    uint32_t features = 0;
    size_t i;
    size_t j;

    if (document == NULL) {
        return 0;
    }
    for (i = 0; i < document->flow.section_count; i++) {
        const QwSection *section = &document->flow.sections[i];
        for (j = 0; j < section->block_count; j++) {
            const QwBlock *block = &section->blocks[j];
            features |= QW_FEATURE_TEXT;
            if (block->kind == QW_BLOCK_FOOTNOTE) {
                features |= QW_FEATURE_FOOTNOTE;
            }
            if (block->kind == QW_BLOCK_TABLE) {
                qw_scan_table(&block->table, &features);
            }
            if (block->kind == QW_BLOCK_FIGURE) {
                features |= QW_FEATURE_IMAGE;
            }
            qw_scan_runs(block->runs, block->run_count, &features);
        }
    }
    for (i = 0; i < document->fixed.page_count; i++) {
        const QwFixedPage *page = &document->fixed.pages[i];
        features |= QW_FEATURE_LAYOUT;
        for (j = 0; j < page->block_count; j++) {
            const QwFixedBlock *block = &page->blocks[j];
            if (block->kind == QW_FIXED_TEXT) {
                features |= QW_FEATURE_TEXT;
            } else if (block->kind == QW_FIXED_IMAGE) {
                features |= QW_FEATURE_IMAGE;
            } else if (block->kind == QW_FIXED_TABLE) {
                qw_scan_table(&block->table, &features);
            }
        }
    }
    for (i = 0; i < document->presentation.slide_count; i++) {
        const QwSlide *slide = &document->presentation.slides[i];
        features |= QW_FEATURE_LAYOUT;
        for (j = 0; j < slide->shape_count; j++) {
            const QwShape *shape = &slide->shapes[j];
            if (shape->kind == QW_SHAPE_TEXT) {
                features |= QW_FEATURE_TEXT;
            } else if (shape->kind == QW_SHAPE_IMAGE) {
                features |= QW_FEATURE_IMAGE;
            } else if (shape->kind == QW_SHAPE_TABLE) {
                qw_scan_table(&shape->table, &features);
            }
            qw_scan_runs(shape->runs, shape->run_count, &features);
        }
    }
    for (i = 0; i < document->sheet.worksheet_count; i++) {
        const QwWorksheet *worksheet = &document->sheet.worksheets[i];
        features |= QW_FEATURE_LAYOUT;
        for (j = 0; j < worksheet->cell_count; j++) {
            const QwSheetCell *cell = &worksheet->cells[j];
            if (cell->formula != NULL && cell->formula[0] != '\0') {
                features |= QW_FEATURE_FORMULA;
            }
            if (cell->kind != QW_SHEET_VALUE_EMPTY) {
                features |= QW_FEATURE_TEXT;
            }
        }
    }
    if (document->metadata.title != NULL || document->metadata.author != NULL ||
        document->metadata.subject != NULL ||
        document->metadata.keywords != NULL ||
        document->metadata.language != NULL ||
        document->metadata.creator != NULL ||
        document->metadata.producer != NULL ||
        document->metadata.created != NULL ||
        document->metadata.modified != NULL) {
        features |= QW_FEATURE_METADATA;
    }
    return features;
}

static QwLossSeverity qw_feature_loss_severity(QwLossFeature feature) {
    switch (feature) {
    case QW_FEATURE_TEXT:
    case QW_FEATURE_IMAGE:
    case QW_FEATURE_TABLE:
    case QW_FEATURE_LINK:
    case QW_FEATURE_FOOTNOTE:
    case QW_FEATURE_FORMULA:
        return QW_LOSS_CONTENT;
    case QW_FEATURE_LAYOUT:
        return QW_LOSS_STRUCTURAL;
    case QW_FEATURE_STYLE:
    case QW_FEATURE_METADATA:
    default:
        return QW_LOSS_COSMETIC;
    }
}

static const char *qw_feature_loss_detail(QwLossFeature feature) {
    switch (feature) {
    case QW_FEATURE_TEXT:
        return "text content is not preserved by the target writer";
    case QW_FEATURE_LAYOUT:
        return "layout, pagination or positioning is not preserved";
    case QW_FEATURE_STYLE:
        return "character or paragraph styling is approximated or dropped";
    case QW_FEATURE_TABLE:
        return "table structure is not preserved by the target writer";
    case QW_FEATURE_IMAGE:
        return "images are not preserved by the target writer";
    case QW_FEATURE_LINK:
        return "hyperlinks are not preserved by the target writer";
    case QW_FEATURE_FOOTNOTE:
        return "footnotes are not preserved by the target writer";
    case QW_FEATURE_FORMULA:
        return "formulas are not preserved by the target writer";
    case QW_FEATURE_METADATA:
        return "document metadata is not preserved by the target writer";
    default:
        return "feature is not preserved";
    }
}

/* --------------------------------------------------------- view choice --- */

static int qw_lowest_view(uint32_t mask, QwViewKind *out) {
    int kind;
    for (kind = 0; kind <= QW_VIEW_SHEET; kind++) {
        if (mask & QW_VIEW_MASK((QwViewKind)kind)) {
            *out = (QwViewKind)kind;
            return QW_STATUS_OK;
        }
    }
    return QW_STATUS_ERR_UNSUPPORTED;
}

static int qw_select_view(const QwDocument *document,
                          const QwProvider *provider, int requested,
                          QwViewKind *out, QwError *error) {
    uint32_t available;
    uint32_t preferred;
    QwViewKind native;

    if (document == NULL || provider == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    available = document->view_mask & provider->write.accepts;
    if (requested >= 0) {
        if (requested > QW_VIEW_SHEET) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "write/view",
                         "unknown view kind requested");
            return QW_STATUS_ERR_INVALID_ARGUMENT;
        }
        if ((provider->write.accepts & QW_VIEW_MASK((QwViewKind)requested)) == 0) {
            qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "write/view_not_accepted",
                         "the target writer does not accept the requested view");
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        if ((document->view_mask & QW_VIEW_MASK((QwViewKind)requested)) == 0) {
            qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "write/view_absent",
                         "the document does not carry the requested view");
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        *out = (QwViewKind)requested;
        return QW_STATUS_OK;
    }
    if (available == 0) {
        qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "convert/incompatible_views",
                     "no view produced by the reader is accepted by the writer");
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    /* A reader that preserved its original bytes can write them back losslessly;
     * prefer the native Fixed view so the writer can take that fast path. */
    if ((available & QW_VIEW_MASK(QW_VIEW_FIXED)) != 0) {
        const uint8_t *raw = NULL;
        size_t raw_size = 0u;
        if (qw_document_raw_source(document, &raw, &raw_size)) {
            *out = QW_VIEW_FIXED;
            return QW_STATUS_OK;
        }
    }
    /* A Fixed-only document without preserved bytes must be reflowed when the
     * writer also accepts Flow; report that so qw_write can project it. */
    if (available == QW_VIEW_MASK(QW_VIEW_FIXED) &&
        (provider->write.accepts & QW_VIEW_MASK(QW_VIEW_FLOW)) != 0) {
        qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED,
                     "write/view_projection_required",
                     "the Fixed view must be projected to Flow for this writer");
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    preferred = provider->write.native_views & available;
    if (preferred != 0) {
        return qw_lowest_view(preferred, out);
    }
    native = qw_document_native_view(document);
    if (available & QW_VIEW_MASK(native)) {
        *out = native;
        return QW_STATUS_OK;
    }
    return qw_lowest_view(available, out);
}

/* ------------------------------------------------------- loss accounting -- */

static int qw_declare_conversion_losses(const QwDocument *document,
                                        const QwProvider *provider,
                                        QwViewKind view, QwReport *report) {
    uint32_t present = qw_document_features(document);
    uint32_t missing = present & ~provider->write.preserves;
    QwViewKind native = qw_document_native_view(document);
    uint32_t features[9];
    size_t count = 0;
    size_t i;

    if (view != native) {
        switch (native) {
        case QW_VIEW_FIXED:
            qw_report_add_loss(report, QW_FEATURE_LAYOUT, QW_LOSS_STRUCTURAL,
                               "fixed layout is reflowed into a flow document");
            break;
        case QW_VIEW_PRESENTATION:
            qw_report_add_loss(report, QW_FEATURE_LAYOUT, QW_LOSS_STRUCTURAL,
                               "slide geometry is not represented in the target view");
            break;
        case QW_VIEW_SHEET:
            qw_report_add_loss(report, QW_FEATURE_LAYOUT, QW_LOSS_STRUCTURAL,
                               "worksheet geometry is not represented in the target view");
            break;
        default:
            break;
        }
        missing &= ~(uint32_t)QW_FEATURE_LAYOUT;
    }

    if (missing & QW_FEATURE_TEXT) {
        features[count++] = QW_FEATURE_TEXT;
    }
    if (missing & QW_FEATURE_TABLE) {
        features[count++] = QW_FEATURE_TABLE;
    }
    if (missing & QW_FEATURE_IMAGE) {
        features[count++] = QW_FEATURE_IMAGE;
    }
    if (missing & QW_FEATURE_LINK) {
        features[count++] = QW_FEATURE_LINK;
    }
    if (missing & QW_FEATURE_FOOTNOTE) {
        features[count++] = QW_FEATURE_FOOTNOTE;
    }
    if (missing & QW_FEATURE_FORMULA) {
        features[count++] = QW_FEATURE_FORMULA;
    }
    if (missing & QW_FEATURE_STYLE) {
        features[count++] = QW_FEATURE_STYLE;
    }
    if (missing & QW_FEATURE_METADATA) {
        features[count++] = QW_FEATURE_METADATA;
    }

    for (i = 0; i < count; i++) {
        QwLossSeverity severity = qw_feature_loss_severity((QwLossFeature)features[i]);
        if (qw_report_loss_severity(report, (QwLossFeature)features[i]) !=
            QW_LOSS_NONE) {
            continue;
        }
        qw_report_add_loss(report, (QwLossFeature)features[i], severity,
                           qw_feature_loss_detail((QwLossFeature)features[i]));
    }
    return QW_STATUS_OK;
}

/* ----------------------------------------------------------- counters ---- */

typedef struct QwCountingSink {
    QwSink *inner;
    QwMetrics *metrics;
    QwCancelFn cancel;
    void *context;
} QwCountingSink;

static int qw_counting_write(void *context, const void *data, size_t size) {
    QwCountingSink *sink = (QwCountingSink *)context;
    int status;
    if (sink->cancel != NULL && sink->cancel(sink->context) != 0) {
        return QW_STATUS_ERR_CANCELLED;
    }
    status = sink->inner->write(sink->inner->ctx, data, size);
    if (status == QW_STATUS_OK && sink->metrics != NULL) {
        sink->metrics->bytes_written += size;
    }
    return status;
}

static int qw_counting_flush(void *context) {
    QwCountingSink *sink = (QwCountingSink *)context;
    return sink->inner->flush != NULL ? sink->inner->flush(sink->inner->ctx)
                                      : QW_STATUS_OK;
}

static int qw_counting_close(void *context) {
    free(context);
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- read ---- */

/* Projects a Fixed-only document into a Flow document through the layout
 * engine. Used when a writer accepts only Flow (PDF -> TXT/DOCX/...). */
static QwDocument *qw_project_fixed_to_flow(const QwDocument *document,
                                            QwReport *report, QwError *error) {
    QwDocumentBuilder *builder;
    QwLayoutOptions options;
    QwLayoutStats stats;

    if (document == NULL || (document->view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) == 0) {
        return NULL;
    }
    builder = qw_document_builder_create(error);
    if (builder == NULL) {
        return NULL;
    }
    qw_layout_options_init(&options);
    qw_document_builder_set_source(builder, document->source.format,
                                   document->source.size, document->source.path);
    qw_document_builder_set_provenance(builder, "core/layout", "1", NULL, 0.85, 1);
    if (qw_layout_fixed_to_flow(document, builder, &options, &stats, report) !=
        QW_STATUS_OK) {
        qw_document_builder_destroy(builder);
        return NULL;
    }
    return qw_document_builder_finish(builder, error);
}

static int qw_set_report_error(QwReport *report, QwStatus status,
                               const char *code, const char *message) {
    if (report == NULL) {
        return (int)status;
    }
    if (qw_report_error(report) != NULL &&
        qw_report_error(report)->status != QW_STATUS_OK) {
        return (int)status;
    }
    qw_report_add_error(report, status, code, message);
    return (int)status;
}

QwStatus qw_read(QwSource *source, const QwReadOptions *options,
            QwDocument **out_document, QwReport *report) {
    QwReadOptions effective;
    QwLimits limits;
    QwMetrics local_metrics;
    QwMetrics *metrics;
    QwSource buffered_source;
    QwBuffer buffered;
    int have_buffered = 0;
    char format[32];
    char sha256[65];
    char options_hash[65];
    const QwProvider *provider;
    QwDocumentBuilder *builder = NULL;
    QwGuardedSource *guard;
    QwSource guarded;
    QwError error;
    int status;
    int provider_status;

    if (out_document == NULL) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "read/invalid_argument",
                                   "output document handle is null");
    }
    *out_document = NULL;
    if (source == NULL || source->read == NULL) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "read/invalid_source", "source is null");
    }
    if (options != NULL &&
        !qw_check_struct_size(options->struct_size, sizeof(QwReadOptions))) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "read/options_version",
                                   "read options are smaller than this core");
    }

    qw_error_clear(&error);
    qw_metrics_init(&local_metrics);
    metrics = qw_report_metrics_mut(report, &local_metrics);
    qw_metrics_init(metrics);

    if (options != NULL) {
        effective = *options;
    } else {
        qw_read_options_init(&effective);
    }
    limits = effective.limits;
    qw_limits_apply_defaults(&limits);
    effective.limits = limits;

    /* Buffer the input once so detection, hashing and the provider all see the
     * same bytes from offset zero. This also keeps file sources as fast as
     * memory sources: providers may issue many small reads while parsing. */
    memset(&buffered_source, 0, sizeof(buffered_source));
    qw_buffer_init(&buffered);
    {
        status = qw_source_read_all(source, &buffered, &limits, &error);
        if (status != QW_STATUS_OK) {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            qw_buffer_free(&buffered);
            return status;
        }
        status = qw_source_memory(buffered.data, buffered.size, &buffered_source);
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&buffered);
            return qw_set_report_error(report, (QwStatus)status,
                                       "read/out_of_memory",
                                       "cannot buffer the input source");
        }
        source = &buffered_source;
        have_buffered = 1;
    }

    status = qw_registry_detect(source, format, sizeof(format), &error);
    if (status != QW_STATUS_OK) {
        if (effective.format_hint != NULL && effective.format_hint[0] != '\0') {
            snprintf(format, sizeof(format), "%s", effective.format_hint);
            status = QW_STATUS_OK;

        } else {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            if (have_buffered) {
                qw_source_close(&buffered_source);
                qw_buffer_free(&buffered);
            }
            return status;
        }
    }

    provider = qw_registry_find_reader_for_format(format);
    if (provider == NULL) {
        qw_error_set(&error, QW_STATUS_ERR_UNSUPPORTED, "read/unsupported_format",
                     "no provider can read this format");
        qw_error_set_location(&error, format);
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return QW_STATUS_ERR_UNSUPPORTED;
    }

    if ((uint32_t)effective.repair_level != QW_REPAIR_NONE &&
        (provider->read.repair_levels &
         QW_REPAIR_MASK((QwRepairLevel)effective.repair_level)) == 0) {
        if (report != NULL) {
            qw_report_add_warning(report, "read/repair_unsupported",
                                  "the provider does not support the requested repair level",
                                  provider->id);
        }
        effective.repair_level = QW_REPAIR_NONE;
    }

    /* The provider sees the format the registry settled on, so readers that
     * label or parse by format never see an empty hint after detection. */
    if (effective.format_hint == NULL || effective.format_hint[0] == '\0') {
        effective.format_hint = format;
    }

    status = qw_source_sha256(source, sha256, &error);
    if (status != QW_STATUS_OK) {
        if (report != NULL && qw_error_is_set(&error)) {
            qw_report_set_error(report, &error);
        }
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return status;
    }
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    {
        char source_tag[80];
        char option_tag[80];
        uint64_t source_size = 0;
        snprintf(source_tag, sizeof(source_tag), "sha256:%s", sha256);
        qw_read_options_hash(&effective, options_hash);
        snprintf(option_tag, sizeof(option_tag), "sha256:%s", options_hash);
        qw_document_builder_set_fingerprint(builder, source_tag, option_tag);
        if (source->size != NULL) {
            source->size(source->ctx, &source_size);
        }
        qw_document_builder_set_source(builder, format, source_size,
                                       effective.source_path);
        qw_document_builder_set_provenance(builder, provider->id,
                                           provider->version, option_tag, 0.0, 0);
    }

    guard = qw_guard_source_create(source, effective.cancel,
                                   effective.cancel_context, metrics, 0);    if (guard == NULL) {
        qw_document_builder_destroy(builder);
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return qw_set_report_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "read/out_of_memory",
                                   "cannot create the guarded source");
    }
    qw_guard_source_view(guard, &guarded);
    status = provider->read.run(provider, &guarded, &effective, builder, report);
    provider_status = status;

    if (qw_guard_source_cancelled(guard)) {
        provider_status = QW_STATUS_ERR_CANCELLED;
    }
    qw_guard_source_destroy(guard);

    if (provider_status != QW_STATUS_OK) {
        if (report != NULL && !qw_report_failed(report)) {
            qw_error_set(&error, (QwStatus)provider_status, "read/provider_failed",
                         "the provider could not read the input");
            qw_error_set_location(&error, format);
            qw_report_set_error(report, &error);
        }
        qw_document_builder_destroy(builder);
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return provider_status;
    }

    if (report != NULL) {
        qw_builder_adopt_report(builder, report);
    }

    *out_document = qw_document_builder_finish(builder, &error);
    if (*out_document == NULL) {
        if (report != NULL && qw_error_is_set(&error)) {
            qw_report_set_error(report, &error);
        }
        if (have_buffered) {
            qw_source_close(&buffered_source);
            qw_buffer_free(&buffered);
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    {
        uint64_t bytes_read = metrics->bytes_read;
        qw_metrics_init(metrics);
        metrics->bytes_read = bytes_read;
    }
    qw_count_document(*out_document, metrics);
    metrics->peak_memory = qw_document_bytes(*out_document);
    metrics->warnings = (*out_document)->warning_count;
    metrics->losses = (*out_document)->loss_count;
    (*out_document)->metrics = *metrics;

    if (have_buffered) {
        qw_source_close(&buffered_source);
        qw_buffer_free(&buffered);
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- write ---- */

QwStatus qw_write(const QwDocument *document, const char *target,
             const QwWriteOptions *options, QwSink *sink, QwReport *report) {
    QwWriteOptions effective;
    QwLimits limits;
    QwMetrics local_metrics;
    QwMetrics *metrics;
    const QwProvider *provider;
    QwViewKind view;
    QwError error;
    QwReport *active_report = report;
    int local_report = 0;
    QwCountingSink *counting;
    QwSink counted;
    int status;

    if (document == NULL || target == NULL || sink == NULL) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "write/invalid_argument",
                                   "document, target or sink is null");
    }
    if (options != NULL &&
        !qw_check_struct_size(options->struct_size, sizeof(QwWriteOptions))) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "write/options_version",
                                   "write options are smaller than this core");
    }
    if (options != NULL) {
        effective = *options;
    } else {
        qw_write_options_init(&effective);
    }
    limits = effective.limits;
    qw_limits_apply_defaults(&limits);
    effective.limits = limits;

    if (active_report == NULL) {
        active_report = qw_report_create();
        if (active_report == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        local_report = 1;
    }
    qw_error_clear(&error);
    qw_metrics_init(&local_metrics);
    metrics = qw_report_metrics_mut(active_report, &local_metrics);

    provider = qw_registry_find_writer_for_target(target);
    if (provider == NULL) {
        qw_error_set(&error, QW_STATUS_ERR_UNSUPPORTED, "write/unsupported_target",
                     "no provider can write this target format");
        qw_error_set_location(&error, target);
        qw_error_set_remediation(&error,
                                 "list the compiled providers to see the targets "
                                 "this build supports");
        qw_report_set_error(active_report, &error);
        if (local_report) {
            qw_report_destroy(active_report);
        }
        return QW_STATUS_ERR_UNSUPPORTED;
    }

    status = qw_select_view(document, provider, effective.view, &view, &error);
    if (status != QW_STATUS_OK &&
        (document->view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) != 0 &&
        (provider->write.accepts & QW_VIEW_MASK(QW_VIEW_FLOW)) != 0 &&
        (effective.view < 0 || effective.view == QW_VIEW_FLOW)) {
        const QwDocument *projected_document = NULL;
        QwDocument *projected = qw_project_fixed_to_flow(document, active_report,
                                                         &error);
        if (projected != NULL) {
            projected_document = projected;
            view = QW_VIEW_FLOW;
            status = QW_STATUS_OK;
            effective.view = (int)view;
            qw_declare_conversion_losses(document, provider, view,
                                         active_report);
            /* Write from the projected document and release it. */
            counting = (QwCountingSink *)calloc(1, sizeof(QwCountingSink));
            if (counting == NULL) {
                qw_document_free(projected);
                if (local_report) {
                    qw_report_destroy(active_report);
                }
                return qw_set_report_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                           "write/out_of_memory",
                                           "cannot allocate the counting sink");
            }
            counting->inner = sink;
            counting->metrics = metrics;
            counting->cancel = effective.cancel;
            counting->context = effective.cancel_context;
            counted.write = qw_counting_write;
            counted.flush = qw_counting_flush;
            counted.close = qw_counting_close;
            counted.ctx = counting;
            counted.describe = NULL;
        counted.abort = NULL;
            status = provider->write.run(provider, projected_document, &effective,
                                         &counted, active_report);
            free(counting);
            qw_document_free(projected);
            if (status == QW_STATUS_OK && sink->flush != NULL) {
                status = sink->flush(sink->ctx);
            }
            if (status != QW_STATUS_OK && !qw_report_failed(active_report)) {
                qw_error_set(&error, (QwStatus)status, "write/provider_failed",
                             "the target writer could not produce the file");
                qw_error_set_location(&error, target);
                qw_report_set_error(active_report, &error);
            }
            if (local_report) {
                qw_report_destroy(active_report);
            }
            return status;
        }
    }
    if (status != QW_STATUS_OK) {
        qw_report_set_error(active_report, &error);
        if (local_report) {
            qw_report_destroy(active_report);
        }
        return status;
    }
    effective.view = (int)view;

    qw_declare_conversion_losses(document, provider, view, active_report);

    counting = (QwCountingSink *)calloc(1, sizeof(QwCountingSink));
    if (counting == NULL) {
        if (local_report) {
            qw_report_destroy(active_report);
        }
        return qw_set_report_error(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                   "write/out_of_memory",
                                   "cannot allocate the counting sink");
    }
    counting->inner = sink;
    counting->metrics = metrics;
    counting->cancel = effective.cancel;
    counting->context = effective.cancel_context;
    counted.write = qw_counting_write;
    counted.flush = qw_counting_flush;
    counted.close = qw_counting_close;
    counted.ctx = counting;
    counted.describe = NULL;
        counted.abort = NULL;

    status = provider->write.run(provider, document, &effective, &counted,
                                 active_report);
    free(counting);
    if (status == QW_STATUS_OK && sink->flush != NULL) {
        status = sink->flush(sink->ctx);
    }
    if (status != QW_STATUS_OK) {
        if (!qw_report_failed(active_report)) {
            qw_error_set(&error, (QwStatus)status, "write/provider_failed",
                         "the target writer could not produce the file");
            qw_error_set_location(&error, target);
            qw_report_set_error(active_report, &error);
        }
    }
    if (local_report) {
        qw_report_destroy(active_report);
    }
    return status;
}

/* ------------------------------------------------------------ convert ---- */

QwStatus qw_convert(QwSource *source, const char *target,
               const QwConvertOptions *options, QwSink *sink, QwReport *report) {
    QwConvertOptions effective;
    QwReadOptions read_options;
    QwWriteOptions write_options;
    QwDocument *document = NULL;
    int status;

    if (source == NULL || target == NULL || sink == NULL) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "convert/invalid_argument",
                                   "source, target or sink is null");
    }
    if (options != NULL &&
        !qw_check_struct_size(options->struct_size, sizeof(QwConvertOptions))) {
        return qw_set_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                   "convert/options_version",
                                   "convert options are smaller than this core");
    }
    if (options != NULL) {
        effective = *options;
    } else {
        qw_convert_options_init(&effective);
    }

    qw_read_options_init(&read_options);
    read_options.password = effective.password;
    read_options.source_path = effective.source_path;
    read_options.format_hint = effective.format_hint;
    read_options.page_first = effective.page_first;
    read_options.page_last = effective.page_last;
    read_options.has_page_range = effective.has_page_range;
    read_options.repair_level = effective.repair_level;
    read_options.limits = effective.limits;
    read_options.cancel = effective.cancel;
    read_options.cancel_context = effective.cancel_context;

    status = qw_read(source, &read_options, &document, report);
    if (status != QW_STATUS_OK) {
        return status;
    }

    qw_write_options_init(&write_options);
    write_options.view = effective.view;
    write_options.overwrite = effective.overwrite;
    write_options.profile = effective.profile;
    write_options.limits = effective.limits;
    write_options.cancel = effective.cancel;
    write_options.cancel_context = effective.cancel_context;

    status = qw_write(document, target, &write_options, sink, report);
    qw_document_free(document);
    return status;
}

/* -------------------------------------------------------------- path ------ */

static int qw_path_report_error(QwReport *report, QwStatus status,
                                const char *code, const char *message,
                                const char *location) {
    QwError error;
    qw_error_clear(&error);
    qw_error_set(&error, status, code, message);
    if (location != NULL) {
        qw_error_set_location(&error, location);
    }
    if (report != NULL) {
        qw_report_set_error(report, &error);
    }
    return (int)status;
}

static int qw_path_join(const char *directory, const char *name, char **out) {
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(name);
    int separator = directory_length > 0u && directory[directory_length - 1u] != '/' &&
                    directory[directory_length - 1u] != '\\';
    char *path = (char *)malloc(directory_length + (size_t)separator + name_length +
                                1u);
    if (path == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(path, directory, directory_length);
    if (separator) {
        path[directory_length] = '/';
        directory_length++;
    }
    memcpy(path + directory_length, name, name_length + 1u);
    *out = path;
    return QW_STATUS_OK;
}

/*
 * Hashes a directory deterministically: for every immediate regular file in
 * name order it feeds "name" and the file's SHA-256 hex into one context, then
 * the total byte count. The same directory therefore yields the same document
 * id on every run and platform.
 */
static int qw_directory_fingerprint(const char *directory,
                                    const QwLimits *limits, char out[65],
                                    uint64_t *out_bytes, QwError *error) {
    char **names = NULL;
    size_t count = 0u;
    size_t index;
    uint64_t total = 0u;
    QwSha256Ctx ctx;
    int status;

    status = qw_directory_files(directory, &names, &count, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    qw_sha256_init(&ctx);
    for (index = 0u; index < count; index++) {
        char *path = NULL;
        QwSource source;
        QwError file_error;
        char hex[65];
        uint64_t size = 0u;

        memset(&source, 0, sizeof(source));
        qw_error_clear(&file_error);
        status = qw_path_join(directory, names[index], &path);
        if (status != QW_STATUS_OK) {
            break;
        }
        status = qw_source_file(path, &source, &file_error);
        if (status == QW_STATUS_OK) {
            status = qw_source_sha256(&source, hex, &file_error);
        }
        if (status == QW_STATUS_OK && source.size != NULL) {
            (void)source.size(source.ctx, &size);
        }
        qw_source_close(&source);
        free(path);
        if (status != QW_STATUS_OK) {
            if (error != NULL && qw_error_is_set(&file_error)) {
                *error = file_error;
            }
            break;
        }
        total += size;
        if (limits != NULL && limits->max_bytes != 0u &&
            total > limits->max_bytes) {
            status = QW_STATUS_ERR_RESOURCE_LIMIT;
            break;
        }
        qw_sha256_update(&ctx, names[index], strlen(names[index]));
        qw_sha256_update(&ctx, hex, 64u);
    }
    qw_directory_files_free(names, count);
    if (status == QW_STATUS_ERR_RESOURCE_LIMIT) {
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "read/limit",
                     "the directory exceeds the byte budget");
        return status;
    }
    if (status != QW_STATUS_OK) {
        return status;
    }
    qw_sha256_update(&ctx, &total, sizeof(total));
    qw_sha256_hex_from_ctx(&ctx, out);
    *out_bytes = total;
    return QW_STATUS_OK;
}

static const QwPathReadDesc *qw_path_select(const QwReadOptions *options,
                                            const char *path, QwError *error) {
    size_t index;
    if (options->format_hint != NULL && options->format_hint[0] != '\0') {
        const QwPathReadDesc *desc =
            qw_registry_path_reader_for_format(options->format_hint);
        if (desc == NULL) {
            qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED,
                         "read/path_unsupported",
                         "no path reader is compiled in for this format");
            qw_error_set_location(error, options->format_hint);
            qw_error_set_remediation(
                error, "list the compiled providers to see path-read formats");
            return NULL;
        }
        return desc;
    }
    for (index = 0u; index < qw_registry_path_reader_count(); index++) {
        const QwPathReadDesc *desc = qw_registry_path_reader(index);
        if (desc != NULL && desc->probe != NULL && desc->probe(path)) {
            return desc;
        }
    }
    qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "read/path_unsupported",
                 "no path reader recognises this directory");
    qw_error_set_remediation(error,
                             "pass the format id, for example --format pdg");
    return NULL;
}

QwStatus qw_read_path(const char *utf8_path, const QwReadOptions *options,
                 QwDocument **out_document, QwReport *report) {
    QwReadOptions effective;
    QwLimits limits;
    QwError error;
    int is_directory = 0;
    int status;

    if (out_document == NULL) {
        return qw_path_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                    "read/invalid_argument",
                                    "output document handle is null", NULL);
    }
    *out_document = NULL;
    if (utf8_path == NULL || utf8_path[0] == '\0') {
        return qw_path_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                    "read/invalid_path",
                                    "the input path is null or empty", NULL);
    }
    if (options != NULL &&
        !qw_check_struct_size(options->struct_size, sizeof(QwReadOptions))) {
        return qw_path_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                    "read/options_version",
                                    "read options are smaller than this core",
                                    NULL);
    }
    if (options != NULL) {
        effective = *options;
    } else {
        qw_read_options_init(&effective);
    }
    limits = effective.limits;
    qw_limits_apply_defaults(&limits);
    effective.limits = limits;
    if (effective.source_path == NULL) {
        effective.source_path = utf8_path;
    }

    qw_error_clear(&error);
    status = qw_path_is_directory(utf8_path, &is_directory);
    if (status != QW_STATUS_OK) {
        return qw_path_report_error(report, QW_STATUS_ERR_IO, "read/path",
                                    "cannot stat the input path", utf8_path);
    }
    if (!is_directory) {
        QwSource source;
        memset(&source, 0, sizeof(source));
        status = qw_source_file(utf8_path, &source, &error);
        if (status != QW_STATUS_OK) {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            return status;
        }
        status = qw_read(&source, &effective, out_document, report);
        qw_source_close(&source);
        return status;
    }

    {
        const QwPathReadDesc *desc = qw_path_select(&effective, utf8_path, &error);
        const QwProvider *provider;
        QwDocumentBuilder *builder;
        QwMetrics local_metrics;
        QwMetrics *metrics;
        char digest[65];
        char source_tag[80];
        char option_hash[65];
        char option_tag[80];
        uint64_t total_bytes = 0u;
        const char *format;

        if (desc == NULL) {
            if (report != NULL) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        provider = qw_registry_find_by_id(desc->provider_id);
        if (provider == NULL) {
            return qw_path_report_error(report, QW_STATUS_ERR_INTERNAL,
                                        "read/path_provider",
                                        "the path reader has no owning provider",
                                        desc->provider_id);
        }
        format = effective.format_hint != NULL && effective.format_hint[0] != '\0'
                     ? effective.format_hint
                     : desc->formats[0];
        if ((uint32_t)effective.repair_level != QW_REPAIR_NONE &&
            (desc->repair_levels &
             QW_REPAIR_MASK((QwRepairLevel)effective.repair_level)) == 0) {
            if (report != NULL) {
                qw_report_add_warning(
                    report, "read/repair_unsupported",
                    "the path reader does not support the requested repair level",
                    provider->id);
            }
            effective.repair_level = QW_REPAIR_NONE;
        }
        status = qw_directory_fingerprint(utf8_path, &limits, digest,
                                          &total_bytes, &error);
        if (status != QW_STATUS_OK) {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            return status;
        }
        builder = qw_document_builder_create(&error);
        if (builder == NULL) {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_metrics_init(&local_metrics);
        metrics = qw_report_metrics_mut(report, &local_metrics);
        qw_metrics_init(metrics);
        snprintf(source_tag, sizeof(source_tag), "sha256:%s", digest);
        qw_read_options_hash(&effective, option_hash);
        snprintf(option_tag, sizeof(option_tag), "sha256:%s", option_hash);
        qw_document_builder_set_fingerprint(builder, source_tag, option_tag);
        qw_document_builder_set_source(builder, format, total_bytes, utf8_path);
        qw_document_builder_set_provenance(
            builder, provider->id, provider->version, option_tag, 0.0, 0);
        status = desc->run(provider, utf8_path, &effective, builder, report);
        if (status != QW_STATUS_OK) {
            qw_document_builder_destroy(builder);
            if (report == NULL || !qw_report_failed(report)) {
                return qw_path_report_error(report, (QwStatus)status,
                                            "read/provider_failed",
                                            "the path reader could not read the input",
                                            utf8_path);
            }
            return status;
        }
        if (report != NULL) {
            qw_builder_adopt_report(builder, report);
        }
        *out_document = qw_document_builder_finish(builder, &error);
        if (*out_document == NULL) {
            if (report != NULL && qw_error_is_set(&error)) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        metrics->bytes_read = total_bytes;
        qw_count_document(*out_document, metrics);
        metrics->peak_memory = qw_document_bytes(*out_document);
        metrics->warnings = (*out_document)->warning_count;
        metrics->losses = (*out_document)->loss_count;
        (*out_document)->metrics = *metrics;
        return QW_STATUS_OK;
    }
}

QwStatus qw_convert_path(const char *utf8_path, const char *target,
                    const QwConvertOptions *options, QwSink *sink,
                    QwReport *report) {
    QwConvertOptions effective;
    QwReadOptions read_options;
    QwWriteOptions write_options;
    QwDocument *document = NULL;
    int status;

    if (utf8_path == NULL || target == NULL || sink == NULL) {
        return qw_path_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                    "convert/invalid_argument",
                                    "path, target or sink is null", NULL);
    }
    if (options != NULL &&
        !qw_check_struct_size(options->struct_size, sizeof(QwConvertOptions))) {
        return qw_path_report_error(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                    "convert/options_version",
                                    "convert options are smaller than this core",
                                    NULL);
    }
    if (options != NULL) {
        effective = *options;
    } else {
        qw_convert_options_init(&effective);
    }
    qw_read_options_init(&read_options);
    read_options.password = effective.password;
    read_options.source_path =
        effective.source_path != NULL ? effective.source_path : utf8_path;
    read_options.format_hint = effective.format_hint;
    read_options.page_first = effective.page_first;
    read_options.page_last = effective.page_last;
    read_options.has_page_range = effective.has_page_range;
    read_options.repair_level = effective.repair_level;
    read_options.limits = effective.limits;
    read_options.cancel = effective.cancel;
    read_options.cancel_context = effective.cancel_context;

    status = qw_read_path(utf8_path, &read_options, &document, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    qw_write_options_init(&write_options);
    write_options.view = effective.view;
    write_options.overwrite = effective.overwrite;
    write_options.profile = effective.profile;
    write_options.limits = effective.limits;
    write_options.cancel = effective.cancel;
    write_options.cancel_context = effective.cancel_context;
    status = qw_write(document, target, &write_options, sink, report);
    qw_document_free(document);
    return status;
}
