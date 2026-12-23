// FT8 standard-message driver (E2E-TEST-PLAN row "Contests (Tx messages)"). For each case of a JSON input it builds the real
// Ft8QsoPanel offscreen (with no engine behind it), configures it as the Settings would (My Call / Grid, mode, special operating
// activity and its exchanges, serial number, Send RR73), types the DX Call, sets the report, clicks Generate Std Msgs and
// prints what Tx1..Tx6 hold, as JSON lines for tools/ft8-stdmsgs/compare.py.
//   ft8_stdmsgs_driver <input.json>
// No radio, audio, jt9 or network is started; the settings home is private.
#include "TestSettingsProfile.h"
#include "gui/Ft8QsoPanel.h"
#include "models/Ft8ToolConfig.h"

#include <QApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QRadioButton>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>

#include <cstdio>

using namespace AetherSDR;

int main(int argc, char** argv)
{
    if (argc < 2) {
        std::fprintf(stderr, "usage: ft8_stdmsgs_driver <input.json>\n");
        return 2;
    }
    TestSettingsProfile profile(QStringLiteral("ft8-stdmsgs"));
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QFile in(QString::fromLocal8Bit(argv[1]));
    if (!in.open(QIODevice::ReadOnly)) {
        std::fprintf(stderr, "cannot read input\n");
        return 2;
    }
    const QJsonArray cases = QJsonDocument::fromJson(in.readAll()).array();
    for (const QJsonValue& cv : cases) {
        const QJsonObject c = cv.toObject();
        Ft8ToolConfig cfg;
        cfg.station.myCall = c.value("myCall").toString();
        cfg.station.myGrid = c.value("myGrid").toString();
        cfg.decoder.mode = c.value("mode").toString();
        cfg.transmit.autoSeq = false;
        cfg.transmit.sendRR73 = c.value("rr73").toInt() == 1;
        cfg.transmit.serialNumber = c.value("serial").toInt(1);
        const int op = c.value("specOp").toInt();
        cfg.contest.enabled = op > 0;
        if (op > 0) cfg.contest.selected = op;
        cfg.contest.fieldDayExchange = c.value("fdExchange").toString();
        cfg.contest.rttyExchange = c.value("rttyExchange").toString();
        cfg.contest.contestName = c.value("contestName").toString();
        cfg.contest.individualContestName = c.value("individual").toBool();
        cfg.normalize();

        Ft8QsoPanel panel;
        panel.setConfig(cfg, cfg.station.myCall, cfg.station.myGrid);
        panel.show();
        if (c.value("rr73").toInt() == 2) {       // double-click Tx4: the Send RR73 toggle
            auto* rr73 = panel.findChild<QRadioButton*>("ft8TxNext4");
            QTest::mouseDClick(rr73, Qt::LeftButton);
        }
        auto* dx = panel.findChild<QLineEdit*>("ft8DxCall");
        dx->setFocus();
        QTest::keyClicks(dx, c.value("his").toString());
        if (auto* serial = panel.findChild<QSpinBox*>("ft8Serial")) serial->setValue(c.value("serial").toInt(1));
        panel.findChild<QSpinBox*>("ft8Report")->setValue(c.value("rpt").toInt());
        panel.findChild<QPushButton*>("ft8GenStd")->click();
        QJsonObject o{{"name", c.value("name").toString()}};
        for (int n = 1; n <= 6; ++n) {
            auto* e = panel.findChild<QLineEdit*>(QStringLiteral("ft8Tx%1Text").arg(n));
            o.insert(QStringLiteral("tx%1").arg(n), e ? e->text() : QStringLiteral("<no box>"));
            if (n == 1) o.insert("tx1Enabled", e ? e->isEnabled() : false);
        }
        o.insert("dx", dx->text());
        std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
        std::fflush(stdout);
    }
    return 0;
}
