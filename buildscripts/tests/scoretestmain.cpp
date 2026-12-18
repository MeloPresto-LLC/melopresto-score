// SPDX-License-Identifier: GPL-3.0-only

#include <cstdio>
#include <vector>
#include <gtest/gtest.h>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>

int scoreFrameworkTestMain(int argc, char** argv);

namespace {
constexpr auto OUTPUT_DIR = "MELOPRESTO_TEST_OUTPUT_DIR";

bool protectedDirectory(const QString& path)
{
    const QDir home(QDir::homePath());
    const QFileInfo dir(path);
    return dir == QFileInfo(home.path())
           || dir == QFileInfo(home.filePath("Developer/MeloPresto"))
           || dir == QFileInfo(home.filePath("Developer/MeloPresto/logs"));
}

int refuse(const QString& path)
{
    std::fprintf(stderr, "Score tests refused unsafe or unavailable directory '%s'. "
                 "Run from a build/temp directory. Set MELOPRESTO_TEST_OUTPUT_DIR "
                 "to a writable scratch directory to retain artifacts.\n", qPrintable(path));
    return 2;
}

// GoogleTest remembers the launch directory during static registration, so
// even relative XML/JSON report paths must be made absolute before InitGoogleMock.
QByteArray reportArgument(int argc, char** argv, const QDir& run)
{
    QString report = QString::fromStdString(GTEST_FLAG_GET(output));
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg.startsWith("--gtest_output=")) {
            report = arg.mid(sizeof("--gtest_output=") - 1);
        }
    }

    const QString format = report.section(':', 0, 0);
    if (format != "xml" && format != "json") {
        return "--gtest_output=";
    }
    QString name = QFileInfo(report.section(':', 1)).fileName();
    if (name.isEmpty() || name == "." || name == "..") {
        name = "test_detail." + format;
    }
    return ("--gtest_output=" + format + ":" + run.filePath(name)).toLocal8Bit();
}
}

int main(int argc, char** argv)
{
    const QString launch = QDir::currentPath();
    if (launch.isEmpty() || protectedDirectory(launch)) {
        return refuse(launch);
    }

    const QString configured = qEnvironmentVariable(OUTPUT_DIR);
    const QString root = QDir::cleanPath(configured.isEmpty() ? QDir::tempPath() : QFileInfo(configured).absoluteFilePath());
    // Check the nearest existing ancestor before mkpath, including symlinks.
    QString ancestor = root;
    while (!QFileInfo::exists(ancestor)) {
        const QString parent = QFileInfo(ancestor).absolutePath();
        if (parent == ancestor) {
            return refuse(root);
        }
        ancestor = parent;
    }
    if (protectedDirectory(ancestor) || !QDir().mkpath(root) || protectedDirectory(root)) {
        return refuse(root);
    }

    QTemporaryDir scratch(QDir(root).filePath("score-tests-XXXXXX"));
    if (!scratch.isValid() || !QDir::setCurrent(scratch.path())) {
        return refuse(root);
    }
    const QDir run = QDir::current();
    scratch.setAutoRemove(configured.isEmpty());
    if (!configured.isEmpty()) {
        std::fprintf(stderr, "Score test outputs: %s\n", qPrintable(run.path()));
    }

    // Isolate framework logs, settings and nested temporary files as well as
    // the relative filenames used for score save/reload and image comparisons.
    for (const char* key : { "HOME", "USERPROFILE", "CFFIXED_USER_HOME", "TMPDIR", "TEMP", "TMP",
                             "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_RUNTIME_DIR", "XDG_STATE_HOME" }) {
        if (!qputenv(key, run.path().toLocal8Bit())) {
            return refuse(run.path());
        }
    }
    QStandardPaths::setTestModeEnabled(true);
    for (const char* key : { "GTEST_SHARD_STATUS_FILE", "TEST_PREMATURE_EXIT_FILE" }) {
        if (qEnvironmentVariableIsSet(key) && !qputenv(key, run.filePath(key).toLocal8Bit())) {
            return refuse(run.path());
        }
    }

    // The last flag wins, including over output paths in --gtest_flagfile.
    QByteArray report = reportArgument(argc, argv, run);
    std::vector<char*> args(argv, argv + argc);
    args.push_back(report.data());
    args.push_back(nullptr);
    const int result = scoreFrameworkTestMain(argc + 1, args.data());
    QDir::setCurrent(launch);
    return result;
}
