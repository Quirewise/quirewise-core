#include <stdio.h>
#include <string.h>

#include "quirewise/core/status.h"
#include "internal.h"

static void qw_copy_field(char *dst, size_t capacity, const char *src) {
    size_t length;
    if (capacity == 0) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    length = strlen(src);
    if (length >= capacity) {
        length = capacity - 1u;
    }
    memcpy(dst, src, length);
    dst[length] = '\0';
}

void qw_error_clear(QwError *error) {
    if (error == NULL) {
        return;
    }
    memset(error, 0, sizeof(*error));
    error->status = QW_STATUS_OK;
    error->category = QW_CATEGORY_NONE;
}

void qw_error_set(QwError *error, QwStatus status, const char *code,
                  const char *message) {
    if (error == NULL) {
        return;
    }
    qw_error_clear(error);
    error->status = status;
    error->category = qw_status_category(status);
    qw_copy_field(error->code, sizeof(error->code), code);
    qw_copy_field(error->message, sizeof(error->message), message);
}

void qw_error_set_location(QwError *error, const char *location) {
    if (error == NULL) {
        return;
    }
    qw_copy_field(error->location, sizeof(error->location), location);
}

void qw_error_set_remediation(QwError *error, const char *remediation) {
    if (error == NULL) {
        return;
    }
    qw_copy_field(error->remediation, sizeof(error->remediation), remediation);
}

void qw_error_set_flags(QwError *error, int recoverable, int partial) {
    if (error == NULL) {
        return;
    }
    error->recoverable = recoverable ? 1 : 0;
    error->partial = partial ? 1 : 0;
}

int qw_error_is_set(const QwError *error) {
    return error != NULL && error->status != QW_STATUS_OK;
}

QwErrorCategory qw_status_category(QwStatus status) {
    switch (status) {
    case QW_STATUS_OK:
        return QW_CATEGORY_NONE;
    case QW_STATUS_ERR_INVALID_ARGUMENT:
    case QW_STATUS_ERR_EMPTY:
        return QW_CATEGORY_INPUT;
    case QW_STATUS_ERR_FORMAT:
    case QW_STATUS_ERR_DECODE:
        return QW_CATEGORY_FORMAT;
    case QW_STATUS_ERR_UNSUPPORTED:
    case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
        return QW_CATEGORY_UNSUPPORTED;
    case QW_STATUS_ERR_RESOURCE_LIMIT:
    case QW_STATUS_ERR_CANCELLED:
        return QW_CATEGORY_RESOURCE;
    case QW_STATUS_ERR_IO:
        return QW_CATEGORY_IO;
    case QW_STATUS_ERR_SECURITY:
        return QW_CATEGORY_SECURITY;
    case QW_STATUS_ERR_OUT_OF_MEMORY:
    case QW_STATUS_ERR_INTERNAL:
    default:
        return QW_CATEGORY_INTERNAL;
    }
}

const char *qw_status_name(QwStatus status) {
    switch (status) {
    case QW_STATUS_OK:
        return "OK";
    case QW_STATUS_ERR_INVALID_ARGUMENT:
        return "INVALID_ARGUMENT";
    case QW_STATUS_ERR_OUT_OF_MEMORY:
        return "OUT_OF_MEMORY";
    case QW_STATUS_ERR_IO:
        return "IO";
    case QW_STATUS_ERR_FORMAT:
        return "FORMAT";
    case QW_STATUS_ERR_UNSUPPORTED:
        return "UNSUPPORTED";
    case QW_STATUS_ERR_DECODE:
        return "DECODE";
    case QW_STATUS_ERR_EMPTY:
        return "EMPTY";
    case QW_STATUS_ERR_EXTERNAL_DECODER_REQUIRED:
        return "EXTERNAL_DECODER_REQUIRED";
    case QW_STATUS_ERR_RESOURCE_LIMIT:
        return "RESOURCE_LIMIT";
    case QW_STATUS_ERR_CANCELLED:
        return "CANCELLED";
    case QW_STATUS_ERR_SECURITY:
        return "SECURITY";
    case QW_STATUS_ERR_INTERNAL:
        return "INTERNAL";
    default:
        return "UNKNOWN";
    }
}

const char *qw_category_name(QwErrorCategory category) {
    switch (category) {
    case QW_CATEGORY_NONE:
        return "none";
    case QW_CATEGORY_INPUT:
        return "input";
    case QW_CATEGORY_FORMAT:
        return "format";
    case QW_CATEGORY_UNSUPPORTED:
        return "unsupported";
    case QW_CATEGORY_RESOURCE:
        return "resource";
    case QW_CATEGORY_IO:
        return "io";
    case QW_CATEGORY_SECURITY:
        return "security";
    case QW_CATEGORY_INTERNAL:
        return "internal";
    default:
        return "unknown";
    }
}
