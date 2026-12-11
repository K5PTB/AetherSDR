#include "Ft8QrzCard.h"

#include <QHBoxLayout>
#include <QImage>
#include <QImageReader>
#include <QLabel>
#include <QLocale>
#include <QPixmap>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

constexpr int kPhotoEdge = 72;

// "2,412 mi @ 078°": the unit follows the locale; "~" marks a DXCC-country-centre estimate.
QString distanceBearing(double km, double bearingDeg, bool approx)
{
    const bool imperial = QLocale().measurementSystem() != QLocale::MetricSystem;
    const double value = imperial ? km * 0.621371 : km;
    return QStringLiteral("%1%L2 %3 @ %4°")
        .arg(approx ? QStringLiteral("~") : QString())
        .arg(qRound(value))
        .arg(imperial ? QStringLiteral("mi") : QStringLiteral("km"))
        .arg(qRound(bearingDeg) % 360, 3, 10, QLatin1Char('0'));
}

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
    setMinimumWidth(220);   // the photo and a column of text (long lines clip); 250 made the window too wide for 1024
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
    row->addLayout(text, 1);

    m_photoLabel = makeLabel("ft8QrzPhoto", this);
    m_photoLabel->setFixedSize(kPhotoEdge, kPhotoEdge);
    m_photoLabel->setAlignment(Qt::AlignCenter);
    row->addWidget(m_photoLabel, 0, Qt::AlignTop);
    clear();
}

void Ft8QrzCard::setNote(const QString& text)
{
    m_noteLabel->setText(text);
    m_noteLabel->setVisible(!text.isEmpty());
}

// The rows that carry a station's data; hidden while the card shows only a line.
void Ft8QrzCard::setPlainRows(bool visible)
{
    for (QLabel* l : {m_nameLabel, m_locationLabel, m_gridLabel, m_classLabel}) {
        l->setVisible(visible && !l->text().isEmpty());
    }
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
    for (QLabel* l : {m_nameLabel, m_locationLabel, m_gridLabel, m_classLabel}) {
        l->clear();
    }
    setPlainRows(false);
    setNote(tr("Set a DX Call to look the station up."));
    m_linkLabel->clear();
    m_linkLabel->hide();
    m_photoLabel->clear();
    m_photoLabel->hide();
}

void Ft8QrzCard::showLooking(const QString& call)
{
    clear();
    m_state = State::Looking;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(tr("Looking up…"));
}

void Ft8QrzCard::showSimulated(const QString& call)
{
    clear();
    m_state = State::Simulated;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(tr("Simulated station: not looked up."));
}

void Ft8QrzCard::showInfo(const CallsignInfo& info, bool fromCache)
{
    m_state = info.prefixOnly ? State::Prefix : State::Info;
    m_call = info.call;
    m_name = info.prefixOnly ? QString() : info.displayName();
    m_location = info.displayLocation();
    m_grid = info.grid;
    m_class = info.licenseClass;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(info.call);
    m_nameLabel->setText(m_name);
    m_locationLabel->setText(m_location);
    QString grid = info.grid;
    if (info.distanceKm >= 0.0 && info.bearingDeg >= 0.0) {
        const QString db = distanceBearing(info.distanceKm, info.bearingDeg, info.distanceApprox);
        grid = grid.isEmpty() ? db : tr("%1 · %2").arg(grid, db);
    }
    m_gridLabel->setText(grid);
    m_classLabel->setText(info.licenseClass.isEmpty() ? QString() : tr("Class: %1").arg(info.licenseClass));
    setPlainRows(true);
    setNote(info.prefixOnly ? tr("Country from the call's prefix only (no QRZ record).")
                            : (fromCache ? tr("From the lookup cache.") : QString()));
    m_linkLabel->setText(QStringLiteral("<a href=\"https://www.qrz.com/db/%1\">QRZ</a>").arg(info.call.toHtmlEscaped()));
    m_linkLabel->setToolTip(tr("Open %1 on qrz.com").arg(info.call));
    m_linkLabel->setVisible(!info.prefixOnly);
    m_photoLabel->clear();
    m_photoLabel->hide();
}

void Ft8QrzCard::showFailed(const QString& call, const QString& message)
{
    clear();
    m_state = State::Failed;
    m_call = call;
    m_callLabel->setEnabled(true);
    m_callLabel->setText(call);
    setNote(message.isEmpty() ? tr("No lookup result.") : message);
}

void Ft8QrzCard::setPhoto(const QString& call, const QString& imagePath)
{
    if (call != m_call || (m_state != State::Info)) {
        return;
    }
    // The size is read before the image is decoded: a small file with huge dimensions must not stall the window.
    QImageReader reader(imagePath);
    const QSize dim = reader.size();
    if (!dim.isValid() || dim.width() > 4096 || dim.height() > 4096) {
        return;
    }
    reader.setAutoTransform(true);
    const QImage img = reader.read();
    if (img.isNull()) {
        return;
    }
    m_photoLabel->setPixmap(QPixmap::fromImage(img).scaled(kPhotoEdge, kPhotoEdge, Qt::KeepAspectRatio,
                                                           Qt::SmoothTransformation));
    m_photoLabel->show();
}

QJsonObject Ft8QrzCard::toJson() const
{
    static const char* const names[] = {"empty", "looking", "info", "prefix", "failed", "simulated"};
    return QJsonObject{
        {QStringLiteral("state"), QLatin1String(names[int(m_state)])},
        {QStringLiteral("call"), m_call},
        {QStringLiteral("name"), m_name},
        {QStringLiteral("location"), m_location},
        {QStringLiteral("grid"), m_grid},
    };
}

QString Ft8QrzCard::nameText() const { return m_nameLabel->text(); }
QString Ft8QrzCard::locationText() const { return m_locationLabel->text(); }
QString Ft8QrzCard::gridText() const { return m_gridLabel->text(); }
QString Ft8QrzCard::classText() const { return m_classLabel->text(); }
QString Ft8QrzCard::noteText() const { return m_noteLabel->isVisibleTo(this) ? m_noteLabel->text() : QString(); }
QString Ft8QrzCard::linkText() const { return m_linkLabel->isVisibleTo(this) ? m_linkLabel->text() : QString(); }
bool Ft8QrzCard::hasPhoto() const { return m_photoLabel->isVisibleTo(this) && !m_photoLabel->pixmap().isNull(); }

} // namespace AetherSDR
