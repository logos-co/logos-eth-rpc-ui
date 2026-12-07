#pragma once

// The logos_sdk.h logos-module-builder generates for eth_rpc_ui_backend, faked: the calls
// EthRpcUiBackend makes, with the generated signatures (`nix build .#generate`). eth_rpc_module
// and beacon_api_module name each call; they answer list_chain_configs() with one chain, the
// other synchronous calls with an empty reply, verified_proxy_status() at once with nothing, and
// no other asynchronous call. intents_module records each respond and answers it, from the event loop or,
// while holdResponds, when the test releases it, with the next of the test's answers (taken,
// once they run out); request(), result() and cancel() wait for the test to answer them, and the
// test fires the settled event and the subscription's status. The answers are
// posted to `events`, so those still pending when a test ends go with it rather than reach the
// next test's backend.

#include <QCoreApplication>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <cstdint>
#include <functional>
#include <string>

#include "logos_module_context.h"

struct Timeout {
    Timeout() = default;
    explicit Timeout(int ms) : ms(ms) {}
    int ms = 0;
};

namespace logos {
struct CallError {
    std::string code;
    std::string message;
    std::string origin;
    bool ok() const { return code.empty(); }
};
template <typename T>
struct AsyncResult {
    T value{};
    CallError error;
    bool ok() const { return error.ok(); }
};
enum class SubStatus { Armed = 1, Lost = 2, Abandoned = 3, Held = 4 };
} // namespace logos

// Every call is named in `calls`, "<module>.<method>"; the events' handlers are kept to fire.
struct EthRpcModule {
    QStringList calls;
    std::function<void(int)> chainConfigChanged;
    std::function<void(const QString&)> networkScopeChanged;
    // list_chain_configs() answers this: one chain, so the verdict poll has one to read.
    QString chainConfigs = QStringLiteral(R"({"ok":true,"scope":"mainnets","chains":[{"chainId":1}]})");
    QObject events;

    template <typename F> bool onChain_config_changed(F f) { chainConfigChanged = f; return true; }
    template <typename F> bool onNetwork_scope_changed(F f) { networkScopeChanged = f; return true; }
    QString call(const char* name) { calls << QString::fromLatin1(name); return {}; }
    template <typename... A> QString init_defaults(A&&...) { return call("init_defaults"); }
    template <typename... A> QString list_chain_configs(A&&...) { call("list_chain_configs"); return chainConfigs; }
    template <typename... A> QString patch_chain_endpoint(A&&...) { return call("patch_chain_endpoint"); }
    template <typename... A> QString set_chain_enabled(A&&...) { return call("set_chain_enabled"); }
    template <typename... A> QString set_network_scope(A&&...) { return call("set_network_scope"); }
    template <typename... A> QString patch_chain_metadata(A&&...) { return call("patch_chain_metadata"); }
    template <typename... A> QString set_verified_proxy_mode(A&&...) { return call("set_verified_proxy_mode"); }
    template <typename... A> QString patch_chain_transport(A&&...) { return call("patch_chain_transport"); }
    template <typename... A> bool remove_chain_config(A&&...) { call("remove_chain_config"); return false; }
    template <typename... A> void verify_chain_idAsyncResult(A&&...) { call("verify_chain_id"); }
    // Answers at once, with nothing: the verdict poll's next tick reads again.
    template <typename Cb, typename... A> void verified_proxy_statusAsyncResult(int, Cb cb, A&&...) {
        call("verified_proxy_status");
        QMetaObject::invokeMethod(&events, [cb] { cb(logos::AsyncResult<QString>{}); }, Qt::QueuedConnection);
    }
};

struct BeaconApiModule {
    QStringList calls;
    std::function<void(int)> beaconConfigChanged;

