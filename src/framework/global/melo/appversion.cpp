/*
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include "appversion.h"

#include "muse_framework_config.h"

using namespace muse;

namespace melo {
namespace {
String configuredProductVersion()
{
#ifdef MELO_SCORE_APP_VERSION
    return String::fromAscii(MELO_SCORE_APP_VERSION);
#else
    return String(u"0.0.0");
#endif
}
}

String appVersion()
{
    return configuredProductVersion();
}

String appVersionFull()
{
    String version = configuredProductVersion();
#ifdef MUSE_APP_VERSION_LABEL
    const String label = String::fromAscii(MUSE_APP_VERSION_LABEL);
    if (!label.isEmpty()) {
        version += u"-" + label;
    }
#endif
    return version;
}

String appRevision()
{
#ifdef MUSE_APP_REVISION
    return String::fromAscii(MUSE_APP_REVISION);
#else
    return String();
#endif
}

String userAgent()
{
    return String(u"MeloPrestoScore/") + configuredProductVersion();
}

String msixVersion()
{
#ifdef MELO_SCORE_MSIX_VERSION
    return String::fromAscii(MELO_SCORE_MSIX_VERSION);
#else
    return configuredProductVersion() + u".0";
#endif
}
}
