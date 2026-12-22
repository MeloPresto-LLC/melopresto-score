// SPDX-License-Identifier: GPL-3.0-only
// MuseScore-Studio-CLA-applies
//
// Copyright (C) 2026 MeloPresto LLC

#include <gtest/gtest.h>

#include <QCoreApplication>
#include <QFontDatabase>
#include <QMetaObject>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest/QTest>

#include <iostream>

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
        QFont bodyFont = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
        bodyFont.setPixelSize(12);
        QFont bodyBoldFont = bodyFont;
        bodyBoldFont.setWeight(QFont::DemiBold);
        const QVariantMap theme {
            { "isDark", false },
            { "accentColor", QColor(0xC9, 0xA4, 0x4C) }, { "accentOpacityNormal", 1.0 }, { "bodyFont", bodyFont },
            { "bodyBoldFont", bodyBoldFont }, { "largeBodyFont", bodyFont }, { "largeBodyBoldFont", bodyBoldFont },
            { "borderWidth", 1 }, { "buttonColor", QColor(0xCF, 0xD5, 0xDD) }, { "buttonOpacityHit", 1.0 },
            { "buttonOpacityHover", 0.5 }, { "buttonOpacityNormal", 0.7 }, { "defaultButtonSize", 28 },
            { "focusColor", QColor(0x75, 0x50, 0x7B) }, { "fontPrimaryColor", QColor(0x4A, 0x22, 0x20) },
            { "iconsFont", QFont() }, { "itemOpacityDisabled", 0.5 },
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
        // Ensure MuseScore.NotationScene QML types (e.g. JammerLinkModel) are
        // registered even when running JammerLinkUiTests in isolation.
        QQmlComponent warmup(engine);
        warmup.setData("import QtQuick; import MuseScore.NotationScene; QtObject {}", QUrl());
    }
    return engine;
}