    template <typename F> bool onBeacon_config_changed(F f) { beaconConfigChanged = f; return true; }
    QString call(const char* name) { calls << QString::fromLatin1(name); return {}; }
    template <typename... A> QString init_defaults(A&&...) { return call("init_defaults"); }
    template <typename... A> QString get_beacon_config(A&&...) { return call("get_beacon_config"); }
    template <typename... A> QString list_providers(A&&...) { return call("list_providers"); }
    template <typename... A> QString add_provider(A&&...) { return call("add_provider"); }
    template <typename... A> QString set_provider_enabled(A&&...) { return call("set_provider_enabled"); }
    template <typename... A> QString remove_provider(A&&...) { return call("remove_provider"); }
    template <typename... A> QString set_beacon_config(A&&...) { return call("set_beacon_config"); }
    template <typename... A> void provider_healthAsyncResult(A&&...) { call("provider_health"); }
};

struct Intents {
    // How intents_module answers a respond: it takes it, refuses it (it no longer holds the
    // delivery), or the call fails (no reply within its timeout).
    enum class Answer { Taken, Refused, CallFailed };
    struct Respond {
        QString dispatch;
        bool ok;
        QString error;
    };
    using Callback = std::function<void(logos::AsyncResult<QString>)>;

    struct State {
        QList<Answer> answers;   // for the next responds, in order
        QList<Respond> responds;
        bool holdResponds = false;
        QList<std::function<void()>> heldResponds;
        QList<Callback> requests, cancels;  // request() and cancel() calls, waiting for answers
        QList<QPair<QString, Callback>> results;  // result() calls, by handle
        std::function<void(const QString&)> settled;
        std::function<void(logos::SubStatus, std::uint64_t)> subscriptionStatus;
        QObject events;
    };
    State* state = nullptr;

    template <typename F> bool onSettled(F f) { state->settled = f; return true; }
    template <typename F> void onSubscriptionStatus(F f) { state->subscriptionStatus = f; }

    void respondAsyncResult(const QString& dispatch, bool ok, const QString&, const QString& error,
                            Callback callback, Timeout = Timeout()) {
        state->responds.append({dispatch, ok, error});
        const Answer a = state->answers.isEmpty() ? Answer::Taken : state->answers.takeFirst();
        logos::AsyncResult<QString> r;
        if (a == Answer::CallFailed) r.error = {"call_failed", "timed out", "intents_module"};
        else r.value = a == Answer::Taken ? QStringLiteral("{\"ok\":true}") : QStringLiteral("{\"ok\":false}");
        if (state->holdResponds) state->heldResponds.append([callback, r] { callback(r); });
        else QMetaObject::invokeMethod(&state->events, [callback, r] { callback(r); }, Qt::QueuedConnection);
    }
    void requestAsyncResult(const QString&, const QString&, Callback callback, Timeout = Timeout()) {
        state->requests.append(callback);
    }
    void resultAsyncResult(const QString& handle, const QString&, Callback callback, Timeout = Timeout()) {
        state->results.append({handle, callback});
    }
    void cancelAsyncResult(const QString&, const QString&, Callback callback, Timeout = Timeout()) {
        state->cancels.append(callback);
    }
};

struct LogosModules {
    EthRpcModule eth_rpc_module;
    BeaconApiModule beacon_api_module;
    Intents::State intents;

    Intents bind_intents(const QString&) { return Intents{&intents}; }

    void releaseRespond() {
        if (!intents.heldResponds.isEmpty()) intents.heldResponds.takeFirst()();
    }
    // Answers the oldest request() with a handle intents_module took.
    void answerRequest(const QString& handle = QStringLiteral("h-1")) {
        logos::AsyncResult<QString> r;
        r.value = QStringLiteral(R"({"ok":true,"handle":"%1","receipt":"r-%1"})").arg(handle);
        if (!intents.requests.isEmpty()) intents.requests.takeFirst()(r);
    }
    // Answers the oldest result() with `reply`, intents_module's JSON.
    void answerResult(const QString& reply) {
        logos::AsyncResult<QString> r;
        r.value = reply;
        if (!intents.results.isEmpty()) intents.results.takeFirst().second(r);
    }
    void answerCancel() {
        logos::AsyncResult<QString> r;
        r.value = QStringLiteral(R"({"ok":true})");
        if (!intents.cancels.isEmpty()) intents.cancels.takeFirst()(r);
    }
};
