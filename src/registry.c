#include <stdio.h>
#include <string.h>

#include "quirewise/core/registry.h"
#include "internal.h"

#define QW_MAX_PROVIDERS 128u
#define QW_MAX_PATH_READERS 16u

static const QwProvider *g_providers[QW_MAX_PROVIDERS];
static size_t g_provider_count;
static const QwPathReadDesc *g_path_readers[QW_MAX_PATH_READERS];
static size_t g_path_reader_count;

QwStatus qw_registry_register(const QwProvider *provider, QwError *error) {
    size_t i;
    if (provider == NULL || provider->id == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "registry/invalid_provider",
                     "provider descriptor is null or has no id");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (i = 0; i < g_provider_count; i++) {
        if (g_providers[i] == provider ||
            qw_string_equal(g_providers[i]->id, provider->id)) {
            return QW_STATUS_OK;
        }
    }
    if (g_provider_count >= QW_MAX_PROVIDERS) {
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "registry/full",
                     "the provider registry is full");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    g_providers[g_provider_count++] = provider;
    return QW_STATUS_OK;
}

void qw_registry_clear(void) {
    memset(g_providers, 0, sizeof(g_providers));
    g_provider_count = 0;
    memset(g_path_readers, 0, sizeof(g_path_readers));
    g_path_reader_count = 0;
}

QwStatus qw_registry_register_path_reader(const QwPathReadDesc *desc,
                                     QwError *error) {
    size_t i;
    if (desc == NULL || desc->provider_id == NULL || desc->run == NULL ||
        desc->formats == NULL || desc->format_count == 0u) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "registry/invalid_path_reader",
                     "path reader descriptor is incomplete");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    for (i = 0; i < g_path_reader_count; i++) {
        if (qw_string_equal(g_path_readers[i]->provider_id, desc->provider_id)) {
            return QW_STATUS_OK;
        }
    }
    if (g_path_reader_count >= QW_MAX_PATH_READERS) {
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "registry/full",
                     "the path reader registry is full");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    g_path_readers[g_path_reader_count++] = desc;
    return QW_STATUS_OK;
}

const QwPathReadDesc *qw_registry_path_reader_for_format(const char *format) {
    size_t i;
    if (format == NULL) {
        return NULL;
    }
    for (i = 0; i < g_path_reader_count; i++) {
        const QwPathReadDesc *desc = g_path_readers[i];
        size_t j;
        for (j = 0; j < desc->format_count; j++) {
            if (desc->formats[j] != NULL &&
                qw_string_equal_nocase(desc->formats[j], format)) {
                return desc;
            }
        }
    }
    return NULL;
}

const QwPathReadDesc *qw_registry_path_reader_for_provider(
    const char *provider_id) {
    size_t i;
    if (provider_id == NULL) {
        return NULL;
    }
    for (i = 0; i < g_path_reader_count; i++) {
        if (qw_string_equal(g_path_readers[i]->provider_id, provider_id)) {
            return g_path_readers[i];
        }
    }
    return NULL;
}

size_t qw_registry_path_reader_count(void) {
    return g_path_reader_count;
}

const QwPathReadDesc *qw_registry_path_reader(size_t index) {
    return index < g_path_reader_count ? g_path_readers[index] : NULL;
}

size_t qw_registry_provider_count(void) {
    return g_provider_count;
}

const QwProvider *qw_registry_provider(size_t index) {
    return index < g_provider_count ? g_providers[index] : NULL;
}

const QwProvider *qw_registry_find_by_id(const char *id) {
    size_t i;
    if (id == NULL) {
        return NULL;
    }
    for (i = 0; i < g_provider_count; i++) {
        if (qw_string_equal(g_providers[i]->id, id)) {
            return g_providers[i];
        }
    }
    return NULL;
}

const QwProvider *qw_registry_find_reader_for_format(const char *format) {
    size_t i;
    if (format == NULL) {
        return NULL;
    }
    for (i = 0; i < g_provider_count; i++) {
        const QwProvider *provider = g_providers[i];
        size_t j;
        if (provider->read.run == NULL) {
            continue;
        }
        for (j = 0; j < provider->format_count; j++) {
            if (qw_string_equal_nocase(provider->formats[j], format)) {
                return provider;
            }
        }
    }
    return NULL;
}

