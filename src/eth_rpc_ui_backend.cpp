#include "eth_rpc_ui_backend.h"

#include <limits>

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

// The generated umbrella carrying `struct LogosModules` — without it `modules()` is an
// incomplete type and every dependency call fails to compile.
#include "logos_sdk.h"

namespace {

// eth_rpc caches a verdict for 5s, so a faster poll only re-pays the probe budget.
constexpr int kVerdictPollMs = 5000;
// How long a call may be outstanding before its callback is treated as LOST rather than
// late. It matches the deadline handed to the transport, so there is one number, not two.
constexpr int kCallBudgetMs = 20000;
// Verdict polls that learned nothing tolerated (~15s) before the badge goes to "unreadable".
// One transport blip must not repaint it; a backend that stopped answering must not leave
// "ready" on screen while nothing is being verified.
constexpr int kMaxSilentPolls = 3;

// eth_rpc's own defaults (its rust-lib/src/rpc.rs default_timeout / default_verified_timeout),
// shown for a chain it has no record of. A second copy free to drift — but a form with empty
// boxes cannot tell the user what the value would be.
constexpr int kDefaultTimeoutSecs = 8;
constexpr int kDefaultVerifiedTimeoutSecs = 15;
// beacon_api's own default (its rust-lib/src/beacon.rs default_timeout), the same compromise.
constexpr int kDefaultBeaconTimeoutSecs = 15;
// A beacon test is bounded by the chain's own beacon timeout, which may be up to 120 s. The
// call waits for that plus this, rather than reporting a slow answer as none.
constexpr int kBeaconTestMarginMs = 5000;

const QString kIntentsModule = QStringLiteral("intents_module");
const QString kConfigureIntent = QStringLiteral("evm.rpc.configure");
const QString kRoutingIntent = QStringLiteral("evm.verified_routing.operate");
constexpr int kIntentCallMs = 10000;
// A withdrawal sent as the app closes: the unload doesn't wait longer than this.
constexpr int kUnloadCallMs = 2000;

QJsonObject parseObject(const QString &reply)
{
    return QJsonDocument::fromJson(reply.toUtf8()).object();
}

bool replyOk(const QString &reply)
{
    return parseObject(reply).value(QStringLiteral("ok")).toBool();
}

QString replyError(const QString &reply, const QString &module = QStringLiteral("eth_rpc"))
{
    const QString e = parseObject(reply).value(QStringLiteral("error")).toString();
    return e.isEmpty() ? QStringLiteral("%1 refused the request").arg(module) : e;
}

QString compact(const QJsonObject &o)
{
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString compact(const QJsonArray &a)
{
    return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact));
}

QJsonObject chainEntry(QJsonObject e)
{
    const int id = e.value(QStringLiteral("chainId")).toInt();
    if (e.value(QStringLiteral("name")).toString().isEmpty())
        e[QStringLiteral("name")] = QStringLiteral("Chain %1").arg(id);
    e[QStringLiteral("configured")] = true;
    if (!e.contains(QStringLiteral("enabled")))
        e[QStringLiteral("enabled")] = true;
    if (!e.contains(QStringLiteral("inScope")))
        e[QStringLiteral("inScope")] = false;
    e[QStringLiteral("timeoutSecs")] =
        e.value(QStringLiteral("timeoutSecs")).toInt(kDefaultTimeoutSecs);
    e[QStringLiteral("verifiedTimeoutSecs")] =
        e.value(QStringLiteral("verifiedTimeoutSecs")).toInt(kDefaultVerifiedTimeoutSecs);
    e[QStringLiteral("verifiedProxyMode")] = e.value(QStringLiteral("verifiedProxyMode"))
                                                   .toString(QStringLiteral("off"));
    return e;
}

