// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC
#include "jammerlinkmodel.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QMetaEnum>
#include <QtGlobal>
#include <QUrl>

#include "notationscene/jammertransportcontroller.h"

using namespace mu::notation;

JammerLinkModel::JammerLinkModel(QObject* parent)
    : QObject(parent)
{
}

void JammerLinkModel::load()
{
    if (m_signalsConnected) {
        return;
    }
    JammerTransportController* c = controller();
    if (!c) {
        return;
    }
    connect(c, &JammerTransportController::stateChanged, this, &JammerLinkModel::stateChanged);
    connect(c, &JammerTransportController::selectedTransportChanged, this, &JammerLinkModel::stateChanged);
    connect(c, &JammerTransportController::activeTransportChanged, this, &JammerLinkModel::stateChanged);
    connect(c, &JammerTransportController::diagnosticChanged, this, &JammerLinkModel::diagnosticChanged);
    connect(c, &JammerTransportController::availableActionsChanged, this, &JammerLinkModel::actionsChanged);

    if (midiInputOutputController.get()) {
        midiInputOutputController()->jammerLinkPopoverRequested().onNotify(this, [this]() {
            emit popoverOpenRequested();
        });
    }

    m_signalsConnected = true;
}

JammerTransportController* JammerLinkModel::controller() const
{
    return midiInputOutputController.get() ? midiInputOutputController()->jammerTransportController() : nullptr;
}

QString JammerLinkModel::transportName(int transportEnumValue)
{
    switch (static_cast<JammerTransportController::Transport>(transportEnumValue)) {
    case JammerTransportController::Transport::Usb: return QStringLiteral("USB");
    case JammerTransportController::Transport::Wifi: return QStringLiteral("Wi-Fi");
    case JammerTransportController::Transport::None: break;
    }
    return QStringLiteral("None");
}

QString JammerLinkModel::remediationKindName(int remediationEnumValue)
{
    const QMetaEnum meta = QMetaEnum::fromType<JammerTransportController::RemediationKind>();
    const char* key = meta.valueToKey(remediationEnumValue);
    return key ? QString::fromLatin1(key) : QStringLiteral("None");
}

QString JammerLinkModel::stateName() const
{
    JammerTransportController* c = controller();
    return c ? c->stateName() : QStringLiteral("Disconnected");
}

QString JammerLinkModel::phoneKind() const
{
    JammerTransportController* c = controller();
    return (c && c->phoneKind() == JammerTransportController::PhoneKind::Android) ? QStringLiteral("Android") : QStringLiteral(
        "iPhone");
}

QString JammerLinkModel::selectedTransport() const
{
    JammerTransportController* c = controller();
    return c ? transportName(int(c->selectedTransport())) : QStringLiteral("None");
}

QString JammerLinkModel::activeTransport() const
{
    JammerTransportController* c = controller();
    return c ? transportName(int(c->activeTransport())) : QStringLiteral("None");
}

bool JammerLinkModel::connecting() const
{
    JammerTransportController* c = controller();
    return c && c->connecting();
}

bool JammerLinkModel::cablePresent() const
{
    JammerTransportController* c = controller();
    return c && c->cablePresent();
}

bool JammerLinkModel::usbOffer() const
{
    JammerTransportController* c = controller();
    return c && c->usbOffer();
}

QString JammerLinkModel::diagnosticMessage() const
{
    JammerTransportController* c = controller();
    return c ? c->diagnosticMessage() : QString();
}

QString JammerLinkModel::diagnosticCode() const
{
    JammerTransportController* c = controller();
    return c ? c->diagnosticCode() : QString();
}

QString JammerLinkModel::diagnosticOs() const
{
    JammerTransportController* c = controller();
    return c ? c->diagnosticOs() : QString();
}

QString JammerLinkModel::remediationKind() const
{
    JammerTransportController* c = controller();
    return c ? remediationKindName(int(c->remediationKind())) : QStringLiteral("None");
}

QString JammerLinkModel::remediationPayload() const
{
    JammerTransportController* c = controller();
    return c ? c->remediationPayload() : QString();
}

QString JammerLinkModel::remediationButtonText() const
{
    const QString kind = remediationKind();
    if (kind == QStringLiteral("OpenMicrosoftStore")) {
        return QStringLiteral("Open Microsoft Store");
    }
    if (kind == QStringLiteral("CopyCommand")) {
        return QStringLiteral("Copy command");
    }
    if (kind == QStringLiteral("ShowSetupNote")) {
        return QStringLiteral("Show me how");
    }
    if (kind == QStringLiteral("RetryUsb")) {
        return QStringLiteral("Retry USB");
    }
    if (kind == QStringLiteral("SwitchToWifi")) {
        return QStringLiteral("Switch to Wi-Fi");
    }
    if (kind == QStringLiteral("UseUsb")) {
        return QStringLiteral("Use USB");
    }
    if (kind == QStringLiteral("CheckAgain")) {
        return QStringLiteral("Check again");
    }
    return QString();
}