/// Renders a top-level QML component offscreen into a window the given size
/// and returns the grabbed image (automated sensory evidence, mirroring the
/// pattern already used for MeloAccidentalButton / toolbar rendering checks
/// in melouimodel_tests.cpp).
QImage renderComponent(const QString& qmlUrl, const QVariantMap& initialProperties, int width, int height,
                       std::unique_ptr<QQuickWindow>* outWindow = nullptr,
                       QQuickItem** outItem = nullptr,
                       const QColor& backgroundColor = QColor(0xE6, 0xE9, 0xED),
                       bool centerItem = false)
{
    QQmlComponent component(sharedEngine(), QUrl(qmlUrl));
    if (!component.isReady()) {
        ADD_FAILURE() << component.errorString().toStdString();
        return {};
    }
    auto window = std::make_unique<QQuickWindow>();
    window->setColor(backgroundColor);
    window->resize(width, height);

    QVariantMap props = initialProperties;
    auto* item = qobject_cast<QQuickItem*>(component.createWithInitialProperties(props));
    if (!item) {
        ADD_FAILURE() << "failed to create " << qmlUrl.toStdString() << ": " << component.errorString().toStdString();
        return {};
    }
    item->setParentItem(window->contentItem());
    if (centerItem) {
        item->setPosition(QPointF((width - item->implicitWidth()) / 2.0, (height - item->implicitHeight()) / 2.0));
    }
    window->show();
    QCoreApplication::processEvents();
    QTest::qWait(30);
    QCoreApplication::processEvents();

    const QImage image = window->grabWindow();
    if (outItem) {
        *outItem = item;
    }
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

void verifyCompactPillGeometryAndContent(QQuickItem* pill,
                                         const char* stateTag,
                                         const QString& expectedLabel,
                                         const QString& expectedIconMode,
                                         double maxWidthPx,
                                         bool expectIdleTooltip)
{
    ASSERT_NE(pill, nullptr);

    std::cout << "[JammerLinkPill] " << stateTag
              << ": implicitWidth=" << pill->implicitWidth()
              << " implicitHeight=" << pill->implicitHeight()
              << " label=\"" << pill->property("pillText").toString().toStdString() << "\""
              << std::endl;

    EXPECT_DOUBLE_EQ(pill->implicitHeight(), 24.0) << stateTag;
    EXPECT_DOUBLE_EQ(pill->height(), 24.0) << stateTag;
    EXPECT_GT(pill->implicitWidth(), 0.0) << stateTag;
    EXPECT_LE(pill->implicitWidth(), maxWidthPx) << stateTag;

    EXPECT_EQ(pill->property("pillText").toString(), expectedLabel) << stateTag;

    QObject* accessible = pill->property("accessible").value<QObject*>();
    ASSERT_NE(accessible, nullptr) << stateTag;
    EXPECT_EQ(accessible->property("name").toString(), expectedLabel) << stateTag;

    if (expectIdleTooltip) {
        EXPECT_EQ(pill->property("toolTipTitle").toString(),
                  QStringLiteral("Jammer not connected — click to connect")) << stateTag;
    }

    // Content row must contain ONLY the leading icon and the text label —
    // no trailing JammerStateGlyph.
    QQuickItem* contentRow = pill->findChild<QQuickItem*>(QStringLiteral("jammerPillContentRow"));
    ASSERT_NE(contentRow, nullptr) << stateTag;
    const QList<QQuickItem*> rowChildren = contentRow->childItems();
    EXPECT_EQ(rowChildren.size(), 2) << stateTag;

    QQuickItem* leadingIcon = pill->findChild<QQuickItem*>(QStringLiteral("jammerPillLeadingIcon"));
    ASSERT_NE(leadingIcon, nullptr) << stateTag;
    EXPECT_GE(leadingIcon->implicitHeight(), 15.0) << stateTag;
    EXPECT_LE(leadingIcon->implicitHeight(), 16.0) << stateTag;
    EXPECT_EQ(leadingIcon->property("mode").toString(), expectedIconMode) << stateTag;

    QQuickItem* label = pill->findChild<QQuickItem*>(QStringLiteral("jammerPillLabel"));
    ASSERT_NE(label, nullptr) << stateTag;
    EXPECT_EQ(label->property("text").toString(), expectedLabel) << stateTag;
    EXPECT_FALSE(label->property("truncated").toBool()) << stateTag;

    // Confirm no JammerStateGlyph instance exists in the pill content row
    // (the hidden connection popover still uses JammerStateGlyph for its own
    // diagnostic banners and segmented control ticks).
    for (const QQuickItem* child : rowChildren) {
        const QString className = QString::fromLatin1(child->metaObject()->className());
        EXPECT_FALSE(className.contains(QStringLiteral("JammerStateGlyph"))) << stateTag << ": " << className.toStdString();
    }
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
// popover bind to. These checks exercise that mapping directly, independent
// of rendering, for every one of the five exposed states.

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

// --- Rendered screenshots & compact pill geometry assertions --------------
//
// Real QML renders of the compact 24 px pill and connection popover across
// all five states. Written only when MELO_TEST_ARTIFACT_DIR is set.

TEST_F(JammerLinkUiTests, RendersPillAcrossAllFiveStates)
{
    JammerTransportController* c = testController();
    const QString pillUrl = QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml");

    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "Disconnected",
                                            QStringLiteral("Jammer off"),
                                            QStringLiteral("hollowSlashed"),
                                            110.0, true);
        saveScreenshot(image, "pill-disconnected");
    }

    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyUsbLinkVerified();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_Connected",
                                            QStringLiteral("Jammer · USB"),
                                            QStringLiteral("solid"),
                                            140.0, false);
        saveScreenshot(image, "pill-usb-connected");
    }

    c->notifyUsbCableUnplugged();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "Transport_Mismatch_Blocked",
                                            QStringLiteral("Jammer · USB lost"),
                                            QStringLiteral("hollowSlashed"),
                                            140.0, false);
        saveScreenshot(image, "pill-transport-mismatch-blocked");
    }

    c->switchToWifi();
    c->notifyWifiPaired();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "WiFi_Connected",
                                            QStringLiteral("Jammer · Wi-Fi"),
                                            QStringLiteral("solid"),
                                            140.0, false);
        saveScreenshot(image, "pill-wifi-connected");
    }

    resetController(JammerTransportController::PhoneKind::Android, QStringLiteral("Windows"));
    testController()->selectTransport(JammerTransportController::Transport::Usb);
    testController()->notifyUsbCableUnusable(QStringLiteral("usbmidi.android-usb-mode-charging"));
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_CableDetected_ActionRequired",
                                            QStringLiteral("Jammer · Fix USB"),
                                            QStringLiteral("warning"),
                                            140.0, false);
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
        QImage image = renderComponent(popoverUrl, { { "model", QVariant::fromValue(&model) } }, 420, 420,
                                       &window, nullptr, QColor(0xF6, 0xEF, 0xE2), false);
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
        QImage image = renderComponent(url, { { "selectedTransport", QStringLiteral("USB") } }, 280, 60,
                                       &window, nullptr, QColor(0xF6, 0xEF, 0xE2), false);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "segmented-control-usb-selected");
    }
    {
        QImage image = renderComponent(url, { { "selectedTransport", QStringLiteral("Wi-Fi") } }, 280, 60,
                                       &window, nullptr, QColor(0xF6, 0xEF, 0xE2), false);
        ASSERT_FALSE(image.isNull());
        saveScreenshot(image, "segmented-control-wifi-selected");
    }
}

