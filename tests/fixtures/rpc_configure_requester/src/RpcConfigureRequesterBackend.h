#pragma once

#include "logos_module_context.h"
#include "rep_RpcConfigureRequester_source.h"

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>

// Asks intents_module for evm.rpc.configure on a click in its view, and shows
// how the newest request ended. Provides evm.verified_routing.operate, answering
// as setAnswer() said, ok by default.
class RpcConfigureRequesterBackend : public RpcConfigureRequesterSimpleSource,
                                     public LogosModuleContext {
    Q_OBJECT
public:
    explicit RpcConfigureRequesterBackend(QObject* parent = nullptr)
        : RpcConfigureRequesterSimpleSource(parent) {}

    void ask() override;
    void setAnswer(QString intent, bool ok, QString error) override;
    void answerHeld(bool ok, QString error) override;

    // intents_module's delivery; the generated glue lets no one else call it.
    QString deliver(const QString& dispatch, const QString& intent, const QString& paramsJson,
                    const QString& requester);

protected:
    void onContextReady() override;

private:
    void fetchResult(const QString& handle);
    void setOutcome(const QString& outcome);
    void respond(const QString& dispatch, bool ok, const QString& error);

    int m_number = 0;
    QString m_handle;
    QString m_receipt;
    QHash<QString, QPair<bool, QString>> m_answers;
    QStringList m_held;
};