bool JammerLinkModel::canRetryUsb() const
{
    JammerTransportController* c = controller();
    return c && c->canRetryUsb();
}

bool JammerLinkModel::canSwitchToWifi() const
{
    JammerTransportController* c = controller();
    return c && c->canSwitchToWifi();
}

bool JammerLinkModel::canCheckAgain() const
{
    JammerTransportController* c = controller();
    return c && c->canCheckAgain();
}

bool JammerLinkModel::canDisconnect() const
{
    JammerTransportController* c = controller();
    return c && c->canDisconnect();
}

bool JammerLinkModel::canUseUsb() const
{
    JammerTransportController* c = controller();
    return c && c->canUseUsb();
}

void JammerLinkModel::selectUsb()
{
    if (JammerTransportController* c = controller()) {
        c->selectTransport(JammerTransportController::Transport::Usb);
    }
}

void JammerLinkModel::selectWifi()
{
    if (JammerTransportController* c = controller()) {
        c->selectTransport(JammerTransportController::Transport::Wifi);
    }
}

void JammerLinkModel::retryUsb()
{
    if (JammerTransportController* c = controller()) {
        c->retryUsb();
    }
}

void JammerLinkModel::switchToWifi()
{
    if (JammerTransportController* c = controller()) {
        c->switchToWifi();
    }
}

void JammerLinkModel::checkAgain()
{
    if (JammerTransportController* c = controller()) {
        c->checkAgain();
    }
}

void JammerLinkModel::useUsb()
{
    if (JammerTransportController* c = controller()) {
        c->useUsb();
    }
}

void JammerLinkModel::disconnectLink()
{
    if (JammerTransportController* c = controller()) {
        c->disconnect();
    }
}

QString JammerLinkModel::setupNoteText(const QString& noteId)
{
    const bool inSnap = qEnvironmentVariableIsSet("SNAP");
    if (inSnap) {
        if (noteId == QStringLiteral("linux-usbmuxd-sandbox")) {
            return QStringLiteral(
                "Snap: run \"sudo snap connect melopresto-score:usbmuxd-socket\", then restart MeloPresto Score and "
                "reconnect the USB cable.");
        }
        if (noteId == QStringLiteral("linux-alsa-rawmidi-udev")) {
            return QStringLiteral(
                "Snap: run \"sudo snap connect melopresto-score:alsa\", then restart MeloPresto Score and reconnect the "
                "USB cable. If permission is still denied on Linux, add your user to the \"audio\" group (or add a udev "
                "rule granting uaccess on /dev/snd/midi* and /dev/snd/seq).");
        }
    }

    static const QHash<QString, QString> notes {
        { QStringLiteral("linux-usbmuxd-sandbox"),
          QStringLiteral(
              "Flatpak: run \"flatpak override --user --filesystem=/var/run/usbmuxd:ro com.melopresto.score\" so the sandbox can "
              "reach the host usbmuxd socket. Snap: run \"sudo snap connect melopresto-score:usbmuxd-socket\", then restart "
              "MeloPresto Score and reconnect the USB cable.") },
        { QStringLiteral("linux-alsa-rawmidi-udev"),
          QStringLiteral(
              "Add your user to the \"audio\" group (or add a udev rule granting uaccess on /dev/snd/midi* and /dev/snd/seq), then "
              "reconnect the USB cable. On Snap, run \"sudo snap connect melopresto-score:alsa\" if it is not already connected, "
              "then restart MeloPresto Score.") },
        { QStringLiteral("linux-flatpak-device-access"),
          QStringLiteral(
              "Run \"flatpak override --user --device=all com.melopresto.score\", then restart MeloPresto™ Score.") },
        { QStringLiteral("score-sandbox-usb-access"),
          QStringLiteral(
              "This Score package's sandbox refused opening the host usbmuxd socket. Check its package permissions, or use the "
              "Developer ID / unconfined desktop build.") },
    };
    return notes.value(noteId);
}

QString JammerLinkModel::applyRemediation()
{
    JammerTransportController* c = controller();
    if (!c) {
        return QString();
    }
    const QString kind = remediationKind();
    const QString payload = c->remediationPayload();

    if (kind == QStringLiteral("OpenMicrosoftStore")) {
        QDesktopServices::openUrl(QUrl(payload));
        return QString();
    }
    if (kind == QStringLiteral("CopyCommand")) {
        if (QClipboard* clipboard = QGuiApplication::clipboard()) {
            clipboard->setText(payload);
        }
        return QStringLiteral("Copied to the clipboard: %1").arg(payload);
    }
    if (kind == QStringLiteral("ShowSetupNote")) {
        return setupNoteText(payload);
    }
    if (kind == QStringLiteral("RetryUsb")) {
        c->retryUsb();
    } else if (kind == QStringLiteral("SwitchToWifi")) {
        c->switchToWifi();
    } else if (kind == QStringLiteral("UseUsb")) {
        c->useUsb();
    } else if (kind == QStringLiteral("CheckAgain")) {
        c->checkAgain();
    }
    return QString();
}
