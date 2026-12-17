// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
#include <gtest/gtest.h>
#include "project/internal/projectautosaver.h"
#include "project/internal/projectconfiguration.h"

using namespace muse;
using namespace mu::project;

#ifdef _WIN32
static const io::path_t SCORES_DIR("C:/scores");
#else
static const io::path_t SCORES_DIR("/scores");
#endif

TEST(MeloScoreRecovery, AutosaveRestoresOriginalPathWithoutCreatingAnUncompressedFolder)
{
    ProjectAutoSaver autosaver(modularity::globalCtx());
    for (const auto* name : { "My score.meloscore", "Étude.v2.meloscore", "old.mscz" }) {
        const io::path_t path = SCORES_DIR.appendingComponent(String::fromUtf8(name));
        const auto recovery = autosaver.projectAutoSavePath(path);
        EXPECT_EQ(recovery, path.appendingSuffix("autosave"));
        EXPECT_EQ(autosaver.projectOriginalPath(recovery), path);
    }
}

TEST(MeloScoreRecovery, BackupKeepsNativeSuffixAndHasAnIndependentDirectory)
{
    ProjectConfiguration config(modularity::globalCtx());
    EXPECT_EQ(config.projectBackupPath(SCORES_DIR + "/Étude.v2.meloscore").toStdString(),
              SCORES_DIR.toStdString() + "/.melopresto-backup/.Étude.v2.meloscore~");
}
