#include "TransportBar.h"

#include "Theme.h"

#include <QAction>
#include <QDateTime>
#include <QFontDatabase>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QToolButton>
#include <algorithm>
#include <cmath>

LevelMeter::LevelMeter(QWidget *parent) : QWidget(parent)
{
    setFixedHeight(34);
    setToolTip(tr("Peak level (dBFS). Click to reset the clip lights."));
}

void LevelMeter::setLevels(float left, float right)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const float in[2] = {left, right};
    for (int i = 0; i < 2; ++i) {
        const float db = in[i] > 1e-6f ? 20.0f * std::log10(in[i]) : -100.0f;
        // Fast attack, ~20 dB/s fall.
        const float cur = m_level[i] > 1e-6f ? 20.0f * std::log10(m_level[i]) : -100.0f;
        const float shown = std::max(db, cur - 0.6f);
        m_level[i] = std::pow(10.0f, shown / 20.0f);
        if (db >= m_hold[i] || now - m_holdTime[i] > 1500) {
            m_hold[i] = db;
            m_holdTime[i] = now;
        }
        if (in[i] >= 0.9999f)
            m_clip[i] = true;
    }
    update();
}

void LevelMeter::mousePressEvent(QMouseEvent *)
{
    m_clip[0] = m_clip[1] = false;
    update();
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x16, 0x16, 0x16));
    const int labelW = 18, clipW = 14;
    const QRect area(labelW, 3, width() - labelW - clipW - 6, 20);
    auto xFor = [&](float db) { return area.left() + int((std::clamp(db, -60.0f, 0.0f) + 60.0f) / 60.0f * area.width()); };
    QFont small = font();
    small.setPointSizeF(7);
    p.setFont(small);
    for (int i = 0; i < 2; ++i) {
        const QRect bar(area.left(), area.top() + i * 10, area.width(), 8);
        p.fillRect(bar, QColor(0x22, 0x22, 0x22));
        const float db = m_level[i] > 1e-6f ? 20.0f * std::log10(m_level[i]) : -100.0f;
        const int x = xFor(db);
        QLinearGradient g(area.left(), 0, area.right(), 0);
        g.setColorAt(0.0, QColor(0x2e, 0xb8, 0x6e));
        g.setColorAt(0.8, QColor(0x3e, 0xd6, 0x8e));
        g.setColorAt(0.9, QColor(0xf0, 0xd0, 0x40));
        g.setColorAt(1.0, QColor(0xff, 0x4d, 0x4d));
        p.fillRect(QRect(bar.left(), bar.top(), x - bar.left(), bar.height()), g);
        if (m_hold[i] > -60) {
            p.fillRect(QRect(xFor(m_hold[i]) - 1, bar.top(), 2, bar.height()), QColor(0xf0, 0xf0, 0xf0));
        }
        p.setPen(QColor(0x90, 0x90, 0x90));
        p.drawText(QRect(0, bar.top() - 2, labelW - 4, 12), Qt::AlignRight | Qt::AlignVCenter,
                   i == 0 ? QStringLiteral("L") : QStringLiteral("R"));
        p.fillRect(QRect(width() - clipW - 3, bar.top(), clipW, bar.height()),
                   m_clip[i] ? QColor(0xff, 0x3b, 0x3b) : QColor(0x33, 0x22, 0x22));
    }
    p.setPen(QColor(0x80, 0x80, 0x80));
    for (int db = -60; db <= 0; db += 6) {
        const int x = xFor(float(db));
        p.drawLine(x, area.bottom() + 1, x, area.bottom() + 3);
        p.drawText(QRect(x - 14, area.bottom() + 2, 28, 10), Qt::AlignCenter, QString::number(db));
    }
}

TransportBar::TransportBar(QAction *start, QAction *play, QAction *stop, QAction *record, QAction *loop, QAction *end,
                           QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("transport"));
    setStyleSheet(QStringLiteral("#transport { background: #1f1f1f; border-top: 1px solid #111; }"));
    auto *lay = new QHBoxLayout(this);
    lay->setContentsMargins(8, 4, 8, 4);
    lay->setSpacing(4);
    for (QAction *a : {start, play, stop, record, loop, end}) {
        auto *b = new QToolButton(this);
        b->setDefaultAction(a);
        b->setIconSize(QSize(20, 20));
        b->setAutoRaise(true);
        lay->addWidget(b);
    }
    lay->addSpacing(16);
    m_time = new QLabel(QStringLiteral("0:00.000"), this);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSize(20);
    m_time->setFont(mono);
    m_time->setMinimumWidth(190);
    m_time->setStyleSheet(QStringLiteral("color: #3ed68e;"));
    lay->addWidget(m_time);
    lay->addStretch(1);

    auto *grid = new QGridLayout;
    grid->setHorizontalSpacing(6);
    grid->setVerticalSpacing(2);
    const QStringList heads = {tr("Start"), tr("End"), tr("Duration")};
    QLineEdit **fields[] = {&m_start, &m_end, &m_dur};
    const QStringList keys = {QStringLiteral("start"), QStringLiteral("end"), QStringLiteral("duration")};
    QFont fieldFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    fieldFont.setPointSize(9);
    auto *selLabel = new QLabel(tr("Selection"), this);
    selLabel->setObjectName(QStringLiteral("muted"));
    grid->addWidget(selLabel, 1, 0);
    for (int i = 0; i < 3; ++i) {
        auto *h = new QLabel(heads[i], this);
        h->setObjectName(QStringLiteral("muted"));
        grid->addWidget(h, 0, i + 1);
        auto *f = new QLineEdit(this);
        f->setFont(fieldFont);
        f->setFixedWidth(104);
        f->setToolTip(tr("Type a time (e.g. 1:23.5 or 83.5) and press Enter"));
        grid->addWidget(f, 1, i + 1);
        *fields[i] = f;
        const QString key = keys[i];
        connect(f, &QLineEdit::returnPressed, this, [this, f, key] { emit selectionEdited(key, f->text()); });
    }
    lay->addLayout(grid);
}

void TransportBar::setTime(const QString &text)
{
    m_time->setText(text);
}

void TransportBar::setSelection(const QString &start, const QString &end, const QString &duration, bool enabled)
{
    for (auto pair : {std::make_pair(m_start, start), std::make_pair(m_end, end), std::make_pair(m_dur, duration)}) {
        if (!pair.first->hasFocus())
            pair.first->setText(pair.second);
        pair.first->setEnabled(enabled);
    }
}

void TransportBar::setRecording(bool on)
{
    m_time->setStyleSheet(on ? QStringLiteral("color: #ff5a5a;") : QStringLiteral("color: #3ed68e;"));
}
