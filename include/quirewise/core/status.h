#ifndef QUIREWISE_CORE_STATUS_H
#define QUIREWISE_CORE_STATUS_H

/*
 * Error taxonomy (V0.4_PLAN.md §6.5).
 *
 * Every provider reports failures through the same classification. A status is
 * a stable code; a category groups codes for callers that only need to branch
 * on "the input was bad" versus "the format was bad" versus "we ran out of
 * budget". Errors carry a human readable message, an optional location and an
 * optional remediation hint, and never carry guessed content.
 */

#include "quirewise/core/base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwStatus {
    QW_STATUS_OK = 0,
    QW_STATUS_ERR_INVALID_ARGUMENT = -1,
    QW_STATUS_ERR_OUT_OF_MEMORY = -2,
    QW_STATUS_ERR_IO = -3,
    QW_STATUS_ERR_FORMAT = -4,
    QW_STATUS_ERR_UNSUPPORTED = -5,
    QW_STATUS_ERR_DECODE = -6,
    QW_STATUS_ERR_EMPTY = -8,
    QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED = -9,
    QW_STATUS_ERR_RESOURCE_LIMIT = -11,
    QW_STATUS_ERR_CANCELLED = -12,
    QW_STATUS_ERR_SECURITY = -13,
    QW_STATUS_ERR_INTERNAL = -14
} QwStatus;

typedef enum QwErrorCategory {
    QW_CATEGORY_NONE = 0,
    QW_CATEGORY_INPUT,
    QW_CATEGORY_FORMAT,
    QW_CATEGORY_UNSUPPORTED,
    QW_CATEGORY_RESOURCE,
    QW_CATEGORY_IO,
    QW_CATEGORY_SECURITY,
    QW_CATEGORY_INTERNAL
} QwErrorCategory;

#define QW_ERROR_MESSAGE_SIZE 512
#define QW_ERROR_LOCATION_SIZE 128
#define QW_ERROR_CODE_SIZE 64
#define QW_ERROR_REMEDIATION_SIZE 256

/*
 * A fully owned error value. All strings are NUL terminated and copied in, so
 * an error may outlive the provider call that produced it.
 */
typedef struct QwError {
    QwStatus status;
    QwErrorCategory category;
    char code[QW_ERROR_CODE_SIZE];
    char message[QW_ERROR_MESSAGE_SIZE];
    char location[QW_ERROR_LOCATION_SIZE];
    int recoverable;
    int partial;
    char remediation[QW_ERROR_REMEDIATION_SIZE];
} QwError;

/* Resets to QW_STATUS_OK with empty fields. */
QW_API void qw_error_clear(QwError *error);

/*
 * Fills an error. `code` is a stable machine readable token such as
 * "pdf/xref_corrupt" or "io/open_failed"; `message` is human readable.
 * Any of the three strings may be NULL.
 */
QW_API void qw_error_set(QwError *error, QwStatus status, const char *code,
                         const char *message);
QW_API void qw_error_set_location(QwError *error, const char *location);
QW_API void qw_error_set_remediation(QwError *error, const char *remediation);
QW_API void qw_error_set_flags(QwError *error, int recoverable, int partial);
/* Returns 1 when status is not QW_STATUS_OK. */
QW_API int qw_error_is_set(const QwError *error);

/* Category implied by a status; QW_CATEGORY_NONE for QW_STATUS_OK. */
QW_API QwErrorCategory qw_status_category(QwStatus status);
QW_API const char *qw_status_name(QwStatus status);
QW_API const char *qw_category_name(QwErrorCategory category);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_STATUS_H */