TEST_F(JammerLinkUiTests, PillIsGreenOnlyAfterStaffConfirmationAndLeavesGreenOnFailureOrDisconnect)
{
    JammerTransportController* c = testController();
    const QString pillUrl = QStringLiteral("qrc:/qt/qml/MuseScore/NotationScene/JammerLinkPill.qml");

    // USB selected & handshake/staff confirmation pending: NOT green.
    c->selectTransport(JammerTransportController::Transport::Usb);
    c->notifyStaffConfirmationPending();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_Pending",
                                            QStringLiteral("Jammer · Waiting"),
                                            QStringLiteral("hollowSlashed"),
                                            140.0, false);
    }

    // USB staff confirmation failed: NOT green; shows actionable not-ready warning.
    c->notifyStaffConfirmationFailed();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_StaffFailed",
                                            QStringLiteral("Jammer · Check"),
                                            QStringLiteral("warning"),
                                            140.0, false);
    }

    // Staff confirmation succeeds -> pill turns green "Jammer · USB".
    c->notifyUsbLinkVerified();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_Confirmed",
                                            QStringLiteral("Jammer · USB"),
                                            QStringLiteral("solid"),
                                            140.0, false);
    }

    // Later staff confirmation / context failure leaves green immediately.
    c->notifyStaffConfirmationFailed();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_LeftGreenOnFailure",
                                            QStringLiteral("Jammer · Check"),
                                            QStringLiteral("warning"),
                                            140.0, false);
    }

    // Disconnect leaves green -> "Jammer off".
    c->notifyUsbLinkVerified();
    c->disconnect();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "USB_LeftGreenOnDisconnect",
                                            QStringLiteral("Jammer off"),
                                            QStringLiteral("hollowSlashed"),
                                            110.0, true);
    }

    // Wi-Fi pending -> NOT green; failed -> NOT green; confirmed -> green; later failure -> leaves green.
    c->selectTransport(JammerTransportController::Transport::Wifi);
    c->notifyStaffConfirmationPending();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "WiFi_Pending",
                                            QStringLiteral("Jammer · Waiting"),
                                            QStringLiteral("hollowSlashed"),
                                            140.0, false);
    }

    c->notifyStaffConfirmationFailed();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "WiFi_StaffFailed",
                                            QStringLiteral("Jammer · Check"),
                                            QStringLiteral("warning"),
                                            140.0, false);
    }

    c->notifyWifiPaired();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "WiFi_Confirmed",
                                            QStringLiteral("Jammer · Wi-Fi"),
                                            QStringLiteral("solid"),
                                            140.0, false);
    }

    c->notifyStaffConfirmationFailed();
    {
        std::unique_ptr<QQuickWindow> window;
        QQuickItem* item = nullptr;
        QImage image = renderComponent(pillUrl, {}, 180, 44, &window, &item, QColor(0xE6, 0xE9, 0xED), true);
        ASSERT_FALSE(image.isNull());
        verifyCompactPillGeometryAndContent(item, "WiFi_LeftGreenOnFailure",
                                            QStringLiteral("Jammer · Check"),
                                            QStringLiteral("warning"),
                                            140.0, false);
    }
}
