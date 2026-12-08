#ifndef QUIREWISE_CORE_REGISTRY_H
#define QUIREWISE_CORE_REGISTRY_H

/*
 * Provider registry and format detection (V0.4_PLAN.md §8.2, §6.1).
 *
 * Registration is static: the composition root (the CLI, or a library consumer)
 * registers the providers it compiled in. The registry holds no format logic;
 * it only dispatches by id, format, extension and magic.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/core/provider.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Registers a provider. Registering the same provider twice is a no-op. */
QW_API QwStatus qw_registry_register(const QwProvider *provider, QwError *error);

/* Registers an optional path-based reader (v0.5). One reader per provider id. */
QW_API QwStatus qw_registry_register_path_reader(const QwPathReadDesc *desc,
                                            QwError *error);
/* Looks up a path reader by format id, or by the owning provider id. */
QW_API const QwPathReadDesc *qw_registry_path_reader_for_format(
    const char *format);
QW_API const QwPathReadDesc *qw_registry_path_reader_for_provider(
    const char *provider_id);
/* Iteration over registered path readers (registry order). */
QW_API size_t qw_registry_path_reader_count(void);
QW_API const QwPathReadDesc *qw_registry_path_reader(size_t index);
/* Removes every registration; intended for tests and process teardown. */
QW_API void qw_registry_clear(void);
QW_API size_t qw_registry_provider_count(void);
QW_API const QwProvider *qw_registry_provider(size_t index);
QW_API const QwProvider *qw_registry_find_by_id(const char *id);

/* Dispatch: first registered provider wins for a given format/target. */
QW_API const QwProvider *qw_registry_find_reader_for_format(const char *format);
QW_API const QwProvider *qw_registry_find_writer_for_target(const char *target);

/*
 * Format detection. Format identity comes from content first; the extension is
 * only a hint and never overrides a magic match. Returns QW_STATUS_ERR_FORMAT
 * when no provider claims the bytes.
 */
QW_API QwStatus qw_registry_detect(QwSource *source, char *format_out,
                              size_t format_size, QwError *error);
QW_API QwStatus qw_registry_detect_bytes(const void *data, size_t size,
                                    char *format_out, size_t format_size);
/* Resolves a format id from a path extension (".pdf" -> "pdf"). */
QW_API QwStatus qw_registry_format_from_extension(const char *path, char *format_out,
                                             size_t format_size);

/*
 * Generates the capability matrix as JSON from the registered descriptors.
 * This is the only source of the published support matrix; hand written tables
 * are forbidden.
 */
QW_API QwStatus qw_registry_describe_json(QwBuffer *out, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_REGISTRY_H */
