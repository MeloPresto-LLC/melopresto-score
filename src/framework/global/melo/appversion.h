/*
 * SPDX-License-Identifier: GPL-3.0-only
 *
 * MeloPresto Score application version API. Every product version readout
 * derives from MELOPRESTO_VERSION through this interface.
 */
#ifndef MELO_GLOBAL_APPVERSION_H
#define MELO_GLOBAL_APPVERSION_H

#include "types/string.h"

namespace melo {
//! Product version from the single Score definition in MELOPRESTO_VERSION.
muse::String appVersion();

//! Product version with any configured suffix.
muse::String appVersionFull();

//! Git revision as text, never a 32-bit integer rendering.
muse::String appRevision();

//! Network identity derived from the product version.
muse::String userAgent();

//! Four-part Windows package version derived from the product version.
muse::String msixVersion();
}

#endif // MELO_GLOBAL_APPVERSION_H