const QwProvider *qw_registry_find_writer_for_target(const char *target) {
    size_t i;
    if (target == NULL) {
        return NULL;
    }
    for (i = 0; i < g_provider_count; i++) {
        const QwProvider *provider = g_providers[i];
        size_t j;
        if (provider->write.run == NULL) {
            continue;
        }
        for (j = 0; j < provider->write.target_count; j++) {
            if (qw_string_equal_nocase(provider->write.targets[j], target)) {
                return provider;
            }
        }
    }
    return NULL;
}

static size_t qw_registry_magic_span(void) {
    size_t span = 0;
    size_t i;
    for (i = 0; i < g_provider_count; i++) {
        const QwProvider *provider = g_providers[i];
        size_t j;
        for (j = 0; j < provider->magic_count; j++) {
            size_t needed = provider->magic[j].offset + provider->magic[j].length;
            if (needed > span) {
                span = needed;
            }
        }
    }
    return span;
}

static const char *qw_match_magic(const uint8_t *data, size_t size) {
    const char *best_format = NULL;
    int best_confidence = 0;
    size_t i;

    for (i = 0; i < g_provider_count; i++) {
        const QwProvider *provider = g_providers[i];
        size_t j;
        for (j = 0; j < provider->magic_count; j++) {
            const QwMagic *magic = &provider->magic[j];
            if (magic->bytes == NULL || magic->length == 0) {
                continue;
            }
            if (magic->offset > size || magic->length > size - magic->offset) {
                continue;
            }
            if (memcmp(data + magic->offset, magic->bytes, magic->length) != 0) {
                continue;
            }
            if (magic->confidence > best_confidence) {
                best_confidence = magic->confidence;
                best_format = magic->format;
            }
        }
    }
    return best_format;
}

QwStatus qw_registry_detect_bytes(const void *data, size_t size, char *format_out,
                             size_t format_size) {
    const char *format;
    if (data == NULL || format_out == NULL || format_size == 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    format = qw_match_magic((const uint8_t *)data, size);
    if (format == NULL) {
        format_out[0] = '\0';
        return QW_STATUS_ERR_FORMAT;
    }
    if (strlen(format) + 1u > format_size) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    memcpy(format_out, format, strlen(format) + 1u);
    return QW_STATUS_OK;
}

QwStatus qw_registry_detect(QwSource *source, char *format_out, size_t format_size,
                       QwError *error) {
    QwBuffer prefix;
    size_t span;
    int status;

    if (source == NULL || format_out == NULL || format_size == 0) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "registry/invalid_source", "source is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    format_out[0] = '\0';
    span = qw_registry_magic_span();
    if (span == 0) {
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "detect/no_providers",
                     "no provider registered a magic rule");
        return QW_STATUS_ERR_FORMAT;
    }
    qw_buffer_init(&prefix);
    if (qw_source_seekable(source) && source->seek(source->ctx, 0) != QW_STATUS_OK) {
        qw_error_set(error, QW_STATUS_ERR_IO, "io/seek_failed",
                     "cannot rewind the source for detection");
        return QW_STATUS_ERR_IO;
    }
    status = qw_source_read_prefix(source, span, &prefix, error);
    if (status == QW_STATUS_OK) {
        status = qw_registry_detect_bytes(prefix.data, prefix.size, format_out,
                                          format_size);
        if (status == QW_STATUS_ERR_FORMAT) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "detect/no_match",
                         "no provider recognises the input bytes");
        }
    }
    qw_buffer_free(&prefix);
    return status;
}