QJsonObject askedEntry(int id)
{
    return QJsonObject{
        {QStringLiteral("chainId"), id},
        {QStringLiteral("name"), QStringLiteral("Chain %1").arg(id)},
        {QStringLiteral("configured"), false},
        {QStringLiteral("enabled"), true},
        {QStringLiteral("inScope"), false},
        {QStringLiteral("endpoint"), QString()},
        {QStringLiteral("proxy"), QString()},
        {QStringLiteral("proxyRequired"), false},
        {QStringLiteral("timeoutSecs"), kDefaultTimeoutSecs},
        {QStringLiteral("verifiedTimeoutSecs"), kDefaultVerifiedTimeoutSecs},
        {QStringLiteral("verifiedProxyMode"), QStringLiteral("off")},
    };
}

/// The verdict to publish once eth_rpc has stopped answering. It mirrors the shape eth_rpc
/// emits and cannot be sourced from there for the obvious reason. Unknown is not "off".
QString unreadableVerdict(int chainId)
{
    return compact(QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("chainId"), chainId},
        {QStringLiteral("mode"), QStringLiteral("unknown")},
        {QStringLiteral("state"), QStringLiteral("unhealthy")},
        {QStringLiteral("usable"), false},
        {QStringLiteral("blocking"), true},
        {QStringLiteral("message"), QStringLiteral("The verified-routing state could not be read.")},
        {QStringLiteral("action"), QStringLiteral("restart_or_reload")},
        {QStringLiteral("detail"), QStringLiteral("eth_rpc stopped answering")},
    });
}

} // namespace

bool EthRpcUiBackend::failed(const QString &reply, const QString &context,
                             const QString &module)
{
    if (replyOk(reply))
        return false;
    const QString error = replyError(reply, module);
    setLastError(context.isEmpty() ? error : QStringLiteral("%1: %2").arg(context, error));
    return true;
}

void EthRpcUiBackend::onContextReady()
{
    m_verdictPoll.setInterval(kVerdictPollMs);
    QObject::connect(&m_verdictPoll, &QTimer::timeout, [this] {
        // A tick that could not even ask has still learned nothing, and silence is what the
        // staleness bound counts — one unanswered probe would otherwise hold a verdict on
        // screen forever.
        if (m_verdictInFlight.busy())
            applyVerdict(QString(), selectedChainId());
        else
            refreshVerdict();
    });
    m_verdictPoll.start();

    // This app is a viewer of a store it does not own: the wallet seeds chains through
    // `init_defaults` and `seed_chain_config`, and a second instance of this app edits the
    // same file. `chain_config_changed` is the event for exactly that — one chain's record
    // moved, re-read it — and it accompanies every mode change, so subscribing to
    // `verified_proxy_mode_changed` as well would only refresh twice for one move.
    //
    // Queued, not immediate: `refresh()` reads every chain synchronously, and this arrives on
    // an IPC callback. The verdict poll stays — proxy HEALTH moves with no event behind it.
    modules().eth_rpc_module.onChain_config_changed([this](int) {
        QTimer::singleShot(0, this, [this] { refresh(); });
    });
    modules().eth_rpc_module.onNetwork_scope_changed([this](const QString &) {
        QTimer::singleShot(0, this, [this] { refresh(); });
    });
    // The beacon providers have their own store and their own event; only the selected
    // chain's are on screen.
    modules().beacon_api_module.onBeacon_config_changed([this](int chainId) {
        QTimer::singleShot(0, this, [this, chainId] {
            if (chainId == selectedChainId())
                refreshBeacon();
        });
    });

    // A request of this app's was answered: pull the answer, on a clean stack.
    modules().bind_intents(kIntentsModule).onSettled([this](const QString &handle) {
        QTimer::singleShot(0, this, [this, handle] { fetchRouting(handle); });
    });
    // Armed again: intents_module started over, and the request it held never settles.
    modules().bind_intents(kIntentsModule).onSubscriptionStatus([this](logos::SubStatus status, std::uint64_t generation) {
        if (status != logos::SubStatus::Armed || generation <= 1)
            return;
        QTimer::singleShot(0, this, [this] {
            const QJsonObject s = m_routingAsk.restarted();
            if (s.isEmpty())
                return;
            qInfo() << "eth_rpc_ui: intents_module started over; its request is gone";
            setRoutingJson(compact(s));
        });
    });

    // The roster is eth_rpc's, so a device with no wallet seeding it yet would list nothing.
    // Idempotent, and a built-in chain the user removed stays removed.
    modules().eth_rpc_module.init_defaults();
    // Likewise for the beacon providers: a removed default stays removed.
    modules().beacon_api_module.init_defaults();
    refresh();
}

