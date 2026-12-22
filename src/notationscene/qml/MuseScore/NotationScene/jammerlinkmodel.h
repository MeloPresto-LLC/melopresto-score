// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC
#pragma once

#include <QObject>
#include <qqmlintegration.h>

#include "async/asyncable.h"
#include "modularity/ioc.h"

#include "notationscene/imidiinputoutputcontroller.h"

namespace mu::notation {
/// Thin QML-facing adapter over the single `JammerTransportController`
/// instance owned by `MidiInputOutputController`. Translates its C++ enums
/// to plain strings so QML can bind and compare without enum registration,
/// and performs the side effects a `RemediationKind` fix button requests
/// (opening the Microsoft Store listing, copying a shell command, or
/// returning a setup-note body for inline display) without introducing any
/// new backend transport semantics.
class JammerLinkModel : public QObject, public muse::async::Asyncable
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString stateName READ stateName NOTIFY stateChanged)
    Q_PROPERTY(QString phoneKind READ phoneKind NOTIFY stateChanged)
    Q_PROPERTY(QString selectedTransport READ selectedTransport NOTIFY stateChanged)
    Q_PROPERTY(QString activeTransport READ activeTransport NOTIFY stateChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(bool cablePresent READ cablePresent NOTIFY stateChanged)
    Q_PROPERTY(bool usbOffer READ usbOffer NOTIFY stateChanged)

    Q_PROPERTY(QString diagnosticMessage READ diagnosticMessage NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticCode READ diagnosticCode NOTIFY diagnosticChanged)
    Q_PROPERTY(QString diagnosticOs READ diagnosticOs NOTIFY diagnosticChanged)
    Q_PROPERTY(QString remediationKind READ remediationKind NOTIFY diagnosticChanged)
    Q_PROPERTY(QString remediationPayload READ remediationPayload NOTIFY diagnosticChanged)
    Q_PROPERTY(QString remediationButtonText READ remediationButtonText NOTIFY diagnosticChanged)

    Q_PROPERTY(bool canRetryUsb READ canRetryUsb NOTIFY actionsChanged)
    Q_PROPERTY(bool canSwitchToWifi READ canSwitchToWifi NOTIFY actionsChanged)
    Q_PROPERTY(bool canCheckAgain READ canCheckAgain NOTIFY actionsChanged)
    Q_PROPERTY(bool canDisconnect READ canDisconnect NOTIFY actionsChanged)
    Q_PROPERTY(bool canUseUsb READ canUseUsb NOTIFY actionsChanged)

    muse::GlobalInject<IMidiInputOutputController> midiInputOutputController;

public:
    explicit JammerLinkModel(QObject* parent = nullptr);

    Q_INVOKABLE void load();

    QString stateName() const;
    QString phoneKind() const;
    QString selectedTransport() const;
    QString activeTransport() const;
    bool connecting() const;
    bool cablePresent() const;
    bool usbOffer() const;

    QString diagnosticMessage() const;
    QString diagnosticCode() const;
    QString diagnosticOs() const;
    QString remediationKind() const;
    QString remediationPayload() const;
    QString remediationButtonText() const;

    bool canRetryUsb() const;
    bool canSwitchToWifi() const;
    bool canCheckAgain() const;
    bool canDisconnect() const;
    bool canUseUsb() const;

    Q_INVOKABLE void selectUsb();
    Q_INVOKABLE void selectWifi();
    Q_INVOKABLE void retryUsb();
    Q_INVOKABLE void switchToWifi();
    Q_INVOKABLE void checkAgain();
    Q_INVOKABLE void useUsb();
    Q_INVOKABLE void disconnectLink();

    /// Performs the single fix button's action for the current
    /// `remediationKind`/`remediationPayload` (opens the Microsoft Store
    /// listing, copies a shell command, forwards Retry USB / Switch to
    /// Wi-Fi / Use USB / Check again to the controller). Returns inline
    /// follow-up text to display in the popover (a confirmation, or the
    /// full body of a `ShowSetupNote`); empty when there is nothing to show.
    Q_INVOKABLE QString applyRemediation();

signals:
    void stateChanged();
    void diagnosticChanged();
    void actionsChanged();
    /// Tools > MeloPresto Jammer link ("Pair MeloPresto Jammer") was chosen;
    /// the pill should open its connection popover.
    void popoverOpenRequested();

private:
    JammerTransportController* controller() const;
    static QString transportName(int transportEnumValue);
    static QString remediationKindName(int remediationEnumValue);
    static QString setupNoteText(const QString& noteId);

    bool m_signalsConnected = false;
};
}
