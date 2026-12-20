// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QrzCard.h"

#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QPixmap>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {


QLabel* makeLabel(const char* object, QWidget* parent)
{
    auto* l = new QLabel(parent);
    l->setObjectName(QLatin1String(object));
    l->setWordWrap(false);
    return l;
}

} // namespace

Ft8QrzCard::Ft8QrzCard(QWidget* parent)
    : QFrame(parent)
{
    setObjectName(QStringLiteral("ft8QrzCard"));
    setMinimumWidth(176);   // a column of text (long lines clip); the left panel's new group needs the room for 1024
    setMaximumWidth(330);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(8, 4, 8, 4);
    row->setSpacing(8);

    auto* text = new QVBoxLayout;
    text->setSpacing(1);
    m_callLabel = makeLabel("ft8QrzCall", this);
    QFont f = m_callLabel->font();
    f.setBold(true);
    m_callLabel->setFont(f);
    m_nameLabel = makeLabel("ft8QrzName", this);
    m_locationLabel = makeLabel("ft8QrzLocation", this);
    m_gridLabel = makeLabel("ft8QrzGrid", this);
    m_classLabel = makeLabel("ft8QrzClass", this);
    m_azLabel = makeLabel("ft8QrzAz", this);
    m_noteLabel = makeLabel("ft8Muted", this);
    m_noteLabel->setObjectName(QStringLiteral("ft8QrzNote"));
    m_noteLabel->setWordWrap(true);
    m_linkLabel = makeLabel("ft8QrzLink", this);
    m_linkLabel->setTextFormat(Qt::RichText);
    m_linkLabel->setOpenExternalLinks(true);
    m_linkLabel->setTextInteractionFlags(Qt::TextBrowserInteraction);
    for (QLabel* l : {m_callLabel, m_nameLabel, m_locationLabel, m_gridLabel, m_classLabel, m_noteLabel, m_linkLabel}) {
        text->addWidget(l);
    }
    text->addStretch(1);
    text->addWidget(m_azLabel);   // the bottom line
    row->addLayout(text, 1);

    // No photo (Paul, 2026-12-11): too small to read, and it made the card change size.
    clear();
}

void Ft8QrzCard::setNote(const QString& text)
{
    m_noteLabel->setText(text);
    m_noteLabel->setVisible(!text.isEmpty());
}

// The rows from the QRZ record and from the window's own knowledge. Line 2 is QRZ's address, else the country
// from cty.dat; line 3 the DX Grid box's grid, else QRZ's; the bottom line is the panel's (never a guess).
// Nothing is shown while the card is empty.
void Ft8QrzCard::refreshRows()
{
    const bool on = m_state != State::Empty;
    const bool info = m_state == State::Info;
    m_nameLabel->setText(on && info ? m_name : QString());
    m_locationLabel->setText(on ? (info && !m_location.isEmpty() ? m_location : m_localLocation) : QString());
    m_gridLabel->setText(on ? (m_localGrid.isEmpty() && info ? m_grid : m_localGrid) : QString());
    m_classLabel->setText(on && info && !m_class.isEmpty() ? tr("Class: %1").arg(m_class) : QString());
    m_azLabel->setText(on ? m_localAz : QString());
    for (QLabel* l : {m_nameLabel, m_locationLabel, m_gridLabel, m_classLabel, m_azLabel}) {
        l->setVisible(!l->text().isEmpty());
    }
}

void Ft8QrzCard::setLocal(const QString& country, const QString& grid, const QString& azimuthDistance)
{
    m_localLocation = country;
    m_localGrid = grid;
    m_localAz = azimuthDistance;
    refreshRows();
}

void Ft8QrzCard::clear()
{
    m_state = State::Empty;
    m_call.clear();
    m_name.clear();
    m_location.clear();
    m_grid.clear();
    m_class.clear();
    m_callLabel->setText(tr("QRZ lookup"));
    m_callLabel->setEnabled(false);
    refreshRows();   // (the window's own lines are kept: the panel sets them with each change)
    setNote(tr("Set a DX Call to look the station up."));
    m_linkLabel->clear();
    m_linkLabel->hide();
}

void Ft8QrzCard::showLooking(const QString& call)
{
    clear();
    m_state = State::Looking;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(tr("Looking up…"));
    refreshRows();
}

void Ft8QrzCard::showLocal(const QString& call)
{
    clear();
    m_state = State::Local;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(QString());
    refreshRows();
}

void Ft8QrzCard::showSimulated(const QString& call)
{
    clear();
    m_state = State::Simulated;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(tr("Simulated station: not looked up."));
    refreshRows();
}

void Ft8QrzCard::showInfo(const CallsignInfo& info, bool /*fromCache*/)
{
    m_state = info.prefixOnly ? State::Prefix : State::Info;
    m_call = info.call;
    m_name = info.prefixOnly ? QString() : info.displayName();
    m_location = info.displayLocation();
    m_grid = info.grid;
    m_class = info.licenseClass;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(info.call);
    if (info.prefixOnly) m_location.clear();   // the country line is the window's own (cty.dat)
    refreshRows();
    setNote(QString());
    m_linkLabel->setText(QStringLiteral("<a href=\"https://www.qrz.com/db/%1\">QRZ</a>").arg(info.call.toHtmlEscaped()));
    m_linkLabel->setToolTip(tr("Open %1 on qrz.com").arg(info.call));
    m_linkLabel->setVisible(!info.prefixOnly);
}

void Ft8QrzCard::showFailed(const QString& call, const QString& message)
{
    clear();
    m_state = State::Failed;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(message.isEmpty() ? tr("No lookup result.") : message);
    refreshRows();
}

QJsonObject Ft8QrzCard::toJson() const
{
    static const char* const names[] = {"empty", "looking", "info", "prefix", "failed", "simulated", "local"};
    return QJsonObject{
        {QStringLiteral("state"), QLatin1String(names[int(m_state)])},
        {QStringLiteral("call"), m_call},
        {QStringLiteral("name"), m_name},
        {QStringLiteral("location"), m_location},
        {QStringLiteral("grid"), m_grid},
        {QStringLiteral("country"), m_localLocation},
        {QStringLiteral("dxGrid"), m_localGrid},
        {QStringLiteral("azimuthDistance"), m_localAz},
    };
}

QString Ft8QrzCard::nameText() const { return m_nameLabel->text(); }
QString Ft8QrzCard::locationText() const { return m_locationLabel->text(); }
QString Ft8QrzCard::gridText() const { return m_gridLabel->text(); }
QString Ft8QrzCard::azimuthText() const { return m_azLabel->text(); }
QString Ft8QrzCard::classText() const { return m_classLabel->text(); }
QString Ft8QrzCard::noteText() const { return m_noteLabel->isVisibleTo(this) ? m_noteLabel->text() : QString(); }
QString Ft8QrzCard::linkText() const { return m_linkLabel->isVisibleTo(this) ? m_linkLabel->text() : QString(); }

} // namespace AetherSDR
