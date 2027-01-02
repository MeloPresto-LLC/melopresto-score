/*
 * SPDX-License-Identifier: GPL-3.0-only
 */
#include <gtest/gtest.h>

#include "melo/appversion.h"
#include "global/internal/baseapplication.h"
#include "muse_framework_config.h"

using namespace muse;

TEST(Melo_AppVersion, MatchesSingleDefinition)
{
#ifdef MELO_SCORE_APP_VERSION
    EXPECT_EQ(melo::appVersion().toStdString(), std::string(MELO_SCORE_APP_VERSION));
    EXPECT_EQ(melo::appVersionFull().toStdString(), std::string(MELO_SCORE_APP_VERSION));
#else
    FAIL() << "MELO_SCORE_APP_VERSION must be generated from MELOPRESTO_VERSION";
#endif
}

TEST(Melo_AppVersion, ContainsNoUpstreamBaseVersion)
{
    EXPECT_FALSE(melo::appVersion().contains(u"4.7.8"));
    EXPECT_FALSE(melo::appVersionFull().contains(u"4.7.8"));
    EXPECT_FALSE(melo::userAgent().contains(u"4.7.8"));
    EXPECT_FALSE(melo::msixVersion().contains(u"4.7.8"));
}

TEST(Melo_AppVersion, RevisionIsText)
{
    const String revision = melo::appRevision();
    EXPECT_EQ(revision.toStdString(), BaseApplication::appRevision().toStdString());
#ifdef MUSE_APP_REVISION
    EXPECT_EQ(revision.toStdString(), std::string(MUSE_APP_REVISION));
#endif
    EXPECT_FALSE(revision.contains(u"4.7.8"));
}

TEST(Melo_AppVersion, UserAgentAndMsixDeriveFromProductVersion)
{
    EXPECT_EQ(melo::userAgent().toStdString(), (String(u"MeloPrestoScore/") + melo::appVersion()).toStdString());
    EXPECT_EQ(melo::msixVersion().toStdString(), (melo::appVersion() + u".0").toStdString());
}

TEST(Melo_AppVersion, UpstreamBaseStaysSeparateFromProductVersion)
{
#ifdef MUSE_UPSTREAM_BASE_VERSION
    EXPECT_EQ(BaseApplication::appVersion().toString().toStdString(), std::string(MUSE_UPSTREAM_BASE_VERSION));
    EXPECT_NE(melo::appVersion().toStdString(), BaseApplication::appVersion().toString().toStdString());
#endif
}
