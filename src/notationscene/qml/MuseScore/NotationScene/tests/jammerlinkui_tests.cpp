// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest/QTest>

#include "modularity/ioc.h"
#include "notationscene/imidiinputoutputcontroller.h"
#include "notationscene/jammertransportcontroller.h"
#include "notationscene/qml/MuseScore/NotationScene/jammerlinkmodel.h"

using namespace mu::notation;

namespace {
muse::GlobalInject<IMidiInputOutputController> s_midiInputOutputController;

JammerTransportController* testController()
{
    return s_midiInputOutputController()->jammerTransportController();
}

/// Resets the shared test controller to a fresh session for the given phone
/// kind / host OS, matching the construction pattern already exercised by
/// jammertransportcontroller_tests.cpp.
void resetController(JammerTransportController::PhoneKind phone, const QString& hostOs)
{
    testController()->initializeSession(QStringLiteral("jammerlinkui-test"), phone, QStringLiteral("{}"), hostOs);
}

QQmlEngine* sharedEngine()
{
    static QQmlEngine* engine = nullptr;
    if (!engine) {
        engine = new QQmlEngine;
        const QVariantMap theme {
            { "accentColor", QColor(0xC9, 0xA4, 0x4C) }, { "accentOpacityNormal", 1.0 }, { "bodyFont", QFont() },
            { "bodyBoldFont", QFont() }, { "largeBodyFont", QFont() }, { "largeBodyBoldFont", QFont() },
            { "borderWidth", 1 }, { "buttonColor", QColor(0xF6, 0xEF, 0xE2) }, { "buttonOpacityHit", 1.0 },
            { "buttonOpacityHover", 1.0 }, { "buttonOpacityNormal", 1.0 }, { "defaultButtonSize", 28 },
            { "fontPrimaryColor", QColor(0x4A, 0x22, 0x20) }, { "iconsFont", QFont() }, { "itemOpacityDisabled", 0.5 },
            { "linkColor", QColor(Qt::blue) }, { "navCtrlBorderWidth", 1 }, { "popupBackgroundColor", QColor(0xF6, 0xEF, 0xE2) },
            { "strokeColor", QColor(0x4A, 0x22, 0x20) }, { "textFieldColor", QColor(Qt::white) },
        };
        // FlatButton calls ui.tooltip.show()/hide() on hover changes during the
        // offscreen render; give it a no-op rather than a missing property.
        const QJSValue tooltip = engine->evaluate(QStringLiteral("({ show: function() {}, hide: function() {} })"));
        engine->rootContext()->setContextProperty(
            "ui", QVariantMap { { "theme", theme }, { "rootItem", QVariant() }, { "tooltip", QVariant::fromValue(tooltip) } });
        engine->globalObject().setProperty("qsTrc", engine->evaluate("(function(context, text) { return text; })"));
        engine->addImportPath("qrc:/qt/qml");
    }
    return engine;
}

/// Renders a top-level QML component offscreen into a window the given size
/// and returns the grabbed image (automated sensory evidence, mirroring the
/// pattern already used for MeloAccidentalButton / toolbar rendering checks
/// in melouimodel_tests.cpp).
QImage renderComponent(const QString& qmlUrl, const QVariantMap& initialProperties, int width, int height,
                      std::unique_ptr<QQuickWindow>* outWindow = nullptr)
{
    QQmlComponent component(sharedEngine(), QUrl(qmlUrl));
    if (!component.isReady()) {
        ADD_FAILURE() << component.errorString().toStdString();
        return {};
    }
    auto window = std::make_unique<QQuickWindow>();
    window->setColor(QColor(0xF6, 0xEF, 0xE2));
    window->resize(width, height);

    QVariantMap props = initialProperties;
    auto* item = qobject_cast<QQuickItem*>(component.createWithInitialProperties(props));
    if (!item) {
        ADD_FAILURE() << "failed to create " << qmlUrl.toStdString() << ": " << component.errorString().toStdString();
        return {};
    }
    item->setParentItem(window->contentItem());
    window->show();
    QCoreApplication::processEvents();
    QTest::qWait(30);
    QCoreApplication::processEvents();

    const QImage image = window->grabWindow();
    if (outWindow) {
        *outWindow = std::move(window);
    }
    return image;
}

void saveScreenshot(const QImage& image, const QString& name)
{
    const QString artifacts = qEnvironmentVariable("MELO_TEST_ARTIFACT_DIR");
    if (artifacts.isEmpty()) {
        return;
    }
    ASSERT_TRUE(image.save(artifacts + "/" + name + ".png"));
}
}

