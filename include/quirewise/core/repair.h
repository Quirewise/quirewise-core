#ifndef QUIREWISE_CORE_REPAIR_H
#define QUIREWISE_CORE_REPAIR_H

/*
 * Repair model (V0.4_PLAN.md §6.4, §11).
 *
 * Repair is not a fourth public verb: it is a mode of the read path. The caller
 * asks for a level in QwReadOptions; the provider recovers what it can, records
 * every action in the report, and never fabricates content.
 */

#include "quirewise/core/base.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwRepairLevel {
    QW_REPAIR_NONE = 0,
    QW_REPAIR_R1 = 1,  /* rebuild structure (indexes, directories, record tables) */
    QW_REPAIR_R2 = 2,  /* salvage content (pages, text, images, resources) */
    QW_REPAIR_R3 = 3   /* deep rebuild (missing objects, stream lengths, xref) */
} QwRepairLevel;

#define QW_REPAIR_MASK(level) (((uint32_t)1) << (uint32_t)(level))
#define QW_REPAIR_MASK_R1 (QW_REPAIR_MASK(QW_REPAIR_R1))
#define QW_REPAIR_MASK_R2 (QW_REPAIR_MASK(QW_REPAIR_R2))
#define QW_REPAIR_MASK_R3 (QW_REPAIR_MASK(QW_REPAIR_R3))

typedef enum QwDamageKind {
    QW_DAMAGE_TRUNCATED = 0,   /* head, tail or middle truncation */
    QW_DAMAGE_STRUCTURE = 1,   /* xref, central directory, record table, XML, OLE */
    QW_DAMAGE_LENGTH = 2,      /* wrong lengths or offsets */
    QW_DAMAGE_CONTENT = 3,     /* damaged streams, embedded objects, images, fonts */
    QW_DAMAGE_ENCODING = 4,    /* codepage or BOM problems */
    QW_DAMAGE_CONTAINER = 5    /* missing or misordered container entries */
} QwDamageKind;

/* One recovery action. `detail` is human readable and owns its bytes. */
typedef struct QwRepairAction {
    QwRepairLevel level;
    QwDamageKind damage;
    const char *code;      /* stable token, e.g. "pdf/rebuild_xref" */
    const char *detail;
    double confidence;     /* 0..1 */
    int has_confidence;
} QwRepairAction;

QW_API const char *qw_repair_level_name(QwRepairLevel level);
QW_API const char *qw_damage_name(QwDamageKind damage);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_REPAIR_H */
