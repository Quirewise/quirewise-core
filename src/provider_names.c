/* Stable names for the vocabulary used by descriptors and generated docs. */

#include <stddef.h>

#include "quirewise/core/ir.h"
#include "quirewise/core/provider.h"
#include "quirewise/core/repair.h"
#include "internal.h"

const char *qw_tier_name(QwTier tier) {
    switch (tier) {
    case QW_TIER_T1:
        return "T1";
    case QW_TIER_T2:
        return "T2";
    case QW_TIER_T3:
        return "T3";
    default:
        return "unknown";
    }
}

const char *qw_quality_name(QwQuality quality) {
    switch (quality) {
    case QW_QUALITY_A:
        return "A";
    case QW_QUALITY_B:
        return "B";
    case QW_QUALITY_C:
        return "C";
    default:
        return "unknown";
    }
}

const char *qw_view_name(QwViewKind kind) {
    switch (kind) {
    case QW_VIEW_FLOW:
        return "flow";
    case QW_VIEW_FIXED:
        return "fixed";
    case QW_VIEW_PRESENTATION:
        return "presentation";
    case QW_VIEW_SHEET:
        return "sheet";
    default:
        return "unknown";
    }
}

const char *qw_feature_name(QwLossFeature feature) {
    switch (feature) {
    case QW_FEATURE_TEXT:
        return "text";
    case QW_FEATURE_LAYOUT:
        return "layout";
    case QW_FEATURE_STYLE:
        return "style";
    case QW_FEATURE_TABLE:
        return "table";
    case QW_FEATURE_IMAGE:
        return "image";
    case QW_FEATURE_LINK:
        return "link";
    case QW_FEATURE_FOOTNOTE:
        return "footnote";
    case QW_FEATURE_FORMULA:
        return "formula";
    case QW_FEATURE_METADATA:
        return "metadata";
    default:
        return "unknown";
    }
}

const char *qw_loss_severity_name(QwLossSeverity severity) {
    switch (severity) {
    case QW_LOSS_NONE:
        return "none";
    case QW_LOSS_COSMETIC:
        return "cosmetic";
    case QW_LOSS_STRUCTURAL:
        return "structural";
    case QW_LOSS_CONTENT:
        return "content";
    default:
        return "unknown";
    }
}

const char *qw_repair_level_name(QwRepairLevel level) {
    switch (level) {
    case QW_REPAIR_NONE:
        return "none";
    case QW_REPAIR_R1:
        return "R1";
    case QW_REPAIR_R2:
        return "R2";
    case QW_REPAIR_R3:
        return "R3";
    default:
        return "unknown";
    }
}

const char *qw_damage_name(QwDamageKind damage) {
    switch (damage) {
    case QW_DAMAGE_TRUNCATED:
        return "truncated";
    case QW_DAMAGE_STRUCTURE:
        return "structure";
    case QW_DAMAGE_LENGTH:
        return "length";
    case QW_DAMAGE_CONTENT:
        return "content";
    case QW_DAMAGE_ENCODING:
        return "encoding";
    case QW_DAMAGE_CONTAINER:
        return "container";
    default:
        return "unknown";
    }
}

const char *qw_block_kind_name(QwBlockKind kind) {
    switch (kind) {
    case QW_BLOCK_PARAGRAPH:
        return "paragraph";
    case QW_BLOCK_HEADING:
        return "heading";
    case QW_BLOCK_LIST:
        return "list";
    case QW_BLOCK_TABLE:
        return "table";
    case QW_BLOCK_FIGURE:
        return "figure";
    case QW_BLOCK_CAPTION:
        return "caption";
    case QW_BLOCK_QUOTE:
        return "quote";
    case QW_BLOCK_CODE:
        return "code";
    case QW_BLOCK_FOOTNOTE:
        return "footnote";
    case QW_BLOCK_HR:
        return "hr";
    case QW_BLOCK_PAGE_BREAK:
        return "page_break";
    default:
        return "unknown";
    }
}
