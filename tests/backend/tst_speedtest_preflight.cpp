// Offline tests for SpeedTester::hostPreflight against a local plain-HTTP stub server.
// Build and run (Linux):
//   moc=$(qmake6 -query QT_INSTALL_LIBEXECS)/moc
//   $moc app/backend/speedtest.h -o moc_speedtest.cpp
//   g++ -std=c++17 -fPIC -Wall -Wextra -I app -I app/backend tests/backend/tst_speedtest_preflight.cpp
//       app/backend/speedtest.cpp moc_speedtest.cpp $(pkg-config --cflags --libs Qt6Network) -o tst_speedtest_preflight
//   ./tst_speedtest_preflight

#include "backend/identitymanager.h"
#include "backend/speedtest.h"

#include <QCoreApplication>
#include <QTcpServer>
#include <QTimer>
#include <QTcpSocket>

#include <cstdio>
#include <memory>

// Link seam: the preflight only needs an SSL configuration, never real client credentials.
IdentityManager* IdentityManager::s_Im = nullptr;
IdentityManager::IdentityManager() {}
IdentityManager* IdentityManager::get()
{
    if (!s_Im) s_Im = new IdentityManager();
    return s_Im;
}
QSslConfiguration IdentityManager::getSslConfig() { return QSslConfiguration::defaultConfiguration(); }

static int g_failures = 0;
#define CHECK_EQ(actual, expected) \
    do { \
        const auto a_ = (actual); const auto e_ = (expected); \
        if (a_ != e_) { std::printf("FAIL %s:%d  %s == %d, expected %d\n", __FILE__, __LINE__, #actual, int(a_), int(e_)); g_failures++; } \
    } while (0)

// Answers every connection with `reply` and then leaves the socket open (so a short body stalls).
struct StubHost
{
    QTcpServer server;
    QByteArray reply;
    QByteArray lastRequest;

    bool truncate = false;
    explicit StubHost(QByteArray r) : reply(std::move(r))
    {
        server.listen(QHostAddress::LocalHost);
        QObject::connect(&server, &QTcpServer::newConnection, &server, [this]() {
            QTcpSocket* socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                lastRequest += socket->readAll();
                if (lastRequest.contains("\r\n\r\n") && !reply.isEmpty()) {
                    socket->write(reply);
                    socket->flush();
                    if (truncate) socket->disconnectFromHost();
                    reply.clear();   // one answer per test
                }
            });
        });
    }

    int preflight(int timeoutMs)
    {
        QUrl base;
        base.setScheme("http");
        base.setHost("127.0.0.1");
        base.setPort(server.serverPort());
        SpeedTester tester(base, "0123456789ABCDEF", QSslCertificate());
        return tester.hostPreflight(timeoutMs);
    }
};

static void testCompleted409()
{
    StubHost host("HTTP/1.1 409 Conflict\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    CHECK_EQ(host.preflight(2000), 409);
    if (!host.lastRequest.startsWith("GET /actions/speedtest/down?bytes=1&uniqueid=0123456789ABCDEF ")) {
        std::printf("FAIL unexpected request line: %s\n", host.lastRequest.left(80).constData());
        g_failures++;
    }
}

static void testStalled409IsKept()
{
    // Headers arrive, the promised body never does: the refusal must survive the timeout.
    StubHost host("HTTP/1.1 409 Conflict\r\nContent-Length: 64\r\n\r\n");
    CHECK_EQ(host.preflight(700), 409);
}

static void testCompleted200()
{
    StubHost host("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Type: application/octet-stream\r\n\r\nx");
    CHECK_EQ(host.preflight(2000), 200);
}

static void testStalled200DoesNotConfirm()
{
    // 200 headers but the byte never comes: not a completed admission, so it must not clear a busy hint.
    StubHost host("HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Type: application/octet-stream\r\n\r\n");
    CHECK_EQ(host.preflight(700), 0);
}

static void testEmpty200DoesNotConfirm()
{
    StubHost host("HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n");
    CHECK_EQ(host.preflight(2000), 0);
}

static void testOlderHost404()
{
    StubHost host("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n");
    CHECK_EQ(host.preflight(2000), 404);
}

static void testSilentHostTimesOut()
{
    StubHost host{QByteArray()};   // accepts, never answers
    CHECK_EQ(host.preflight(500), 0);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    {
        StubHost host("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\n\r\nshort");
        host.truncate = true;
        SpeedTester tester(QUrl(QString("http://127.0.0.1:%1").arg(host.server.serverPort())), "test", QSslCertificate());
        const auto leg = tester.hostDown(1, 1);
        CHECK_EQ(leg.httpStatus != 200 && !leg.error.isEmpty() && !leg.mbps, true);
    }
    {
        StubHost host{QByteArray()};
        SpeedTester tester(QUrl(QString("http://127.0.0.1:%1").arg(host.server.serverPort())), "test", QSslCertificate());
        QTimer::singleShot(120, &tester, &SpeedTester::cancel);
        SpeedLeg up, down;
        CHECK_EQ(tester.hostInternet(up, down), false);
        CHECK_EQ(host.lastRequest.contains("POST /actions/speedtest/cancel"), true);
        CHECK_EQ(host.lastRequest.toLower().count("x-vibe-test-id:"), 2);
    }
    testCompleted409();
    testStalled409IsKept();
    testCompleted200();
    testStalled200DoesNotConfirm();
    testEmpty200DoesNotConfirm();
    testOlderHost404();
    testSilentHostTimesOut();
    if (g_failures == 0) {
        std::printf("All preflight tests passed\n");
        return 0;
    }
    std::printf("%d failure(s)\n", g_failures);
    return 1;
}
