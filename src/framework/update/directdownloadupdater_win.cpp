// SPDX-License-Identifier: GPL-3.0-only

#include "directdownloadupdater.h"

#include <winsparkle.h>

#include "direct_download_update_config.h"

namespace muse::update {
void initDirectDownloadUpdater()
{
    win_sparkle_set_appcast_url(MELO_DIRECT_DOWNLOAD_APPCAST_URL);
    win_sparkle_set_eddsa_public_key(MELO_DIRECT_DOWNLOAD_PUBLIC_KEY);
    win_sparkle_set_automatic_check_for_updates(1);
    win_sparkle_init();
}

void checkForDirectDownloadUpdates()
{
    win_sparkle_check_update_with_ui();
}
}