QwStatus qw_registry_format_from_extension(const char *path, char *format_out,
                                      size_t format_size) {
    const char *dot;
    size_t i;

    if (path == NULL || format_out == NULL || format_size == 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    format_out[0] = '\0';
    dot = strrchr(path, '.');
    if (dot == NULL) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (i = 0; i < g_provider_count; i++) {
        const QwProvider *provider = g_providers[i];
        size_t j;
        for (j = 0; j < provider->extension_count; j++) {
            const QwExtension *extension = &provider->extensions[j];
            if (extension->extension == NULL || extension->format == NULL) {
                continue;
            }
            if (qw_string_equal_nocase(extension->extension, dot)) {
                size_t length = strlen(extension->format);
                if (length + 1u > format_size) {
                    return QW_STATUS_ERR_RESOURCE_LIMIT;
                }
                memcpy(format_out, extension->format, length + 1u);
                return QW_STATUS_OK;
            }
        }
    }
    return QW_STATUS_ERR_FORMAT;
}

/* ---------------------------------------------------------- describe ----- */

static void qw_json_string_or_null(QwBuffer *out, const char *text) {
    if (text == NULL) {
        qw_buffer_append_cstr(out, "null");
        return;
    }
    qw_json_escape(out, text);
}

static void qw_append_quoted(QwBuffer *out, const char *text) {
    qw_json_escape(out, text);
}

static void qw_json_names(QwBuffer *out, const char *const *names, size_t count) {
    size_t i;
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_json_string_or_null(out, names[i]);
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_view_mask(QwBuffer *out, uint32_t mask) {
    int kind;
    int first = 1;
    qw_buffer_append_byte(out, '[');
    for (kind = 0; kind <= QW_VIEW_SHEET; kind++) {
        if (mask & QW_VIEW_MASK((QwViewKind)kind)) {
            if (!first) {
                qw_buffer_append_byte(out, ',');
            }
            first = 0;
            qw_append_quoted(out, qw_view_name((QwViewKind)kind));
        }
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_repair_mask(QwBuffer *out, uint32_t mask) {
    int level;
    int first = 1;
    qw_buffer_append_byte(out, '[');
    for (level = QW_REPAIR_R1; level <= QW_REPAIR_R3; level++) {
        if (mask & QW_REPAIR_MASK((QwRepairLevel)level)) {
            if (!first) {
                qw_buffer_append_byte(out, ',');
            }
            first = 0;
            qw_append_quoted(out, qw_repair_level_name((QwRepairLevel)level));
        }
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_feature_mask(QwBuffer *out, uint32_t mask) {
    static const QwLossFeature features[] = {
        QW_FEATURE_TEXT,     QW_FEATURE_LAYOUT,   QW_FEATURE_STYLE,
        QW_FEATURE_TABLE,    QW_FEATURE_IMAGE,    QW_FEATURE_LINK,
        QW_FEATURE_FOOTNOTE, QW_FEATURE_FORMULA,  QW_FEATURE_METADATA};
    size_t i;
    int first = 1;
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < sizeof(features) / sizeof(features[0]); i++) {
        if (mask & (uint32_t)features[i]) {
            if (!first) {
                qw_buffer_append_byte(out, ',');
            }
            first = 0;
            qw_append_quoted(out, qw_feature_name(features[i]));
        }
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_extensions(QwBuffer *out, const QwExtension *extensions,
                               size_t count) {
    size_t i;
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_cstr(out, "{\"extension\":");
        qw_json_string_or_null(out, extensions[i].extension);
        qw_buffer_append_cstr(out, ",\"format\":");
        qw_json_string_or_null(out, extensions[i].format);
        qw_buffer_append_byte(out, '}');
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_magic_hex(QwBuffer *out, const uint8_t *bytes, size_t length) {
    static const char hex[] = "0123456789abcdef";
    size_t i;
    qw_buffer_append_byte(out, '"');
    for (i = 0; i < length; i++) {
        qw_buffer_append_byte(out, (uint8_t)hex[(bytes[i] >> 4) & 0x0Fu]);
        qw_buffer_append_byte(out, (uint8_t)hex[bytes[i] & 0x0Fu]);
    }
    qw_buffer_append_byte(out, '"');
}

static void qw_json_magic(QwBuffer *out, const QwMagic *magic, size_t count) {
    size_t i;
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_cstr(out, "{\"format\":");
        qw_json_string_or_null(out, magic[i].format);
        qw_buffer_append_cstr(out, ",\"offset\":");
        qw_json_uint(out, magic[i].offset);
        qw_buffer_append_cstr(out, ",\"length\":");
        qw_json_uint(out, magic[i].length);
        qw_buffer_append_cstr(out, ",\"confidence\":");
        qw_json_uint(out, (uint64_t)(magic[i].confidence < 0 ? 0
                                                             : magic[i].confidence));
        qw_buffer_append_cstr(out, ",\"hex\":");
        qw_json_magic_hex(out, magic[i].bytes, magic[i].length);
        qw_buffer_append_byte(out, '}');
    }
    qw_buffer_append_byte(out, ']');
}

static void qw_json_limits(QwBuffer *out, const QwLimits *limits) {
    qw_buffer_append_cstr(out, "{\"max_bytes\":");
    qw_json_uint(out, limits->max_bytes);
    qw_buffer_append_cstr(out, ",\"max_pages\":");
    qw_json_uint(out, limits->max_pages);
    qw_buffer_append_cstr(out, ",\"max_blocks\":");
    qw_json_uint(out, limits->max_blocks);
    qw_buffer_append_cstr(out, ",\"max_depth\":");
    qw_json_uint(out, limits->max_depth);
    qw_buffer_append_cstr(out, ",\"max_inflate_ratio\":");
    qw_json_uint(out, limits->max_inflate_ratio);
    qw_buffer_append_cstr(out, ",\"max_memory\":");
    qw_json_uint(out, limits->max_memory);
    qw_buffer_append_byte(out, '}');
}

static void qw_json_path_read(QwBuffer *out, const QwPathReadDesc *desc) {
    if (desc == NULL) {
        qw_buffer_append_cstr(out, "null");
        return;
    }
    qw_buffer_append_cstr(out, "{\"formats\":");
    qw_json_names(out, desc->formats, desc->format_count);
    qw_buffer_append_cstr(out, ",\"views\":");
    qw_json_view_mask(out, desc->views);
    qw_buffer_append_cstr(out, ",\"tier\":");
    qw_json_string_or_null(out, qw_tier_name(desc->tier));
    qw_buffer_append_cstr(out, ",\"quality\":");
    qw_json_string_or_null(out, qw_quality_name(desc->quality));
    qw_buffer_append_cstr(out, ",\"repair\":");
    qw_json_repair_mask(out, desc->repair_levels);
    qw_buffer_append_byte(out, '}');
}

static void qw_describe_provider(QwBuffer *out, const QwProvider *provider) {
    qw_buffer_append_cstr(out, "    {\"id\":");
    qw_json_string_or_null(out, provider->id);
    qw_buffer_append_cstr(out, ",\"version\":");
    qw_json_string_or_null(out, provider->version);
    qw_buffer_append_cstr(out, ",\"formats\":");
    qw_json_names(out, provider->formats, provider->format_count);
    qw_buffer_append_cstr(out, ",\"extensions\":");
    qw_json_extensions(out, provider->extensions, provider->extension_count);
    qw_buffer_append_cstr(out, ",\"read\":{\"views\":");
    qw_json_view_mask(out, provider->read.views);
    qw_buffer_append_cstr(out, ",\"tier\":");
    qw_json_string_or_null(out, qw_tier_name(provider->read.tier));
    qw_buffer_append_cstr(out, ",\"quality\":");
    qw_json_string_or_null(out, qw_quality_name(provider->read.quality));
    qw_buffer_append_cstr(out, ",\"repair\":");
    qw_json_repair_mask(out, provider->read.repair_levels);
    qw_buffer_append_cstr(out, "},\"write\":{\"targets\":");
    qw_json_names(out, provider->write.targets, provider->write.target_count);
    qw_buffer_append_cstr(out, ",\"accepts\":");
    qw_json_view_mask(out, provider->write.accepts);
    qw_buffer_append_cstr(out, ",\"native_views\":");
    qw_json_view_mask(out, provider->write.native_views);
    qw_buffer_append_cstr(out, ",\"preserves\":");
    qw_json_feature_mask(out, provider->write.preserves);
    qw_buffer_append_cstr(out, ",\"tier\":");
    qw_json_string_or_null(out, qw_tier_name(provider->write.tier));
    qw_buffer_append_cstr(out, ",\"quality\":");
    qw_json_string_or_null(out, qw_quality_name(provider->write.quality));
    qw_buffer_append_cstr(out, "},\"limits\":");
    qw_json_limits(out, &provider->limits);
    qw_buffer_append_cstr(out, ",\"magic\":");
    qw_json_magic(out, provider->magic, provider->magic_count);
    qw_buffer_append_cstr(out, ",\"conformance\":{\"corpus\":");
    qw_json_string_or_null(out, provider->conformance.corpus);
    qw_buffer_append_cstr(out, ",\"oracle\":");
    qw_json_names(out, provider->conformance.oracle,
                  provider->conformance.oracle_count);
    qw_buffer_append_cstr(out, ",\"report\":");
    qw_json_string_or_null(out, provider->conformance.report);
    qw_buffer_append_cstr(out, "},\"read_path\":");
    qw_json_path_read(out, qw_registry_path_reader_for_provider(provider->id));
    qw_buffer_append_byte(out, '}');
}

QwStatus qw_registry_describe_json(QwBuffer *out, QwError *error) {
    size_t i;
    if (out == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "registry/invalid",
                     "output buffer is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    qw_buffer_append_cstr(out,
                          "{\n  \"schema_version\": \"1.0\",\n  \"providers\": [\n");
    for (i = 0; i < g_provider_count; i++) {
        qw_describe_provider(out, g_providers[i]);
        if (i + 1u < g_provider_count) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
    }
    qw_buffer_append_cstr(out, "  ]\n}\n");
    return QW_STATUS_OK;
}
