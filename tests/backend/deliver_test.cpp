// evm.rpc.configure through EthRpcUiBackend::deliver(), as intents_module delivers it, with fakes
// of the generated SDK (fakes/): a hand-off, answered once on arrival, and one intents_module
// doesn't take is logged, never sent again. The unload waits until intents_module has replied to
// the answer of every delivery deliver() took, as it waits for the routing ask's request() and
// withdrawal; one taken during the unload is answered failed, and once the unload is done a
// delivery is refused.

#include "eth_rpc_ui_backend.h"
#include "logos_sdk.h"

#include <QtTest>

#include <memory>

namespace {
QStringList g_warnings;
void capture(QtMsgType type, const QMessageLogContext&, const QString& message) {
    if (type == QtWarningMsg) g_warnings << message;
}
bool logged(const QString& dispatch) {
    for (const QString& w : g_warnings)
        if (w.contains(QStringLiteral("evm.rpc.configure")) && w.contains(dispatch)) return true;
    return false;
}
} // namespace

class DeliverTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<EthRpcUiBackend> m_backend;
    int m_finished = 0;  // unloadFinished() calls

    Intents::State& intents() { return m_modules->intents; }

    QString deliver(const QString& dispatch, const QString& intent = QStringLiteral("evm.rpc.configure")) {
        return m_backend->deliver(dispatch, intent, QStringLiteral("{}"), QStringLiteral("eth_wallet_ui_backend"));
    }

    LogosShutdown unload() {
        m_backend->_logosCoreSetUnloadFinished_([this] { ++m_finished; });
        return m_backend->_logosCoreAboutToUnload_();
    }

    void verifyAnswer(int i, const char* dispatch, bool ok) {
        const Intents::Respond r = intents().responds.at(i);
        QCOMPARE(r.dispatch, QString::fromLatin1(dispatch));
        QCOMPARE(r.ok, ok);
        QCOMPARE(r.error, ok ? QString() : QStringLiteral("failed"));
    }

private slots:
    void init() {
        m_finished = 0;
        g_warnings.clear();
        qInstallMessageHandler(capture);
        m_modules = std::make_unique<LogosModules>();
        m_backend = std::make_unique<EthRpcUiBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
        qInstallMessageHandler(nullptr);
    }

    void answersOnce() {
        QCOMPARE(deliver("d-1"), QString(R"({"ok":true})"));
        QTRY_COMPARE(intents().responds.size(), 1);
        verifyAnswer(0, "d-1", true);
        QTest::qWait(200);
        QCOMPARE(intents().responds.size(), 1);
    }

    void anotherIntentIsRefusedAndNotAnswered() {
        QCOMPARE(deliver("d-2", QStringLiteral("evm.verified_routing.operate")), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QVERIFY(intents().responds.isEmpty());
    }

    // A refusal is final: logged, not sent again.
    void aRefusalIsLoggedAndNotRetried() {
        intents().answers = {Intents::Answer::Refused};
        deliver("d-3");
        QTRY_VERIFY2(logged("d-3"), qPrintable(g_warnings.join(u'\n')));
        QTest::qWait(300);
        QCOMPARE(intents().responds.size(), 1);
    }

    // With nothing out there is nothing to wait for.
    void withNothingOutTheUnloadIsDoneAtOnce() {
        QVERIFY(unload() == LogosShutdown::Synchronous);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
    }

    // deliver() took it and its queued answer hasn't gone yet: the unload waits for that answer,
    // which goes as failed, as the app went before it could be used.
    void anUnloadRightAfterDeliverWaitsForItsAnswer() {
        intents().holdResponds = true;
        QCOMPARE(deliver("d-4"), QString(R"({"ok":true})"));
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTRY_COMPARE(intents().responds.size(), 1);
        verifyAnswer(0, "d-4", false);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // An answer already sent, intents_module's reply still to come: the unload waits for it.
    void anUnloadWaitsForAnAnswerInFlight() {
        intents().holdResponds = true;
        deliver("d-5");
        QTRY_COMPARE(intents().responds.size(), 1);
        verifyAnswer(0, "d-5", true);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // A delivery during the unload is taken, not refused (intents_module would wait for its
    // backstop), answered failed, and waited for too.
    void aDeliveryDuringTheUnloadIsAnsweredAndWaitedFor() {
        intents().holdResponds = true;
        deliver("d-6");
        QTRY_COMPARE(intents().responds.size(), 1);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QCOMPARE(deliver("d-7"), QString(R"({"ok":true})"));
        QTRY_COMPARE(intents().responds.size(), 2);
        verifyAnswer(1, "d-7", false);
        m_modules->releaseRespond();
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
    }

    // The routing ask's request() and an answer are both out: the unload is done once, after the
    // later of them.
    void anUnloadWaitsForAnAnswerAndARequest() {
        intents().holdResponds = true;
        m_backend->askOperateVerifiedRouting();
        QCOMPARE(intents().requests.size(), 1);
        deliver("d-8");
        QTRY_COMPARE(intents().responds.size(), 1);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        m_modules->answerRequest();           // its handle is withdrawn, as the app is closing
        QCOMPARE(intents().cancels.size(), 1);
        m_modules->answerCancel();
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
        QTest::qWait(100);
        QCOMPARE(m_finished, 1);
    }

    // Once the unload is done the host may tear the backend down before an answer goes out: a
    // delivery then is refused, not taken.
    void aDeliveryAfterTheUnloadIsDoneIsRefused() {
        intents().holdResponds = true;
        deliver("d-9");
        QTRY_COMPARE(intents().responds.size(), 1);
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
        QCOMPARE(deliver("d-10"), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QCOMPARE(intents().responds.size(), 1);
        QCOMPARE(m_finished, 1);
        QVERIFY2(logged("d-10"), qPrintable(g_warnings.join(u'\n')));
    }

    // ...and the same after an unload that was done at once.
    void aDeliveryAfterASynchronousUnloadIsRefused() {
        QVERIFY(unload() == LogosShutdown::Synchronous);
        QCOMPARE(deliver("d-11"), QString(R"({"ok":false})"));
        QTest::qWait(200);
        QVERIFY(intents().responds.isEmpty());
        QCOMPARE(m_finished, 0);
        QVERIFY2(logged("d-11"), qPrintable(g_warnings.join(u'\n')));
    }

    // Several at once, answered and just taken: the unload is done once, after the last reply.
    void severalPendingDeliveriesAtUnload() {
        intents().holdResponds = true;
        deliver("d-12");
        QTRY_COMPARE(intents().responds.size(), 1);
        deliver("d-13");
        deliver("d-14");
        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTRY_COMPARE(intents().responds.size(), 3);
        verifyAnswer(0, "d-12", true);
        verifyAnswer(1, "d-13", false);
        verifyAnswer(2, "d-14", false);
        m_modules->releaseRespond();
        m_modules->releaseRespond();
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->releaseRespond();
        QCOMPARE(m_finished, 1);
        QTest::qWait(100);
        QCOMPARE(m_finished, 1);
    }
};

QTEST_GUILESS_MAIN(DeliverTest)
#include "deliver_test.moc"