class JammerLinkUiTests : public ::testing::Test
{
protected:
    void SetUp() override
    {
        resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("macOS"));
    }
};

// --- Model-level UI state mapping -----------------------------------------
//
// JammerLinkModel is the QML-facing adapter that translates
// JammerTransportController's C++ enums into the plain strings the pill and
// popover bind to (see docs/usb-transport-backend.md §2.3). These checks
// exercise that mapping directly, independent of rendering, for every one
// of the five exposed states.

TEST_F(JammerLinkUiTests, PillStateMappingCoversAllFiveStates)
{
    JammerTransportController* c = testController();

    // Disconnected.
    EXPECT_EQ(c->stateName(), QStringLiteral("Disconnected"));

    // USB_CableDetected_ActionRequired -> USB_Connected.
    c->selectTransport(JammerTransportController::Transport::Usb);
    EXPECT_EQ(c->stateName(), QStringLiteral("USB_CableDetected_ActionRequired"));
    EXPECT_EQ(c->selectedTransport(), JammerTransportController::Transport::Usb);
    c->notifyUsbLinkVerified();
    EXPECT_EQ(c->stateName(), QStringLiteral("USB_Connected"));
    EXPECT_EQ(c->activeTransport(), JammerTransportController::Transport::Usb);

    // USB drop -> Transport_Mismatch_Blocked, never a silent Wi-Fi fallback.
    c->notifyUsbCableUnplugged();
    EXPECT_EQ(c->stateName(), QStringLiteral("Transport_Mismatch_Blocked"));
    EXPECT_EQ(c->selectedTransport(), JammerTransportController::Transport::Usb);
    EXPECT_FALSE(c->wifiSocketPermitted());
    EXPECT_TRUE(c->canRetryUsb());
    EXPECT_TRUE(c->canSwitchToWifi());

    // Explicit switch to Wi-Fi -> WiFi_Connected.
    c->switchToWifi();
    c->notifyWifiPaired();
    EXPECT_EQ(c->stateName(), QStringLiteral("WiFi_Connected"));
    EXPECT_EQ(c->activeTransport(), JammerTransportController::Transport::Wifi);
}

TEST_F(JammerLinkUiTests, WindowsAppleDevicesDiagnosticSelectsOpenMicrosoftStoreRemediation)
{
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("Windows"));
    JammerTransportController* c = testController();
    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyUsbCableUnusable(QStringLiteral("usbmux.windows-apple-devices-missing"));
    EXPECT_EQ(c->stateName(), QStringLiteral("USB_CableDetected_ActionRequired"));
    EXPECT_EQ(c->remediationKind(), JammerTransportController::RemediationKind::OpenMicrosoftStore);
    EXPECT_TRUE(c->remediationPayload().startsWith(QStringLiteral("ms-windows-store://")));
    EXPECT_TRUE(c->canCheckAgain());
}

TEST_F(JammerLinkUiTests, LinuxUsbmuxdNotRunningSelectsCopyCommandRemediation)
{
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("Linux"));
    JammerTransportController* c = testController();
    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyUsbCableUnusable(QStringLiteral("usbmux.linux-service-not-running"));
    EXPECT_EQ(c->remediationKind(), JammerTransportController::RemediationKind::CopyCommand);
    EXPECT_FALSE(c->remediationPayload().isEmpty());
}

TEST_F(JammerLinkUiTests, AndroidChargingModeSelectsCheckAgainOnlyRemediation)
{
    resetController(JammerTransportController::PhoneKind::Android, QStringLiteral("macOS"));
    JammerTransportController* c = testController();
    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyUsbCableUnusable(QStringLiteral("usbmidi.android-usb-mode-charging"));
    EXPECT_EQ(c->remediationKind(), JammerTransportController::RemediationKind::CheckAgain);
    EXPECT_TRUE(c->canCheckAgain());
}

