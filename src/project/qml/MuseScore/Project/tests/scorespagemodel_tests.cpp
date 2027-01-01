/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MuseScore Limited and others
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 3 as
 * published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include <gmock/gmock.h>

#include <QUrl>

#include "project/qml/MuseScore/Project/internal/ScoresPage/scorespagemodel.h"

#include "global/tests/mocks/interactivemock.h"
#include "project/tests/mocks/projectconfigurationmock.h"

using namespace ::testing;
using namespace mu::project;
using namespace muse;

namespace mu::project {
class Project_ScoresPageModelTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_configuration = std::make_shared<NiceMock<ProjectConfigurationMock> >();
        m_interactive = std::make_shared<NiceMock<InteractiveMock> >();

        m_model.configuration.set(m_configuration);
        m_model.interactive.set(m_interactive);
        // Intentionally leave museScoreComService and deleteCloudScoreScenario unregistered.
    }

    ScoresPageModel m_model;
    std::shared_ptr<ProjectConfigurationMock> m_configuration;
    std::shared_ptr<InteractiveMock> m_interactive;
};
}

TEST_F(Project_ScoresPageModelTest, MissingCloudService_CloudUnavailableAndTabIndexClamped)
{
    ASSERT_EQ(m_model.museScoreComService(), nullptr);
    EXPECT_FALSE(m_model.cloudAvailable());
    EXPECT_EQ(m_model.tabIndex(), 0);

    EXPECT_CALL(*m_configuration, setHomeScoresPageTabIndex(_)).Times(0);
    m_model.setTabIndex(1);
    EXPECT_EQ(m_model.tabIndex(), 0);
}

TEST_F(Project_ScoresPageModelTest, MissingCloudService_OpenScoreManagerDoesNotCrashOrOpenUrl)
{
    ASSERT_EQ(m_model.museScoreComService(), nullptr);
    EXPECT_CALL(*m_interactive, openUrl(An<const QUrl&>())).Times(0);
    EXPECT_CALL(*m_interactive, openUrl(An<const std::string&>())).Times(0);

    m_model.openScoreManager();
}

TEST_F(Project_ScoresPageModelTest, MissingCloudService_ViewOnlineDeleteAndConvertDoNotCrash)
{
    ASSERT_EQ(m_model.museScoreComService(), nullptr);
    ASSERT_EQ(m_model.deleteCloudScoreScenario(), nullptr);
    EXPECT_CALL(*m_interactive, openUrl(An<const QUrl&>())).Times(0);
    EXPECT_CALL(*m_interactive, openUrl(An<const std::string&>())).Times(0);

    m_model.viewOnline(42);
    m_model.deleteScore(42, "Test Score");
    m_model.convertFileToScore();
}
