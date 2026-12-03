// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "updatemanager.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>
#include <cstring>

class ReleaseReply final : public QNetworkReply
{
public:
    ReleaseReply(const QNetworkRequest &request, QByteArray body,
                 NetworkError error, QObject *parent)
        : QNetworkReply(parent), m_body(std::move(body))
    {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
        if (error != NoError)
            setError(error, QStringLiteral("Release server unavailable"));
        QTimer::singleShot(0, this, [this] {
            setFinished(true);
            emit finished();
        });
    }

    void abort() override {}
    qint64 bytesAvailable() const override
    {
        return m_body.size() + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char *data, qint64 maxSize) override
    {
        const qint64 size = qMin(maxSize, qint64(m_body.size()));
        if (!size)
            return -1;
        std::memcpy(data, m_body.constData(), size);
        m_body.remove(0, size);
        return size;
    }

private:
    QByteArray m_body;
};

// Answers the GitHub release endpoint with a canned body or error.
class ReleaseNetwork final : public QNetworkAccessManager
{
public:
    QByteArray body;
    QNetworkReply::NetworkError error = QNetworkReply::NoError;
    QList<QNetworkRequest> requests;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request,
                                 QIODevice *) override
    {
        requests.append(request);
        return new ReleaseReply(request, body, error, this);
    }
};

namespace {

QByteArray githubRelease(const QString &version)
{
    return QString::fromUtf8(R"({"tag_name":"v%1","body":"GitHub release notes","draft":false,"prerelease":false,"assets":[{"name":"ProjectNotesRemoteHost-%1-Windows-x64-Setup.exe","browser_download_url":"https://github.com/kestermckinney/ProjectNotes/releases/download/v%1/ProjectNotesRemoteHost-%1-Windows-x64-Setup.exe"},{"name":"ProjectNotes-%1-Windows-x64-Setup.exe","browser_download_url":"https://github.com/kestermckinney/ProjectNotes/releases/download/v%1/ProjectNotes-%1-Windows-x64-Setup.exe"},{"name":"ProjectNotes-%1-macOS.zip","browser_download_url":"https://github.com/kestermckinney/ProjectNotes/releases/download/v%1/ProjectNotes-%1-macOS.zip"}]})")
        .arg(version).toUtf8();
}

} // namespace

class UpdateManagerTest final : public QObject
{
    Q_OBJECT

private slots:
    void installerLinks()
    {
        const QString windows = QStringLiteral("ProjectNotes-Windows-x64-Setup.exe");
        const QString mac = QStringLiteral("ProjectNotes-macOS.zip");
        const QString windowsUrl = QStringLiteral("https://github.com/release/ProjectNotes-Windows-x64-Setup.exe");
        const QString backing = QStringLiteral("https://github.com/packages/opaque");
        QJsonArray links{
            QJsonObject{{"name", "source.zip"}, {"url", backing}},
            QJsonObject{{"name", windows}, {"url", windowsUrl}},
            QJsonObject{{"name", "ProjectNotes-macOS.dmg"}, {"url", backing}},
            QJsonObject{{"name", mac}, {"url", backing}}
        };
        QCOMPARE(UpdateManager::selectInstallerLink(links, "ProjectNotes-", "-Windows-x64-Setup.exe"), windowsUrl);
        QCOMPARE(UpdateManager::selectInstallerLink(links, "macOS", ".zip"), backing);

        // Names are matched without regard to case.
        links = QJsonArray{QJsonObject{{"name", windows.toUpper()}, {"url", backing}}};
        QCOMPARE(UpdateManager::selectInstallerLink(links, "ProjectNotes-", "-Windows-x64-Setup.exe"), backing);

        // A descriptive name falls back to the file name in the URL, and the
        // Remote Host installer that precedes the desktop one is not selected.
        links = QJsonArray{
            QJsonObject{{"name", "Project Notes Remote Host 6.4.1 Windows x64 Installer"},
                        {"url", "https://github.com/releases/ProjectNotesRemoteHost-6.4.1-Windows-x64-Setup.exe"}},
            QJsonObject{{"name", "Project Notes 6.4.1 Windows x64 Installer"},
                        {"url", "https://github.com/releases/ProjectNotes-6%2E4%2E1-Windows-x64-Setup%2Eexe"}}
        };
        QCOMPARE(UpdateManager::selectInstallerLink(links, "ProjectNotes-", "-Windows-x64-Setup.exe"),
                 QStringLiteral("https://github.com/releases/ProjectNotes-6%2E4%2E1-Windows-x64-Setup%2Eexe"));

        // Missing/unsafe URLs do not hide a subsequent valid installer link.
        links = QJsonArray{
            QJsonObject{{"name", windows}},
            QJsonObject{{"name", windows}, {"url", "file:///tmp/setup.exe"}},
            QJsonObject{{"name", windows}, {"url", "http://example.com/setup.exe"}},
            QJsonObject{{"name", windows}, {"url", "/relative/setup.exe"}},
            QJsonObject{{"name", windows}, {"url", backing}}
        };
        QCOMPARE(UpdateManager::selectInstallerLink(links, "ProjectNotes-", "-Windows-x64-Setup.exe"), backing);
        QVERIFY(UpdateManager::selectInstallerLink(links, "macOS", ".zip").isEmpty());
        QVERIFY(UpdateManager::selectInstallerLink({}, "ProjectNotes-", "-Windows-x64-Setup.exe").isEmpty());
    }

