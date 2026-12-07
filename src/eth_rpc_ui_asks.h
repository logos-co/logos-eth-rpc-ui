#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

// The requests this app's backend makes through intents_module, from the ask to its answer.
// Pure (QtCore only): the backend makes the calls and publishes what this decides. Kept the
// same as eth_wallet_ui's src/eth_wallet_ui_asks.h, which its doctests/test_asks.cpp tables.
//
// What the view reads is `{ n, state, error?, data? }` plus whatever the ask was opened with:
// `state` is asking, waiting, ok or error, and `error` is intents_module's code (unavailable,
// not_declared, bad_request, cancelled, timeout or failed). UI words stay in the view.

struct IntentAsk {
    // A request still open in intents_module, to withdraw.
    struct Open {
        QString handle;
        QString receipt;
    };

    int number = 0;      // the newest request
    QString handle;      // while it waits
    QString receipt;
    QJsonObject with;    // what the ask was opened with, echoed in every state

    // A new request. Returns the one it replaces, if that one is still open: it is withdrawn,
    // and an answer it still gets is about a request nobody is waiting for.
    Open begin(const QJsonObject &opened = QJsonObject())
    {
        const Open was{handle, receipt};
        ++number;
        handle.clear();
        receipt.clear();
        with = opened;
        return was;
    }

    // Nothing waits on the open request any more. Returns it, to withdraw.
    Open drop()
    {
        const Open was{handle, receipt};
        ++number;
        handle.clear();
        receipt.clear();
        return was;
    }

    QJsonObject state(const QString &s, const QString &error = QString()) const
    {
        QJsonObject o = with;
        o.insert(QStringLiteral("n"), number);
        o.insert(QStringLiteral("state"), s);
        if (!error.isEmpty())
            o.insert(QStringLiteral("error"), error);
        return o;
    }

    // intents_module's reply to request() number `n`; `callOk` false when it didn't answer.
    // Returns the state to publish, or an empty object when the reply is about a request a
    // newer one replaced: then `*stale` names it, to withdraw.
    QJsonObject requested(int n, bool callOk, const QJsonObject &reply, Open *stale)
    {
        const bool taken = callOk && reply.value(QStringLiteral("ok")).toBool();
        if (n != number) {
            if (taken)
                *stale = {reply.value(QStringLiteral("handle")).toString(),
                          reply.value(QStringLiteral("receipt")).toString()};
            return QJsonObject();
        }
        if (!callOk)
            return state(QStringLiteral("error"), QStringLiteral("failed"));
        if (!taken) {
            const QString why = reply.value(QStringLiteral("error")).toString();
            return state(QStringLiteral("error"), why.isEmpty() ? QStringLiteral("failed") : why);
        }
        handle = reply.value(QStringLiteral("handle")).toString();
        receipt = reply.value(QStringLiteral("receipt")).toString();
        if (handle.isEmpty())
            return state(QStringLiteral("error"), QStringLiteral("failed"));
        return state(QStringLiteral("waiting"));
    }

    // intents_module's reply to result() for `h`. Empty while the request is pending, and for
    // a handle that is not the open one. A reply that isn't a result (intents_module
    // restarted and forgot the handle, or didn't answer) ends the request as failed, once.
    QJsonObject resulted(const QString &h, bool callOk, const QJsonObject &reply)
    {
        if (h.isEmpty() || h != handle)
            return QJsonObject();
        if (callOk && reply.value(QStringLiteral("ok")).toBool()
            && reply.value(QStringLiteral("state")).toString() != QLatin1String("settled"))
            return QJsonObject();
        handle.clear();
        receipt.clear();
        if (!callOk || !reply.value(QStringLiteral("ok")).toBool())
            return state(QStringLiteral("error"), QStringLiteral("failed"));
        const QJsonObject result = reply.value(QStringLiteral("result")).toObject();
        if (result.value(QStringLiteral("ok")).toBool()) {
            QJsonObject s = state(QStringLiteral("ok"));
            if (result.contains(QStringLiteral("data")))
                s.insert(QStringLiteral("data"), result.value(QStringLiteral("data")));
            return s;
        }
        const QString why = result.value(QStringLiteral("error")).toString();
        return state(QStringLiteral("error"), why.isEmpty() ? QStringLiteral("failed") : why);
    }

    // intents_module started over: the open request went with it and never settles, so it
    // ends as failed. Empty when none was open; one still being asked hears its own reply.
    QJsonObject restarted()
    {
        if (handle.isEmpty())
            return QJsonObject();
        handle.clear();
        receipt.clear();
        return state(QStringLiteral("error"), QStringLiteral("failed"));
    }
};
