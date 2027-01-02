/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-CLA-applies
 *
 * MuseScore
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
#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/qqmlextensionplugin.h>
#include <QThread>

Q_IMPORT_QML_PLUGIN(Muse_UiComponents_LegacyTreeViewPlugin)
Q_IMPORT_QML_PLUGIN(Muse_UiComponentsPlugin)

namespace {
QQmlEngine* sharedEngine()
{
    static QQmlEngine* engine = nullptr;
    if (!engine) {
        engine = new QQmlEngine;
        engine->addImportPath(QStringLiteral("qrc:/qt/qml"));
        QQmlComponent warmup(engine);
        warmup.setData(
            QByteArray("import QtQuick; import Muse.UiComponents.LegacyTreeView; QtObject {}"),
            QUrl());
        if (warmup.status() != QQmlComponent::Ready) {
            qFatal("LegacyTreeView QML import failed: %s", qPrintable(warmup.errorString()));
        }
    }
    return engine;
}
}

TEST(BasicTableViewColumnsTest, legacy_tree_view_registers_table_view_columns)
{
    QQmlComponent component(sharedEngine());
    component.setData(QByteArray(R"QML(
        import QtQuick
        import Muse.UiComponents.LegacyTreeView as L

        L.LegacyTreeView {
            id: view
            width: 240
            height: 120

            model: ListModel {
                ListElement { name: "alpha" }
                ListElement { name: "beta" }
            }

            L.TableViewColumn { role: "name"; title: "Name"; width: 100 }
            L.TableViewColumn { role: "name"; title: "Name again"; width: 80 }
        }
    )QML"),
                        QUrl());

    ASSERT_EQ(component.status(), QQmlComponent::Ready) << component.errorString().toStdString();

    QObject* root = component.create();
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();

    const QVariant columnCount = root->property("columnCount");
    ASSERT_TRUE(columnCount.isValid());
    EXPECT_EQ(columnCount.toInt(), 2);

    QQmlEngine::setObjectOwnership(root, QQmlEngine::CppOwnership);

    QVariant columnVariant;
    const bool invoked = QMetaObject::invokeMethod(
        root,
        "getColumn",
        Qt::DirectConnection,
        Q_RETURN_ARG(QVariant, columnVariant),
        Q_ARG(int, 0));
    ASSERT_TRUE(invoked);
    EXPECT_TRUE(columnVariant.isValid());

    QObject* columnObject = qvariant_cast<QObject*>(columnVariant);
    ASSERT_NE(columnObject, nullptr);
    EXPECT_EQ(columnObject->property("title").toString(), QStringLiteral("Name"));
}

TEST(BasicTableViewColumnsTest, insert_column_updates_column_count)
{
    QQmlComponent component(sharedEngine());
    component.setData(QByteArray(R"QML(
        import QtQuick
        import Muse.UiComponents.LegacyTreeView as L

        L.BasicTableView {
            id: view
            width: 200
            height: 100
            __viewTypeName: "TableView"

            Component.onCompleted: {
                insertColumn(0, tableColumnComponent.createObject(view))
            }

            Component {
                id: tableColumnComponent
                L.TableViewColumn { role: "name"; title: "Dyn"; width: 60 }
            }
        }
    )QML"),
                        QUrl());

    ASSERT_EQ(component.status(), QQmlComponent::Ready) << component.errorString().toStdString();

    QObject* root = component.create();
    ASSERT_NE(root, nullptr) << component.errorString().toStdString();
    QCoreApplication::processEvents();
    QThread::msleep(50);
    QCoreApplication::processEvents();

    EXPECT_EQ(root->property("columnCount").toInt(), 1);
}