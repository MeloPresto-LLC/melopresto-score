/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore Studio
 * Music Composition & Notation
 *
 * Copyright (C) 2027 MeloPresto LLC and others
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
#pragma once

#include <QCoreApplication>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QString>
#include <QTranslator>

namespace muse::languages {
//! Shows the application's own display name wherever the inherited interface
//! text calls the application "MuseScore Studio". Source strings and translation
//! catalogues keep the inherited name; only the text handed to the UI changes.
//! References to the upstream product (attribution, and the version of
//! MuseScore Studio that wrote a file) are left as they are.
class AppNameTranslator : public QTranslator
{
public:
    enum class Mode {
        Catalogue, //!< a loaded .qm file
        Fallback   //!< untranslated source text; install before the catalogues
    };

    explicit AppNameTranslator(Mode mode = Mode::Catalogue, QObject* parent = nullptr)
        : QTranslator(parent), m_mode(mode) {}

    bool isEmpty() const override
    {
        return m_mode == Mode::Catalogue && QTranslator::isEmpty();
    }

    QString translate(const char* context, const char* sourceText, const char* disambiguation = nullptr,
                      int n = -1) const override
    {
        const QString translation = m_mode == Mode::Catalogue
                                    ? QTranslator::translate(context, sourceText, disambiguation, n)
                                    : QString();

        const QString source = QString::fromUtf8(sourceText);
        if (!namesThisApplication(source)) {
            return translation;
        }

        if (!translation.isEmpty()) {
            return withApplicationName(translation);
        }

        return m_mode == Mode::Fallback ? withApplicationName(source) : QString();
    }

    static bool namesThisApplication(const QString& source)
    {
        if (!source.contains(QLatin1String("MuseScore Studio"))) {
            return false;
        }

        static const char* const UPSTREAM_REFERENCES[] = {
            "Based on ",
            "newer version of MuseScore Studio",
            "different version of MuseScore Studio",
            "MuseScore Studio version",
            "MuseScore Studio revision",
        };

        for (const char* reference : UPSTREAM_REFERENCES) {
            if (source.contains(QLatin1String(reference))) {
                return false;
            }
        }

        return true;
    }

    static QString withApplicationName(QString text)
    {
        const QString name = QGuiApplication::applicationDisplayName();
        if (name.isEmpty()) {
            return text;
        }

        // Translations also write "Musescore studio", inflect either word, or drop "Studio".
        // Web addresses such as MuseScore.org are not the application's name.
        static const QRegularExpression inheritedName(
            QStringLiteral("Muse[Ss]cor[a-z]*+(?!\\.[a-z])(?:[ \\x{00a0}-]+[Ss]tudi[a-z\\x{00f3}]*)?"));

        return text.replace(inheritedName, name);
    }

private:
    Mode m_mode = Mode::Catalogue;
};
}