void EthRpcUiBackend::refresh()
{
    if (m_unloading)
        return;  // the app is closing: nothing new starts
    setBusy(true);
    setLastError(QString());

    const QString registryReply = modules().eth_rpc_module.list_chain_configs();
    if (failed(registryReply, QStringLiteral("chain registry"))) {
        setBusy(false);
        return;
    }
    const QJsonObject registry = parseObject(registryReply);
    setNetworkScope(registry.value(QStringLiteral("scope")).toString(QStringLiteral("mainnets")));

    QJsonArray chains;
    bool kept = false;
    for (const QJsonValue &value : registry.value(QStringLiteral("chains")).toArray()) {
        const qint64 wideId = value.toObject().value(QStringLiteral("chainId")).toInteger(0);
        if (wideId <= 0 || wideId > std::numeric_limits<int>::max())
            continue;
        const int id = static_cast<int>(wideId);
        chains.append(chainEntry(value.toObject()));
        kept = kept || id == selectedChainId();
    }
    for (int id : m_asked) {
        bool found = false;
        for (const QJsonValue &value : chains)
            found = found || value.toObject().value(QStringLiteral("chainId")).toInt() == id;
        if (!found)
            chains.append(askedEntry(id));
        kept = kept || id == selectedChainId();
    }
    setChainsJson(compact(chains));

    // Fall to the first row when the selection is gone, rather than leaving the form
    // pointed at a chain this app no longer offers.
    if (!kept)
        setSelectedChainId(chains.isEmpty()
                               ? 0
                               : chains.first().toObject().value(QStringLiteral("chainId")).toInt());

    setStatusText(QStringLiteral("Ready"));
    setBusy(false);
    refreshBeacon();
    refreshVerdict();
}

void EthRpcUiBackend::selectChain(int chainId)
{
    if (m_unloading)
        return;
    if (chainId <= 0)
        return;
    if (chainId != selectedChainId()) {
        // A verdict and a probe read for the previous chain say nothing about this one.
        setVerdictJson(QStringLiteral("{}"));
        setProbeJson(QStringLiteral("{}"));
        setBeaconProbeJson(QStringLiteral("{}"));
        m_verdictSilent = 0;
    }
    setSelectedChainId(chainId);
    // Also how "Add chain by id" works: an id eth_rpc has no record of stays on the list
    // long enough for the user to give it an endpoint.
    if (!m_asked.contains(chainId))
        m_asked.append(chainId);
    refresh();
}

void EthRpcUiBackend::setEndpoint(int chainId, QString url)
{
    if (m_unloading)
        return;
    setLastError(QString());
    const QString trimmed = url.trimmed();
    if (trimmed.isEmpty()) {
        setLastError(QStringLiteral("enter a JSON-RPC endpoint URL"));
        return;
    }
    if (failed(modules().eth_rpc_module.patch_chain_endpoint(chainId, trimmed),
               QStringLiteral("endpoint")))
        return;
    // Whatever the last test proved, it proved it about a different endpoint.
    setProbeJson(QStringLiteral("{}"));
    refresh();
}

void EthRpcUiBackend::setChainEnabled(int chainId, bool enabled)
{
    if (m_unloading)
        return;
    setLastError(QString());
    if (!failed(modules().eth_rpc_module.set_chain_enabled(chainId, enabled),
                QStringLiteral("network availability")))
        refresh();
}

