/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2023 MuseScore Limited and others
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

#include "scorespagemodel.h"

#include <QString>

#include "actions/actiontypes.h"
#include "global/productpolicy.h"
#include "log.h"

using namespace mu::project;
using namespace muse::actions;

ScoresPageModel::ScoresPageModel(QObject* parent)
    : QObject(parent), muse::Contextable(muse::iocCtxForQmlObject(this))
{
}

bool ScoresPageModel::cloudAvailable() const
{
    return muse::cloudModuleEnabled() && museScoreComService() != nullptr;
}

void ScoresPageModel::createNewScore()
{
    dispatcher()->dispatch("file-new");
}

void ScoresPageModel::convertFileToScore()
{
    if (!cloudAvailable()) {
        return;
    }

    dispatcher()->dispatch("file-convert-to-score");
}

void ScoresPageModel::openOther()
{
    dispatcher()->dispatch("file-open");
}

void ScoresPageModel::openScore(const QString& scorePath, const QString& displayNameOverride)
{
    dispatcher()->dispatch("file-open", ActionData::make_arg2<QUrl, QString>(QUrl::fromLocalFile(scorePath), displayNameOverride));
}

void ScoresPageModel::revealInFileBrowser(const QString& scorePath)
{
    muse::Ret ret = interactive()->revealInFileBrowser(scorePath);
    if (!ret) {
        LOGE() << ret.toString();
    }
}

void ScoresPageModel::viewOnline(int scoreId)
{
    auto cloudService = museScoreComService();
    if (scoreId <= 0 || !cloudService) {
        return;
    }

    muse::RetVal<muse::cloud::ScoreInfo> scoreInfo = cloudService->downloadScoreInfo(scoreId);
    if (!scoreInfo.ret) {
        LOGE() << scoreInfo.ret.toString();
        return;
    }

    QUrl scoreUrl = QUrl::fromUserInput(scoreInfo.val.url);
    if (!scoreUrl.isValid() || scoreUrl.isEmpty()) {
        LOGE() << "Invalid score URL for cloud score" << scoreId << ":" << scoreInfo.val.url;
        return;
    }

    interactive()->openUrl(scoreUrl);
}

void ScoresPageModel::deleteScore(int scoreId, const QString& scoreName)
{
    auto scenario = deleteCloudScoreScenario();
    if (scoreId <= 0 || !scenario) {
        return;
    }

    scenario->deleteScore(scoreId, scoreName);
}

void ScoresPageModel::openScoreManager()
{
    auto cloudService = museScoreComService();
    if (!cloudService) {
        return;
    }

    interactive()->openUrl(cloudService->scoreManagerUrl());
}

int ScoresPageModel::tabIndex() const
{
    if (!cloudAvailable()) {
        return 0;
    }

    return configuration()->homeScoresPageTabIndex();
}

void ScoresPageModel::setTabIndex(int index)
{
    const int effectiveIndex = cloudAvailable() ? index : 0;
    if (effectiveIndex == tabIndex()) {
        return;
    }

    configuration()->setHomeScoresPageTabIndex(effectiveIndex);
    emit tabIndexChanged();
}

ScoresPageModel::ViewType ScoresPageModel::viewType() const
{
    return static_cast<ViewType>(configuration()->homeScoresPageViewType());
}

void ScoresPageModel::setViewType(ViewType type)
{
    if (viewType() == type) {
        return;
    }

    configuration()->setHomeScoresPageViewType(IProjectConfiguration::HomeScoresPageViewType(type));
    emit viewTypeChanged();
}