    void releaseResponses_data()
    {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<bool>("error");
        QTest::addColumn<QString>("result");

        const QByteArray none;
        const QByteArray current = QJsonDocument(QJsonObject{
            {"tag_name", "v" + UpdateManager::currentVersion()}}).toJson();

        QTest::newRow("available") << githubRelease("999.0.0") << false << "available";
        QTest::newRow("current") << current << false << "current";
        QTest::newRow("older") << QByteArray(R"({"tag_name":"v1.0.0"})") << false << "current";
        QTest::newRow("prerelease")
            << QByteArray(R"({"tag_name":"v999.0.0","prerelease":true})") << false << "current";
        QTest::newRow("draft") << QByteArray(R"({"tag_name":"v999.0.0","draft":true})") << false << "current";
        QTest::newRow("invalid-json") << QByteArray("not JSON") << false << "failed";
        QTest::newRow("array-response") << QByteArray("[]") << false << "failed";
        QTest::newRow("missing-version") << QByteArray("{}") << false << "failed";
        QTest::newRow("prerelease-tag") << QByteArray(R"({"tag_name":"v999.0.0-rc1"})") << false << "failed";
        QTest::newRow("missing-installer")
            << QByteArray(R"({"tag_name":"v999.0.0","assets":[]})") << false << "no-installer";
        QTest::newRow("server-error") << none << true << "failed";
    }

    void releaseResponses()
    {
        QFETCH(QByteArray, body);
        QFETCH(bool, error);
        QFETCH(QString, result);
        UpdateManager updater;
        delete updater.m_network;
        auto *network = new ReleaseNetwork;
        network->setParent(&updater);
        network->body = body;
        network->error = error ? QNetworkReply::ServiceUnavailableError : QNetworkReply::NoError;
        updater.m_network = network;
        QSignalSpy available(&updater, &UpdateManager::updateAvailable);
        QSignalSpy current(&updater, &UpdateManager::upToDate);
        QSignalSpy failed(&updater, &UpdateManager::checkFailed);
        QSignalSpy moveRemote(&updater, &UpdateManager::linuxRepositoryChangeNeeded);
        updater.checkForUpdates(true);
        updater.checkForUpdates(true); // Coalesce concurrent checks.
        QTRY_COMPARE(available.size() + current.size() + failed.size() + moveRemote.size(), 1);
        QTest::qWait(10);
        QCOMPARE(available.size() + current.size() + failed.size() + moveRemote.size(), 1);

        QCOMPARE(network->requests.size(), 1);
        const QNetworkRequest github = network->requests.first();
        QCOMPARE(github.url().toString(),
                 QStringLiteral("https://api.github.com/repos/kestermckinney/ProjectNotes/releases/latest"));
        QCOMPARE(github.rawHeader("Accept"), QByteArray("application/vnd.github+json"));
        QCOMPARE(github.rawHeader("X-GitHub-Api-Version"), QByteArray("2022-11-28"));
        QVERIFY(!github.hasRawHeader("Authorization"));

#if defined(Q_OS_LINUX)
        // Flatpak owns updates on Linux, so a newer release is reported, not
        // offered, and the user is reminded to check the Flatpak remote.
        if (result == "available" || result == "no-installer")
        {
            QCOMPARE(moveRemote.size(), 1);
            QVERIFY(moveRemote.at(0).at(0).toString().startsWith(QStringLiteral("999.")));
            QCOMPARE(moveRemote.at(0).at(1).toUrl(), QUrl(UpdateManager::linuxInstallInstructionsUrl()));
            QCOMPARE(moveRemote.at(0).at(1).toUrl().host(), QStringLiteral("www.projectnotespro.com"));
            return;
        }
#else
        if (result == "no-installer")
            result = QStringLiteral("failed");
#endif
        QCOMPARE(moveRemote.size(), 0); // Linux only
        if (result == "available")
        {
            QCOMPARE(available.size(), 1);
            QCOMPARE(available.at(0).at(1).toString(), QStringLiteral("GitHub release notes"));
            const QUrl url = available.at(0).at(2).toUrl();
            QCOMPARE(url.host(), QStringLiteral("github.com"));
#if defined(Q_OS_WIN)
            QVERIFY(url.path().endsWith("-Windows-x64-Setup.exe"));
#elif defined(Q_OS_MACOS)
            QVERIFY(url.path().endsWith("macOS.zip"));
#endif
        }
        else if (result == "current")
            QCOMPARE(current.size(), 1);
        else
        {
            QCOMPARE(failed.size(), 1);
            QVERIFY(!failed.at(0).at(0).toString().isEmpty());
        }
    }
};

QTEST_MAIN(UpdateManagerTest)
#include "tst_updatemanager.moc"