// --- Rendered screenshots (automated sensory evidence) --------------------
//
// Real QML renders of the pill and connection popover across all five
// states, for the Score mockup sheet. Written only when
// MELO_TEST_ARTIFACT_DIR is set; see tools/run-tests.sh.

TEST_F(JammerLinkUiTests, RendersPillAcrossAllFiveStates)
{
    JammerTransportController* c = testController();
    std::unique_ptr<QQuickWindow> window;

    {
        QImage image = renderComponent(QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml"), {}, 220, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "pill-disconnected");
    }

    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyUsbLinkVerified();
    {
        QImage image = renderComponent(QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml"), {}, 220, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "pill-usb-connected");
    }

    c->notifyUsbCableUnplugged();
    {
        QImage image = renderComponent(QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml"), {}, 260, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "pill-transport-mismatch-blocked");
    }

    c->switchToWifi();
    c->notifyWifiPaired();
    {
        QImage image = renderComponent(QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml"), {}, 220, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "pill-wifi-connected");
    }

    resetController(JammerTransportController::PhoneKind::Android, QStringLiteral("Windows"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbCableUnusable(QStringLiteral("usbmidi.android-usb-mode-charging"));
    {
        QImage image = renderComponent(QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml"), {}, 260, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "pill-usb-action-required");
    }
}

TEST_F(JammerLinkUiTests, RendersConnectionPopoverForNamedDiagnosticPairs)
{
    std::unique_ptr<QQuickWindow> window;
    const QString popoverUrl = QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/internal/jammerlink/JammerLinkPopoverContent.qml");

    auto renderPopoverForModel = [&](const QString& name) {
        JammerLinkModel model;
        model.load();
        QImage image = renderComponent(popoverUrl, { { "model", QVariant::fromValue(&model) } }, 420, 420, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, name);
    };

    // iPhone -> Windows: Apple Devices missing.
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("Windows"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbCableUnusable(QStringLiteral("usbmux.windows-apple-devices-missing"));
    renderPopoverForModel("popover-iphone-windows-apple-devices-missing");

    // Android -> any desktop: Charging -> MIDI.
    resetController(JammerTransportController::PhoneKind::Android, QStringLiteral("macOS"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbCableUnusable(QStringLiteral("usbmidi.android-usb-mode-charging"));
    renderPopoverForModel("popover-android-charging-to-midi");

    // iPhone -> Linux: usbmuxd not running.
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("Linux"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbCableUnusable(QStringLiteral("usbmux.linux-service-not-running"));
    renderPopoverForModel("popover-iphone-linux-usbmuxd-not-running");

    // USB_Connected summary.
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("macOS"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbLinkVerified();
    renderPopoverForModel("popover-usb-connected");

    // WiFi_Connected with the inline "USB cable detected." offer.
    testController()->notifyUsbCableUnplugged();
    testController()->switchToWifi();
    testController()->notifyWifiPaired();
    testController()->notifyCableAttached();
    renderPopoverForModel("popover-wifi-connected-usb-offer");

    // Transport_Mismatch_Blocked: Retry USB / Switch to Wi-Fi.
    resetController(JammerTransportController::PhoneKind::Iphone, QStringLiteral("macOS"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbLinkVerified();
    testController()->notifyUsbCableUnplugged();
    renderPopoverForModel("popover-transport-mismatch-blocked");
}

TEST_F(JammerLinkUiTests, RendersUsbWifiSegmentedControlSelectedStates)
{
    std::unique_ptr<QQuickWindow> window;
    const QString url = QStringLiteral(
        "qrc:/qt/qml/MuseScore/NotationScene/internal/jammerlink/JammerUsbWifiSegmentedControl.qml");

    {
        QImage image = renderComponent(url, { { "selectedTransport", QStringLiteral("USB") } }, 280, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "segmented-control-usb-selected");
    }
    {
        QImage image = renderComponent(url, { { "selectedTransport", QStringLiteral("Wi-Fi") } }, 280, 60, &window);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "segmented-control-wifi-selected");
    }
}
