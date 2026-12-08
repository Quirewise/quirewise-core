#include <string.h>

#include "quirewise/core/report.h"
#include "internal.h"

QwReport *qw_report_create(void) {
    QwReport *report = (QwReport *)calloc(1, sizeof(QwReport));
    if (report == NULL) {
        return NULL;
    }
    report->arena = qw_arena_create(1024);
    if (report->arena == NULL) {
        free(report);
        return NULL;
    }
    qw_error_clear(&report->error);
    qw_metrics_init(&report->metrics);
    return report;
}

void qw_report_destroy(QwReport *report) {
    if (report == NULL) {
        return;
    }
    qw_arena_destroy(report->arena);
    free(report);
}

void qw_report_reset(QwReport *report) {
    if (report == NULL) {
        return;
    }
    qw_arena_destroy(report->arena);
    report->arena = qw_arena_create(1024);
    qw_error_clear(&report->error);
    report->warnings.items = NULL;
    report->warnings.count = 0;
    report->warnings.capacity = 0;
    report->losses.items = NULL;
    report->losses.count = 0;
    report->losses.capacity = 0;
    report->actions.items = NULL;
    report->actions.count = 0;
    report->actions.capacity = 0;
    qw_metrics_init(&report->metrics);
}

void qw_report_set_error(QwReport *report, const QwError *error) {
    if (report == NULL || error == NULL) {
        return;
    }
    report->error = *error;
    if (report->error.status == QW_STATUS_OK) {
        report->error.category = QW_CATEGORY_NONE;
    }
    if (report->error.status == QW_STATUS_OK) {
        memcpy(report->error.code, error->code, sizeof(error->code));
    }
}

QwStatus qw_report_add_error(QwReport *report, QwStatus status, const char *code,
                        const char *message) {
    if (report == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    qw_error_set(&report->error, status, code, message);
    return (int)status;
}

const QwError *qw_report_error(const QwReport *report) {
    return report == NULL ? NULL : &report->error;
}

int qw_report_failed(const QwReport *report) {
    return report != NULL && report->error.status != QW_STATUS_OK;
}

QwStatus qw_report_add_warning(QwReport *report, const char *code,
                          const char *message, const char *location) {
    QwWarning *warning;
    if (report == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_grow_array(report->arena, (void **)&report->warnings.items,
                      &report->warnings.capacity, sizeof(QwWarning),
                      report->warnings.count + 1u) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    warning = &report->warnings.items[report->warnings.count++];
    memset(warning, 0, sizeof(*warning));
    warning->code = qw_arena_strdup(report->arena, code);
    warning->message = qw_arena_strdup(report->arena, message);
    warning->location = qw_arena_strdup(report->arena, location);
    report->metrics.warnings++;
    return QW_STATUS_OK;
}

size_t qw_report_warning_count(const QwReport *report) {
    return report == NULL ? 0 : report->warnings.count;
}

const QwWarning *qw_report_warning(const QwReport *report, size_t index) {
    if (report == NULL || index >= report->warnings.count) {
        return NULL;
    }
    return &report->warnings.items[index];
}

QwStatus qw_report_add_loss(QwReport *report, QwLossFeature feature,
                       QwLossSeverity severity, const char *detail) {
    QwLoss *loss;
    if (report == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_grow_array(report->arena, (void **)&report->losses.items,
                      &report->losses.capacity, sizeof(QwLoss),
                      report->losses.count + 1u) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    loss = &report->losses.items[report->losses.count++];
    memset(loss, 0, sizeof(*loss));
    loss->feature = feature;
    loss->severity = severity;
    loss->detail = qw_arena_strdup(report->arena, detail);
    report->metrics.losses++;
    return QW_STATUS_OK;
}

size_t qw_report_loss_count(const QwReport *report) {
    return report == NULL ? 0 : report->losses.count;
}

const QwLoss *qw_report_loss(const QwReport *report, size_t index) {
    if (report == NULL || index >= report->losses.count) {
        return NULL;
    }
    return &report->losses.items[index];
}

QwLossSeverity qw_report_loss_severity(const QwReport *report,
                                       QwLossFeature feature) {
    QwLossSeverity highest = QW_LOSS_NONE;
    size_t i;
    if (report == NULL) {
        return QW_LOSS_NONE;
    }
    for (i = 0; i < report->losses.count; i++) {
        if (report->losses.items[i].feature == feature &&
            report->losses.items[i].severity > highest) {
            highest = report->losses.items[i].severity;
        }
    }
    return highest;
}

QwStatus qw_report_add_repair_action(QwReport *report, QwRepairLevel level,
                                QwDamageKind damage, const char *code,
                                const char *detail, double confidence,
                                int has_confidence) {
    QwRepairAction *action;
    if (report == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_grow_array(report->arena, (void **)&report->actions.items,
                      &report->actions.capacity, sizeof(QwRepairAction),
                      report->actions.count + 1u) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    action = &report->actions.items[report->actions.count++];
    memset(action, 0, sizeof(*action));
    action->level = level;
    action->damage = damage;
    action->code = qw_arena_strdup(report->arena, code);
    action->detail = qw_arena_strdup(report->arena, detail);
    action->confidence = confidence;
    action->has_confidence = has_confidence ? 1 : 0;
    return QW_STATUS_OK;
}

size_t qw_report_repair_action_count(const QwReport *report) {
    return report == NULL ? 0 : report->actions.count;
}

const QwRepairAction *qw_report_repair_action(const QwReport *report,
                                              size_t index) {
    if (report == NULL || index >= report->actions.count) {
        return NULL;
    }
    return &report->actions.items[index];
}

QwMetrics *qw_report_metrics(QwReport *report) {
    return report == NULL ? NULL : &report->metrics;
}

void qw_report_get_metrics(const QwReport *report, QwMetrics *metrics) {
    if (metrics == NULL) {
        return;
    }
    if (report == NULL) {
        qw_metrics_init(metrics);
        return;
    }
    *metrics = report->metrics;
}
