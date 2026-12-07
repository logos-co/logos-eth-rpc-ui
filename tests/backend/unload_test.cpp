// Once the app closes, the backend calls eth_rpc_module and beacon_api_module no more: not the
// verdict poll, not an event's refresh, and not a slot.

#include "eth_rpc_ui_backend.h"
#include "logos_sdk.h"

#include <QtTest>

#include <memory>

class UnloadTest : public QObject {
    Q_OBJECT

    std::unique_ptr<LogosModules> m_modules;
    std::unique_ptr<EthRpcUiBackend> m_backend;

    QStringList calls() const {
        return m_modules->eth_rpc_module.calls + m_modules->beacon_api_module.calls;
    }

private slots:
    void init() {
        m_modules = std::make_unique<LogosModules>();
        m_backend = std::make_unique<EthRpcUiBackend>();
        m_backend->_logosCoreSetLogosModulesPtr_(m_modules.get());
        m_backend->_logosCoreSetContext_({}, {}, {});
        QCOMPARE(m_backend->selectedChainId(), 1);
        QVERIFY(m_modules->eth_rpc_module.calls.contains(QStringLiteral("verified_proxy_status")));
    }

    void cleanup() {
        m_backend.reset();
        m_modules.reset();
    }

    // The verdict poll reads again every 5 s, but not once the app is closing.
    void theVerdictPollStopsAtUnload() {
        m_backend->_logosCoreAboutToUnload_();
        const QStringList before = calls();
        QTest::qWait(5500);
        QCOMPARE(calls(), before);
    }

    // An event that comes as the app closes refreshes nothing.
    void anEventAfterUnloadReadsNothing() {
        m_backend->_logosCoreAboutToUnload_();
        const QStringList before = calls();
        m_modules->eth_rpc_module.chainConfigChanged(1);
        m_modules->eth_rpc_module.networkScopeChanged(QStringLiteral("all"));
        m_modules->beacon_api_module.beaconConfigChanged(1);
        QTest::qWait(100);
        QCOMPARE(calls(), before);
    }

    // After the unload no slot calls a module.
    void noSlotCallsAModuleAfterTheUnload() {
        m_backend->_logosCoreAboutToUnload_();
        const QStringList before = calls();
        m_backend->refresh();
        m_backend->selectChain(10);
        m_backend->setEndpoint(1, QStringLiteral("https://rpc.example"));
        m_backend->setChainEnabled(1, false);
        m_backend->changeNetworkScope(QStringLiteral("all"));
        m_backend->setMetadata(1, QStringLiteral("Ethereum"), QStringLiteral("ETH"), 18, 0);
        m_backend->setVerifiedProxyMode(1, QStringLiteral("off"));
        m_backend->setTimeouts(1, 10, 10);
        m_backend->removeChain(1);
        m_backend->testEndpoint(1);
        m_backend->refreshVerdict();
        m_backend->refreshBeacon();
        m_backend->addBeaconProvider(1, QStringLiteral("https://beacon.example"), QStringLiteral("b"));
        m_backend->setBeaconProviderEnabled(1, QStringLiteral("b"), false);
        m_backend->removeBeaconProvider(1, QStringLiteral("b"));
        m_backend->testBeaconProvider(1, QStringLiteral("b"));
        m_backend->setBeaconTransport(1, QString(), false, 10);
        QTest::qWait(100);
        QCOMPARE(calls(), before);
    }
};

QTEST_GUILESS_MAIN(UnloadTest)
#include "unload_test.moc"