void EthRpcUiBackend::changeNetworkScope(QString scope)
{
    if (m_unloading)
        return;
    setLastError(QString());
    if (!failed(modules().eth_rpc_module.set_network_scope(scope),
                QStringLiteral("network scope")))
        refresh();
}

void EthRpcUiBackend::setMetadata(int chainId, QString name, QString nativeSymbol,
                                  int nativeDecimals, int testnet)
{
    if (m_unloading)
        return;
    QJsonObject patch;
    patch[QStringLiteral("name")] = name.trimmed().isEmpty()
        ? QJsonValue(QJsonValue::Null) : QJsonValue(name.trimmed());
    patch[QStringLiteral("nativeSymbol")] = nativeSymbol.trimmed().isEmpty()
        ? QJsonValue(QJsonValue::Null) : QJsonValue(nativeSymbol.trimmed());
    patch[QStringLiteral("nativeDecimals")] = nativeDecimals < 0
        ? QJsonValue(QJsonValue::Null) : QJsonValue(nativeDecimals);
    patch[QStringLiteral("testnet")] = testnet < 0
        ? QJsonValue(QJsonValue::Null) : QJsonValue(testnet != 0);
    setLastError(QString());
    if (!failed(modules().eth_rpc_module.patch_chain_metadata(chainId, compact(patch)),
                QStringLiteral("network metadata")))
        refresh();
}

void EthRpcUiBackend::setVerifiedProxyMode(int chainId, QString mode)
{
    if (m_unloading)
        return;
    setLastError(QString());
    failed(modules().eth_rpc_module.set_verified_proxy_mode(chainId, mode),
           QStringLiteral("verified routing"));
    // Refreshed on refusal too: the view re-applies the STORED mode from this reply, so a
    // switch the user moved and eth_rpc declined snaps back instead of showing a setting
    // they never got. The verdict on screen was read under the previous mode either way.
    setVerdictJson(QStringLiteral("{}"));
    m_verdictSilent = 0;
    refresh();
}

void EthRpcUiBackend::setTimeouts(int chainId, int timeoutSecs, int verifiedTimeoutSecs)
{
    if (m_unloading)
        return;
    setLastError(QString());
    const QString reply =
        modules().eth_rpc_module.patch_chain_transport(chainId, timeoutSecs, verifiedTimeoutSecs);
    if (!replyOk(reply)) {
        // eth_rpc answers a bare `{ok:false}` for a chain it has no record of — the only
        // reachable failure, and one it gives no message of its own.
        setLastError(QStringLiteral("chain %1 has no stored configuration yet: save an "
                                    "endpoint first").arg(chainId));
        return;
    }
    refresh();
}

void EthRpcUiBackend::removeChain(int chainId)
{
    if (m_unloading)
        return;
    setLastError(QString());
    if (!modules().eth_rpc_module.remove_chain_config(chainId))
        setLastError(QStringLiteral("chain %1 had no stored configuration to remove").arg(chainId));
    // Drop the user's ask too, or a chain removed here reappears as an empty row forever.
    m_asked.removeAll(chainId);
    setProbeJson(QStringLiteral("{}"));
    setBeaconProbeJson(QStringLiteral("{}"));
    setVerdictJson(QStringLiteral("{}"));
    m_verdictSilent = 0;
    refresh();
}

