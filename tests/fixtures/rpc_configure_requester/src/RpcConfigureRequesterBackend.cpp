#include "RpcConfigureRequesterBackend.h"

#include "logos_sdk.h"

#include <QJsonDocument>
#include <QJsonObject>

namespace {
const QString kIntents = QStringLiteral("intents_module");
constexpr int kCallMs = 10000;

QJsonObject parse(const QString& v) { return QJsonDocument::fromJson(v.toUtf8()).object(); }
}

void RpcConfigureRequesterBackend::onContextReady() {
    modules().bind_intents(kIntents).onSettled([this](const QString& handle) {
        QMetaObject::invokeMethod(this, [this, handle] { fetchResult(handle); }, Qt::QueuedConnection);
    });
}

void RpcConfigureRequesterBackend::ask() {
    ++m_number;
    m_handle.clear();
    m_receipt.clear();
    setOutcome(QStringLiteral("asking"));
    if (!isContextReady()) { setOutcome(QStringLiteral("no intents_module")); return; }

    const int number = m_number;
    modules().bind_intents(kIntents).requestAsyncResult(QStringLiteral("evm.rpc.configure"),
        QStringLiteral("{}"),
        [this, number](logos::AsyncResult<QString> reply) {
            if (number != m_number) return;
            const QJsonObject r = parse(reply.value);
            if (!reply.ok() || !r.value(QStringLiteral("ok")).toBool()) {
                setOutcome(QStringLiteral("refused: ") + r.value(QStringLiteral("error")).toString());
                return;
            }
            m_handle = r.value(QStringLiteral("handle")).toString();
            m_receipt = r.value(QStringLiteral("receipt")).toString();
            setOutcome(QStringLiteral("waiting"));
            fetchResult(m_handle);  // it may have settled before this reply
        },
        Timeout(kCallMs));
}

void RpcConfigureRequesterBackend::fetchResult(const QString& handle) {
    if (handle.isEmpty() || handle != m_handle || !isContextReady()) return;
    const int number = m_number;
    modules().bind_intents(kIntents).resultAsyncResult(handle, m_receipt,
        [this, number](logos::AsyncResult<QString> reply) {
            if (number != m_number) return;
            const QJsonObject r = parse(reply.value);
            if (r.value(QStringLiteral("state")).toString() != QStringLiteral("settled")) return;
            const QJsonObject result = r.value(QStringLiteral("result")).toObject();
            setOutcome(result.value(QStringLiteral("ok")).toBool()
                           ? QStringLiteral("ok")
                           : QStringLiteral("error: ") + result.value(QStringLiteral("error")).toString());
        },
        Timeout(kCallMs));
}

void RpcConfigureRequesterBackend::setAnswer(QString intent, bool ok, QString error) {
    m_answers.insert(intent, qMakePair(ok, error));
}

QString RpcConfigureRequesterBackend::deliver(const QString& dispatch, const QString& intent,
                                              const QString& paramsJson, const QString& requester) {
    const QJsonObject last{{QStringLiteral("intent"), intent},
                           {QStringLiteral("params"), parse(paramsJson)},
                           {QStringLiteral("requester"), requester}};
    setLastJson(QString::fromUtf8(QJsonDocument(last).toJson(QJsonDocument::Compact)));
    setDelivered(delivered() + 1);
    const QPair<bool, QString> answer = m_answers.value(intent, qMakePair(true, QString()));
    if (!answer.first && answer.second == QLatin1String("hold")) {
        m_held << dispatch;
        return QStringLiteral("{\"ok\":true}");
    }
    // Answered after this call returns: intents_module takes the delivery first.
    QMetaObject::invokeMethod(this, [this, dispatch, answer] { respond(dispatch, answer.first, answer.second); },
                              Qt::QueuedConnection);
    return QStringLiteral("{\"ok\":true}");
}

void RpcConfigureRequesterBackend::answerHeld(bool ok, QString error) {
    const QStringList held = m_held;
    m_held.clear();
    for (const QString& dispatch : held) respond(dispatch, ok, error);
}

void RpcConfigureRequesterBackend::respond(const QString& dispatch, bool ok, const QString& error) {
    if (!isContextReady()) return;
    modules().bind_intents(kIntents).respondAsync(dispatch, ok, QStringLiteral("{}"), ok ? QString() : error,
        [this](QString reply) {
            setLastRespond(parse(reply).value(QStringLiteral("ok")).toBool() ? QStringLiteral("taken")
                                                                           : QStringLiteral("refused"));
            setResponds(responds() + 1);
        },
        Timeout(kCallMs));
}

void RpcConfigureRequesterBackend::setOutcome(const QString& outcome) {
    setStatus(QStringLiteral("#%1 %2").arg(m_number).arg(outcome));
}
