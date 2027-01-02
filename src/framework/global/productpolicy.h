// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-CLA-applies
#pragma once

#include "muse_framework_config.h"

namespace muse {
// The privacy policy of the application that users install. Every privacy-policy link opens it.
inline constexpr const char* PRIVACY_POLICY_URL = "https://www.melopresto.com/privacy/";

// Upstream behavior is the fallback when the downstream suppression option is absent.
inline constexpr bool productPromotionsEnabled()
{
#ifdef MELO_SCORE_SUPPRESS_UPSTREAM_PROMOTIONS
    return false;
#else
    return true;
#endif
}

inline constexpr bool cloudModuleEnabled()
{
#ifdef MUSE_MODULE_CLOUD
    return true;
#else
    return false;
#endif
}
}