void EthRpcUiBackend::testEndpoint(int chainId)
{
    if (m_unloading)
        return;
    setLastError(QString());
    quint64 slot = 0;
    if (!m_probeInFlight.take(kCallBudgetMs, &slot))
        return;
    setProbeJson(QStringLiteral("{}"));
    setStatusText(QStringLiteral("Testing chain %1…").arg(chainId));

    // ASYNC deliberately: this runs on the GUI thread and a dead endpoint costs the chain's
    // whole transport timeout before it answers.
    modules().eth_rpc_module.verify_chain_idAsyncResult(chainId,
        [this, chainId, slot](logos::AsyncResult<QString> r) {
            m_probeInFlight.release(slot);
            setStatusText(QStringLiteral("Ready"));

            QJsonObject out{{QStringLiteral("chainId"), chainId}};
            if (!r.ok()) {
                out[QStringLiteral("ok")] = false;
                out[QStringLiteral("error")] = QStringLiteral("eth_rpc did not answer the test");
            } else if (replyOk(r.value)) {
                const QJsonObject reply = parseObject(r.value);
                out[QStringLiteral("ok")] = true;
                // What the endpoint SAID it is. The view compares it with `chainId`: an
                // endpoint answering for another network is configured against the wrong one.
                out[QStringLiteral("reportedChainId")] =
                    reply.value(QStringLiteral("chainId")).toInteger(0);
                out[QStringLiteral("route")] = reply.value(QStringLiteral("route")).toString();
            } else {
                out[QStringLiteral("ok")] = false;
                out[QStringLiteral("error")] = replyError(r.value);
            }
            setProbeJson(compact(out));
        },
        Timeout(kCallBudgetMs));
}

void EthRpcUiBackend::refreshVerdict()
{
    if (m_unloading)
        return;
    const int chain = selectedChainId();
    if (chain <= 0) {
        setVerdictJson(QStringLiteral("{}"));
        return;
    }
    // ASYNC deliberately: eth_rpc spends its modules-state and proxy probe budgets before
    // answering when the proxy is not installed. The guard is a DEADLINE — a callback that
    // never fires must not wedge the probe shut for good.
    quint64 slot = 0;
    if (!m_verdictInFlight.take(kCallBudgetMs, &slot))
        return;
    modules().eth_rpc_module.verified_proxy_statusAsyncResult(chain,
        [this, chain, slot](logos::AsyncResult<QString> r) {
            m_verdictInFlight.release(slot);
            if (chain != selectedChainId())
                return;
            // A failed call is silence, never a verdict — the plain Async twin cannot say.
            applyVerdict(r.ok() ? r.value : QString(), chain);
        },
        Timeout(kCallBudgetMs));
}

void EthRpcUiBackend::applyVerdict(const QString &verdictJson, int chainId)
{
    QString publish = verdictJson;
    if (!parseObject(publish).contains(QStringLiteral("mode"))) {
        if (++m_verdictSilent < kMaxSilentPolls)
            return;
        publish = unreadableVerdict(chainId);
    } else {
        m_verdictSilent = 0;
    }
    setVerdictJson(publish);
}

void EthRpcUiBackend::refreshBeacon()
{
    if (m_unloading)
        return;
    const int chain = selectedChainId();
    if (chain <= 0) {
        setBeaconJson(QStringLiteral("{}"));
        return;
    }
    QJsonObject out{
        {QStringLiteral("chainId"), chain},
        {QStringLiteral("configured"), false},
        {QStringLiteral("providers"), QJsonArray()},
        {QStringLiteral("proxy"), QString()},
        {QStringLiteral("proxyRequired"), false},
        {QStringLiteral("timeoutSecs"), kDefaultBeaconTimeoutSecs},
    };
    // Both are in-memory reads in beacon_api: no network I/O, so synchronous like eth_rpc's.
    const QString configReply = modules().beacon_api_module.get_beacon_config(chain);
    const QJsonObject config = parseObject(configReply);
    if (config.value(QStringLiteral("ok")).toBool()) {
        const QJsonObject c = config.value(QStringLiteral("config")).toObject();
        out[QStringLiteral("configured")] = true;
        out[QStringLiteral("proxy")] = c.value(QStringLiteral("proxy")).toString();
        out[QStringLiteral("proxyRequired")] = c.value(QStringLiteral("proxyRequired")).toBool();
        out[QStringLiteral("timeoutSecs")] =
            c.value(QStringLiteral("timeoutSecs")).toInt(kDefaultBeaconTimeoutSecs);
        // The listing adds each provider's health; the config's own list is the fallback.
        const QJsonObject listed =
            parseObject(modules().beacon_api_module.list_providers(chain));
        out[QStringLiteral("providers")] = listed.value(QStringLiteral("ok")).toBool()
            ? listed.value(QStringLiteral("providers")).toArray()
            : c.value(QStringLiteral("providers")).toArray();
    } else if (config.value(QStringLiteral("code")).toString() != QStringLiteral("unknown_chain")) {
        // Not "no record for this chain": beacon_api could not be read at all.
        out[QStringLiteral("error")] = replyError(configReply, QStringLiteral("beacon_api"));
    }
    setBeaconJson(compact(out));
}

