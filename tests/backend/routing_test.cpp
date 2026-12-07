// evm.verified_routing.operate, which EthRpcUiBackend asks for through intents_module, with fakes
// of the generated SDK (fakes/): the unload waits for a withdrawal sent before it, and the open
// request is read again whenever the subscription arms, the first time or after intents_module
// started over.

#include "eth_rpc_ui_backend.h"
#include "logos_sdk.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

#include <memory>

namespace {
const QString kPending = QStringLiteral(R"({"ok":true,"state":"pending"})");
const QString kSettledOk = QStringLiteral(R"({"ok":true,"state":"settled","result":{"ok":true}})");
const QString kUnknownHandle = QStringLiteral(R"({"ok":false,"error":"unknown_handle"})");
} // namespace

class RoutingTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<EthRpcUiBackend> m_backend;
    int m_finished = 0;  // unloadFinished() calls

    Intents::State& intents() { return m_modules->intents; }

    QJsonObject routing() const {
        return QJsonDocument::fromJson(m_backend->routingJson().toUtf8()).object();
    }
    QString routingState() const { return routing().value(QStringLiteral("state")).toString(); }

    LogosShutdown unload() {
        m_backend->_logosCoreSetUnloadFinished_([this] { ++m_finished; });
        return m_backend->_logosCoreAboutToUnload_();
    }

    // The backend reads on a clean stack: that read is made before this returns.
    void arm(std::uint64_t generation) {
        intents().subscriptionStatus(logos::SubStatus::Armed, generation);
        QCoreApplication::processEvents();
    }

    // An ask intents_module took as `handle`, its first result() still pending.
    void askTaken(const QString& handle) {
        const int results = intents().results.size();
        m_backend->askOperateVerifiedRouting();
        m_modules->answerRequest(handle);
        QCOMPARE(routingState(), QStringLiteral("waiting"));
        QCOMPARE(intents().results.size(), results + 1);
        QCOMPARE(intents().results.last().first, handle);
    }

private slots:
    void init() {
        m_finished = 0;
        m_modules = std::make_unique<LogosModules>();
        m_backend = std::make_unique<EthRpcUiBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
        QVERIFY(intents().subscriptionStatus);
        QVERIFY(intents().settled);
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
    }

    // A newer ask withdraws the one it replaces; the newer one settles, and the app closes while
    // that withdrawal is still out: the unload waits for it.
    void anUnloadWaitsForAWithdrawalSentBeforeIt() {
        arm(1);
        askTaken(QStringLiteral("h-a"));
        m_modules->answerResult(kPending);
        askTaken(QStringLiteral("h-b"));
        QCOMPARE(intents().cancels.size(), 1);  // h-a's, held
        m_modules->answerResult(kSettledOk);
        QCOMPARE(routingState(), QStringLiteral("ok"));

        QVERIFY(unload() == LogosShutdown::Asynchronous);
        QTest::qWait(100);
        QCOMPARE(m_finished, 0);
        m_modules->answerCancel();
        QCOMPARE(m_finished, 1);
        QTest::qWait(100);
        QCOMPARE(m_finished, 1);
    }

    // The request settles before the subscription first arms, so its settled event never
    // comes: the first arm reads it again.
    void theFirstArmReadsTheOpenRequest() {
        askTaken(QStringLiteral("h-1"));
        m_modules->answerResult(kPending);
        arm(1);
        QTRY_COMPARE(intents().results.size(), 1);
        QCOMPARE(intents().results.first().first, QStringLiteral("h-1"));
        m_modules->answerResult(kSettledOk);
        QCOMPARE(routingState(), QStringLiteral("ok"));
    }

    // intents_module started over, and the request was made to the new one before its arm was
    // heard: it still waits, and its answer is taken.
    void aRequestTheNewInstanceHoldsStillWaits() {
        arm(1);
        askTaken(QStringLiteral("h-new"));
        m_modules->answerResult(kPending);
        arm(2);
        QTRY_COMPARE(intents().results.size(), 1);
        m_modules->answerResult(kPending);
        QCOMPARE(routingState(), QStringLiteral("waiting"));
        intents().settled(QStringLiteral("h-new"));
        QTRY_COMPARE(intents().results.size(), 1);
        m_modules->answerResult(kSettledOk);
        QCOMPARE(routingState(), QStringLiteral("ok"));
    }

    // A request the old intents_module held is unknown to the new one: it ends as failed.
    void aRequestTheOldInstanceHeldEndsFailed() {
        arm(1);
        askTaken(QStringLiteral("h-old"));
        m_modules->answerResult(kPending);
        arm(2);
        QTRY_COMPARE(intents().results.size(), 1);
        m_modules->answerResult(kUnknownHandle);
        QCOMPARE(routingState(), QStringLiteral("error"));
        QCOMPARE(routing().value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    }
};

QTEST_GUILESS_MAIN(RoutingTest)
#include "routing_test.moc"
