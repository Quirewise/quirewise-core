#ifndef QUIREWISE_CORE_REPORT_H
#define QUIREWISE_CORE_REPORT_H

/*
 * Read/write report (V0.4_PLAN.md §6.1, §6.5, §11.4).
 *
 * A report accumulates the error, warnings, losses, repair actions and metrics
 * produced by one operation. Providers never print, never abort and never
 * guess: everything they want the caller to know goes into the report.
 *
 * When a report is passed to qw_read, the core copies its warnings and losses
 * into the finished document so the serialized document and the report agree.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/core/ir.h"
#include "quirewise/core/repair.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

QW_API QwReport *qw_report_create(void);
QW_API void qw_report_destroy(QwReport *report);
QW_API void qw_report_reset(QwReport *report);

/* Error. Setting an error leaves earlier warnings and losses in place. */
QW_API void qw_report_set_error(QwReport *report, const QwError *error);
QW_API QwStatus qw_report_add_error(QwReport *report, QwStatus status,
                               const char *code, const char *message);
QW_API const QwError *qw_report_error(const QwReport *report);
QW_API int qw_report_failed(const QwReport *report);

/* Warnings. */
QW_API QwStatus qw_report_add_warning(QwReport *report, const char *code,
                                 const char *message, const char *location);
QW_API size_t qw_report_warning_count(const QwReport *report);
QW_API const QwWarning *qw_report_warning(const QwReport *report, size_t index);

/* Losses. */
QW_API QwStatus qw_report_add_loss(QwReport *report, QwLossFeature feature,
                              QwLossSeverity severity, const char *detail);
QW_API size_t qw_report_loss_count(const QwReport *report);
QW_API const QwLoss *qw_report_loss(const QwReport *report, size_t index);
/* Highest severity recorded for a feature, QW_LOSS_NONE when absent. */
QW_API QwLossSeverity qw_report_loss_severity(const QwReport *report,
                                              QwLossFeature feature);

/* Repair actions (only meaningful for reads that requested a repair level). */
QW_API QwStatus qw_report_add_repair_action(QwReport *report, QwRepairLevel level,
                                       QwDamageKind damage, const char *code,
                                       const char *detail, double confidence,
                                       int has_confidence);
QW_API size_t qw_report_repair_action_count(const QwReport *report);
QW_API const QwRepairAction *qw_report_repair_action(const QwReport *report,
                                                     size_t index);

/* Metrics. qw_report_metrics returns a mutable counter set for the operation. */
QW_API QwMetrics *qw_report_metrics(QwReport *report);
QW_API void qw_report_get_metrics(const QwReport *report, QwMetrics *metrics);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_REPORT_H */