void EthRpcUiBackend::addBeaconProvider(int chainId, QString endpoint, QString id)
{
    if (m_unloading)
        return;
    setLastError(QString());
    const QString trimmed = endpoint.trimmed();
    if (trimmed.isEmpty()) {
        setLastError(QStringLiteral("enter a Beacon API endpoint URL"));
        return;
    }
    QJsonObject item{{QStringLiteral("endpoint"), trimmed}};
    if (!id.trimmed().isEmpty())
        item[QStringLiteral("id")] = id.trimmed();
    if (!failed(modules().beacon_api_module.add_provider(chainId, compact(item)),
                QStringLiteral("beacon provider"), QStringLiteral("beacon_api")))
        refreshBeacon();
}

void EthRpcUiBackend::setBeaconProviderEnabled(int chainId, QString id, bool enabled)
{
    if (m_unloading)
        return;
    setLastError(QString());
    failed(modules().beacon_api_module.set_provider_enabled(chainId, id, enabled),
           QStringLiteral("beacon provider"), QStringLiteral("beacon_api"));
    // Refreshed on refusal too, so a switch beacon_api declined snaps back.
    refreshBeacon();
}

void EthRpcUiBackend::removeBeaconProvider(int chainId, QString id)
{
    if (m_unloading)
        return;
    setLastError(QString());
    failed(modules().beacon_api_module.remove_provider(chainId, id),
           QStringLiteral("beacon provider"), QStringLiteral("beacon_api"));
    const QJsonObject probe = parseObject(beaconProbeJson());
    if (probe.value(QStringLiteral("provider")).toString() == id)
        setBeaconProbeJson(QStringLiteral("{}"));
    refreshBeacon();
}

void EthRpcUiBackend::testBeaconProvider(int chainId, QString id)
{
    if (m_unloading)
        return;
    setLastError(QString());
    const QJsonObject shown = parseObject(beaconJson());
    const int timeoutSecs = shown.value(QStringLiteral("chainId")).toInt() == chainId
        ? shown.value(QStringLiteral("timeoutSecs")).toInt(kDefaultBeaconTimeoutSecs)
        : kDefaultBeaconTimeoutSecs;
    const int budgetMs = timeoutSecs * 1000 + kBeaconTestMarginMs;
    quint64 slot = 0;
    if (!m_beaconProbeInFlight.take(budgetMs, &slot))
        return;
    setBeaconProbeJson(compact(QJsonObject{{QStringLiteral("chainId"), chainId},
                                           {QStringLiteral("provider"), id},
                                           {QStringLiteral("pending"), true}}));
    setStatusText(QStringLiteral("Testing beacon provider %1…").arg(id));

    // ASYNC deliberately: a live light-client fetch, on the GUI thread otherwise.
    modules().beacon_api_module.provider_healthAsyncResult(chainId, id,
        [this, chainId, id, slot](logos::AsyncResult<QString> r) {
            m_beaconProbeInFlight.release(slot);
            setStatusText(QStringLiteral("Ready"));

            // `ok` says the check ran; `healthy` and `servesLightClient` are its findings.
            QJsonObject out;
            if (!r.ok()) {
                out[QStringLiteral("ok")] = false;
                out[QStringLiteral("error")] = QStringLiteral("beacon_api did not answer the test");
            } else if (replyOk(r.value)) {
                out = parseObject(r.value);
            } else {
                out[QStringLiteral("ok")] = false;
                out[QStringLiteral("error")] = replyError(r.value, QStringLiteral("beacon_api"));
            }
            out[QStringLiteral("chainId")] = chainId;
            out[QStringLiteral("provider")] = id;
            setBeaconProbeJson(compact(out));
            // The check also moved the provider's health counters. Queued: the re-read is
            // synchronous, and this arrives on an IPC callback.
            QTimer::singleShot(0, this, [this] { refreshBeacon(); });
        },
        Timeout(budgetMs));
}

