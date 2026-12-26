/*
 * SPDX-License-Identifier: GPL-3.0-only
 * MuseScore-Studio-CLA-applies
 *
 * MuseScore
 * Music Composition & Notation
 *
 * Copyright (C) 2026 MeloPresto LLC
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

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

namespace muse::testing {
//! Confines the files a test executable writes by relative path to a directory
//! of its own. Tests may only be started from inside the build tree or the
//! system temporary directory, so that a run from a home or project directory
//! fails instead of leaving files there.
//! MELO_TEST_OUTPUT_DIR overrides where the per-run directories are created;
//! they are then always kept.
class OutputDir
{
public:
    //! Exits the process if the current directory is not an expected one.
    static void requireExpectedWorkingDirectory()
    {
        const QString cwd = QDir::currentPath();
        if (isInside(cwd, QString::fromUtf8(MUSE_TEST_BUILD_ROOT)) || isInside(cwd, QDir::tempPath())) {
            return;
        }

        std::fprintf(stderr, "Refusing to run tests from %s\nStart them with ctest, or from inside %s or %s\n",
                     qPrintable(cwd), MUSE_TEST_BUILD_ROOT, qPrintable(QDir::tempPath()));
        std::exit(2);
    }

    //! Creates the per-run directory and makes it the current directory.
    void enter()
    {
        m_originalPath = QDir::currentPath();

        QString base = qEnvironmentVariable("MELO_TEST_OUTPUT_DIR");
        m_keepAlways = !base.isEmpty();
        base = m_keepAlways ? QDir(base).absolutePath() : QDir::tempPath();
        QDir().mkpath(base);

        // A re-executed child (threadsafe death test) shares its parent's directory.
        // Any other value of the variable is ignored.
        const QString inherited = qEnvironmentVariable("MELO_TEST_RUN_DIR");
        if (isRunDir(inherited, base) && QDir::setCurrent(inherited)) {
            return;
        }

        QTemporaryDir dir(base + "/melo-test-XXXXXX");
        if (!dir.isValid() || !QDir::setCurrent(dir.path())) {
            std::fprintf(stderr, "Cannot create a test output directory in %s\n", qPrintable(base));
            dir.remove(); // std::exit() does not run the destructor
            std::exit(2);
        }
        dir.setAutoRemove(false);

        m_runPath = dir.path();
        qputenv("MELO_TEST_RUN_DIR", m_runPath.toUtf8());
    }

    //! Removes the directory after a successful run and keeps it otherwise.
    void leave(int exitCode)
    {
        QDir::setCurrent(m_originalPath);
        if (m_runPath.isEmpty()) {
            return;
        }

        if (exitCode == 0 && !m_keepAlways) {
            QDir(m_runPath).removeRecursively();
        } else {
            std::fprintf(stderr, "Test output kept in %s\n", qPrintable(m_runPath));
        }
    }

private:
    //! Whether path is a per-run directory created directly in base.
    static bool isRunDir(const QString& path, const QString& base)
    {
        namespace fs = std::filesystem;
        const QFileInfo info(path);
        if (path.isEmpty() || !info.fileName().startsWith("melo-test-")) {
            return false;
        }

        std::error_code error;
        return fs::equivalent(fs::path(info.absolutePath().toStdU16String()), fs::path(base.toStdU16String()), error);
    }

    static bool isInside(const QString& path, const QString& root)
    {
        namespace fs = std::filesystem;
        const fs::path target(root.toStdU16String());
        fs::path current(path.toStdU16String());
        while (true) {
            std::error_code error;
            if (fs::equivalent(current, target, error)) {
                return true;
            }
            if (current == current.parent_path()) {
                return false;
            }
            current = current.parent_path();
        }
    }

    QString m_originalPath;
    QString m_runPath;
    bool m_keepAlways = false;
};
}
