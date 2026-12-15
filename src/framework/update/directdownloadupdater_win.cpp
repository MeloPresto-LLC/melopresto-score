// SPDX-License-Identifier: GPL-3.0-only

#include "directdownloadupdater.h"

#include <cstdlib>

#include <winsparkle.h>

#include "direct_download_update_config.h"

namespace muse::update {
void initDirectDownloadUpdater()
{
    win_sparkle_set_appcast_url(MELO_DIRECT_DOWNLOAD_APPCAST_URL);
    win_sparkle_set_eddsa_public_key(MELO_DIRECT_DOWNLOAD_PUBLIC_KEY);
    // WinSparkle persists the user's automatic-check choice in its registry
    // settings. Do not force that choice on startup.
    win_sparkle_init();
    std::atexit(win_sparkle_cleanup);
}

void checkForDirectDownloadUpdates()
{
    win_sparkle_check_update_with_ui();
}
}