void EthRpcUiBackend::setBeaconTransport(int chainId, QString proxy, bool proxyRequired,
                                         int timeoutSecs)
{
    if (m_unloading)
        return;
    const QString p = proxy.trimmed();
    QJsonObject patch{
        {QStringLiteral("proxy"), p.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(p)},
        {QStringLiteral("proxyRequired"), proxyRequired},
        {QStringLiteral("timeoutSecs"), timeoutSecs},
    };
    setLastError(QString());
    if (!failed(modules().beacon_api_module.set_beacon_config(chainId, compact(patch)),
                QStringLiteral("beacon transport"), QStringLiteral("beacon_api")))
        refreshBeacon();
}

// ── intents_module ──────────────────────────────────────────────────────────────────────

// A hand-off: being brought here is the request. Basecamp raises the app, and the person
// stays here afterwards.
QString EthRpcUiBackend::deliver(const QString &dispatch, const QString &intent,
                                 const QString &, const QString &requester)
{
    if (intent != kConfigureIntent || !isContextReady())
        return QStringLiteral("{\"ok\":false}");
    // The unload is done and the host may tear the backend down: an answer could be lost.
    if (m_unloadDone) {
        qWarning().noquote() << "eth_rpc_ui: unloaded, so" << kConfigureIntent << dispatch << "is refused";
        return QStringLiteral("{\"ok\":false}");
    }
    qInfo().noquote() << "eth_rpc_ui:" << kConfigureIntent << "for" << requester;
    ++m_answering;  // until intents_module has replied to its answer: the unload waits for it
    // Answered after this call returns: intents_module takes the delivery first. As the app
    // unloads it is answered failed: the app went before it could be used.
    QTimer::singleShot(0, this, [this, dispatch] {
        if (m_unloading)
            respondIntent(dispatch, false, QStringLiteral("failed"), kUnloadCallMs);
        else
            respondIntent(dispatch, true, QString(), kIntentCallMs);
    });
    return QStringLiteral("{\"ok\":true}");
}

// Asked when a verdict names something to go and do. A newer ask withdraws the one it replaces.
void EthRpcUiBackend::askOperateVerifiedRouting()
{
    withdraw(m_routingAsk.begin());
    setRoutingJson(compact(m_routingAsk.state(QStringLiteral("asking"))));
    if (!isContextReady() || m_unloading) {
        setRoutingJson(compact(m_routingAsk.state(QStringLiteral("error"), QStringLiteral("failed"))));
        return;
    }
    const int n = m_routingAsk.number;
    ++m_requesting;
    modules().bind_intents(kIntentsModule).requestAsyncResult(kRoutingIntent, QStringLiteral("{}"),
        [this, n](logos::AsyncResult<QString> reply) {
            --m_requesting;
            IntentAsk::Open stale;
            const QJsonObject s = m_routingAsk.requested(n, reply.ok(), parseObject(reply.value), &stale);
            // Replaced meanwhile, or the app closing: what intents_module took is withdrawn.
            withdraw(stale);
            finishUnload();
            if (s.isEmpty())
                return;
            setRoutingJson(compact(s));
            if (s.value(QStringLiteral("state")).toString() == QLatin1String("waiting"))
                fetchRouting(m_routingAsk.handle);
        },
        Timeout(kIntentCallMs));
}

