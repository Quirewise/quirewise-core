#ifndef QUIREWISE_CORE_CORE_H
#define QUIREWISE_CORE_CORE_H

/*
 * Umbrella header for Quirewise::Core (v0.4 contract).
 *
 * The core is format agnostic: it provides the IR, safe I/O, the provider
 * registry, the error taxonomy, loss accounting, metrics and the three public
 * verbs. Providers depend on the core; the core depends on nothing but C11 and
 * the operating system.
 */

#include "quirewise/core/api.h"
#include "quirewise/core/base.h"
#include "quirewise/core/flate.h"
#include "quirewise/core/xml.h"
#include "quirewise/core/zip.h"
#include "quirewise/core/zip_write.h"
#include "quirewise/core/io.h"
#include "quirewise/core/ir.h"
#include "quirewise/core/layout.h"
#include "quirewise/core/provider.h"
#include "quirewise/core/registry.h"
#include "quirewise/core/repair.h"
#include "quirewise/core/report.h"
#include "quirewise/core/serialize.h"
#include "quirewise/types/status.h"

#endif /* QUIREWISE_CORE_CORE_H */
