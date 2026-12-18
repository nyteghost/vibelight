#include "../../app/backend/autoupdatechecker.h"
#include <QNetworkReply>
#include <QtTest>

class UpdateCheckerTests : public QObject
{
    Q_OBJECT

private slots:
    void releaseReply_data()
    {
        QTest::addColumn<QString>("json");
        QTest::addColumn<bool>("available");
        const QString release = R"({"tag_name":"%1","html_url":"https://github.com/nyteghost/vibelight/releases"})";
        QTest::newRow("newer") << release.arg("v6.10.0") << true;
        QTest::newRow("same") << release.arg("6.8.1") << false;
        QTest::newRow("older") << release.arg("v6.7.9") << false;
        QTest::newRow("invalid tag") << release.arg("nightly") << false;
        QTest::newRow("missing fields") << QString("{}") << false;
        QTest::newRow("malformed") << QString("{") << false;
    }

    void releaseReply()
    {
        QFETCH(QString, json);
        QFETCH(bool, available);
        AutoUpdateChecker checker;
        QSignalSpy finished(&checker, &AutoUpdateChecker::onCheckFinished);
        QSignalSpy update(&checker, &AutoUpdateChecker::onUpdateAvailable);
        // Qt's data URL handler supplies a real, entirely in-memory network reply.
        QNetworkAccessManager manager;
        const auto url = QUrl::fromEncoded("data:application/json," + QUrl::toPercentEncoding(json));
        auto* reply = manager.get(QNetworkRequest(url));
        QTRY_VERIFY(reply->isFinished());
        QCOMPARE(reply->error(), QNetworkReply::NoError);
        QVERIFY(QMetaObject::invokeMethod(&checker, "handleUpdateCheckRequestFinished",
                                          Qt::DirectConnection, Q_ARG(QNetworkReply*, reply)));
        QCOMPARE(finished.count(), 1);
        QCOMPARE(finished.first().first().toBool(), available);
        QCOMPARE(update.count(), available ? 1 : 0);
        if (available) QCOMPARE(update.first().first().toString(), QString("6.10.0"));
        QVERIFY(!checker.hasDownload());
        QVERIFY(!checker.canInstallUpdate());
    }
};

QTEST_GUILESS_MAIN(UpdateCheckerTests)
#include "tst_autoupdatechecker.moc"
