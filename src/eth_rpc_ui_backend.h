#pragma once

#include <QDeadlineTimer>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include "eth_rpc_ui_asks.h"
#include "rep_eth_rpc_ui_source.h"
#include "logos_module_context.h"

/// An in-flight claim that EXPIRES. An async callback can simply never fire, so a guard
/// derived from one is a deadline, never a latch.
class InFlight
{
public:
    /// True while a call taken out inside its budget has neither answered nor expired.
    bool busy() const { return m_held && !m_deadline.hasExpired(); }
    /// Take the slot, or refuse it to a second call while the first is still live. The
    /// ticket identifies THIS claim, so a completion arriving after its deadline lapsed
    /// cannot free the call that replaced it.
    bool take(int budgetMs, quint64 *ticket)
    {
        if (busy())
            return false;
        m_held = true;
        m_deadline.setRemainingTime(budgetMs);
        *ticket = ++m_ticket;
        return true;
    }
    void release(quint64 ticket)
    {
        if (ticket == m_ticket)
            m_held = false;
    }

private:
    bool m_held = false;
    quint64 m_ticket = 0;
    QDeadlineTimer m_deadline;
};

// The Ethereum RPC panel's backend.
//
// eth_rpc_module persists `chains.json` in its own instance directory and that store is
// DEVICE-WIDE: every Logos wallet on this device reads the endpoints and the verified-proxy
// modes edited here. Nothing on this class reaches an account, a balance or a key — it
// configures transport, and reads back what eth_rpc says about it.
class EthRpcUiBackend : public EthRpcUiSimpleSource,
                        public LogosModuleContext
{
public:
    void refresh() override;
    void selectChain(int chainId) override;
    void setEndpoint(int chainId, QString url) override;
    void setChainEnabled(int chainId, bool enabled) override;
    void changeNetworkScope(QString scope) override;
    void setMetadata(int chainId, QString name, QString nativeSymbol,
                     int nativeDecimals, int testnet) override;
    void setVerifiedProxyMode(int chainId, QString mode) override;
    void setTimeouts(int chainId, int timeoutSecs, int verifiedTimeoutSecs) override;
    void removeChain(int chainId) override;
    void testEndpoint(int chainId) override;
    void refreshVerdict() override;

    // Beacon (consensus-layer) providers, stored per chain by beacon_api_module. The verified
    // proxy reads the enabled ones' URLs from there when it starts.
    void refreshBeacon() override;
    void addBeaconProvider(int chainId, QString endpoint, QString id) override;
    void setBeaconProviderEnabled(int chainId, QString id, bool enabled) override;
    void removeBeaconProvider(int chainId, QString id) override;
    void testBeaconProvider(int chainId, QString id) override;
    void setBeaconTransport(int chainId, QString proxy, bool proxyRequired,
                            int timeoutSecs) override;

    void askOperateVerifiedRouting() override;

    /// intents_module's delivery of evm.rpc.configure, a hand-off answered on arrival. The
    /// generated glue lets no one else call it.
    QString deliver(const QString &dispatch, const QString &intent, const QString &paramsJson,
                    const QString &requester);

protected:
    void onContextReady() override;
    /// The app is closing: the routing ask still open is withdrawn first.
    LogosShutdown aboutToUnload() override;

private:
    void respondIntent(const QString &dispatch, bool ok, const QString &error, int timeoutMs);
    /// The routing ask's result, pulled once it settled (or right after the request, in case it
    /// already had).
    void fetchRouting(const QString &handle);
    /// Withdraw a request nothing waits on any more.
    void withdraw(const IntentAsk::Open &open);
    /// The app closing: it is done once no request() reply, withdrawal or answer's reply is
    /// awaited.
    void finishUnload();

    /// Surface a module's refusal verbatim. The rule that produced it lives there, so
    /// restating it here would be a second copy free to drift.
    bool failed(const QString &reply, const QString &context,
                const QString &module = QStringLiteral("eth_rpc"));

    /// Publish a verdict, or count a poll that learned nothing. A single unanswered probe
    /// must not repaint the badge; a backend that has gone quiet must not leave "ready" on
    /// screen while nothing is being verified.
    void applyVerdict(const QString &verdictJson, int chainId);

    /// Ids typed into "Add chain by id" and ids selected but not yet configured. Without
    /// this a chain the user just asked for vanishes from the list before it is saved.
    /// A QList, not a QSet: set iteration order is unspecified, and the picker's rows
    /// would then reshuffle on every refresh.
    QList<int> m_asked;

    QTimer m_verdictPoll;
    /// One verdict probe at a time: it can outlast the poll interval.
    InFlight m_verdictInFlight;
    /// One endpoint test at a time — a dead endpoint costs the full transport timeout.
    InFlight m_probeInFlight;
    /// One beacon provider test at a time, for the same reason.
    InFlight m_beaconProbeInFlight;
    /// Verdict polls in a row that learned nothing.
    int m_verdictSilent = 0;
    IntentAsk m_routingAsk;
    /// request() calls whose reply hasn't come, and withdrawals sent while closing, not answered yet.
    int m_requesting = 0;
    int m_withdrawing = 0;
    /// Deliveries taken whose answer intents_module hasn't replied to, or whose call hasn't
    /// failed, yet.
    int m_answering = 0;
    bool m_unloading = false;    ///< aboutToUnload() ran: nothing new starts, a delivery is answered failed
    bool m_unloadWaits = false;  ///< it returned Asynchronous and unloadFinished() hasn't run
    bool m_unloadDone = false;   ///< it returned Synchronous or unloadFinished() ran: deliveries are refused
};