void EthRpcUiBackend::fetchRouting(const QString &handle)
{
    if (handle.isEmpty() || handle != m_routingAsk.handle || !isContextReady())
        return;
    modules().bind_intents(kIntentsModule).resultAsyncResult(handle, m_routingAsk.receipt,
        [this, handle](logos::AsyncResult<QString> reply) {
            const QJsonObject s = m_routingAsk.resulted(handle, reply.ok(), parseObject(reply.value));
            if (!s.isEmpty())
                setRoutingJson(compact(s));
        },
        Timeout(kIntentCallMs));
}

void EthRpcUiBackend::withdraw(const IntentAsk::Open &open)
{
    if (open.handle.isEmpty() || !isContextReady())
        return;
    // While the app closes, the unload waits for intents_module to take each withdrawal.
    if (m_unloading) {
        ++m_withdrawing;
        modules().bind_intents(kIntentsModule).cancelAsyncResult(open.handle, open.receipt,
            [this](logos::AsyncResult<QString>) {
                --m_withdrawing;
                finishUnload();
            },
            Timeout(kUnloadCallMs));
        return;
    }
    modules().bind_intents(kIntentsModule).cancelAsyncResult(open.handle, open.receipt,
        [](logos::AsyncResult<QString>) {}, Timeout(kIntentCallMs));
}

LogosShutdown EthRpcUiBackend::aboutToUnload()
{
    // Nobody is left here to hear the routing ask's answer: it is withdrawn. One whose request()
    // call is still on its way is withdrawn when its reply brings the handle, within that call's
    // budget. The unload waits for all of it, and for the answers to evm.rpc.configure: those
    // already sent, and those to deliveries taken but not yet answered, or taken during the
    // unload. Every call has a Timeout, so the wait ends. The provider isn't told: what it shows
    // stays up.
    m_unloading = true;
    m_verdictPoll.stop();
    withdraw(m_routingAsk.drop());
    m_unloadWaits = m_requesting > 0 || m_withdrawing > 0 || m_answering > 0;
    if (m_unloadWaits) {
        qInfo().noquote() << "eth_rpc_ui: closing once intents_module has answered" << m_requesting
                          << "request(s) on their way," << m_withdrawing << "withdrawal(s) and"
                          << m_answering << "answer(s)";
        return LogosShutdown::Asynchronous;
    }
    m_unloadDone = true;
    return LogosShutdown::Synchronous;
}

// unloadFinished() runs once, after the last reply. After that a delivery is refused.
void EthRpcUiBackend::finishUnload()
{
    if (!m_unloadWaits || m_requesting > 0 || m_withdrawing > 0 || m_answering > 0)
        return;
    m_unloadWaits = false;
    m_unloadDone = true;
    unloadFinished();
}

// A hand-off: being brought here was the whole request, so an answer intents_module doesn't
// take is logged, not tried again. A refusal is final: it no longer holds the delivery.
// The delivery is counted from deliver() until this answer's call has ended.
void EthRpcUiBackend::respondIntent(const QString &dispatch, bool ok, const QString &error,
                                    int timeoutMs)
{
    const auto answered = [this] {
        --m_answering;
        finishUnload();
    };
    if (dispatch.isEmpty()) {
        answered();
        return;
    }
    if (!isContextReady()) {
        qWarning().noquote() << "eth_rpc_ui: the answer to" << kConfigureIntent << dispatch
                             << "was not sent: no intents_module";
        answered();
        return;
    }
    modules().bind_intents(kIntentsModule).respondAsyncResult(dispatch, ok, QStringLiteral("{}"),
        ok ? QString() : error,
        [dispatch, answered](logos::AsyncResult<QString> reply) {
            if (!reply.ok() || !replyOk(reply.value))
                qWarning().noquote() << "eth_rpc_ui: intents_module did not take the answer to"
                                     << kConfigureIntent << dispatch << "-"
                                     << (reply.ok() ? QStringLiteral("refused: ") + reply.value
                                                    : QStringLiteral("no reply"));
            answered();
        },
        Timeout(timeoutMs));
}
