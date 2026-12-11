#include "EditorWidget.h"

#include "Theme.h"
#include "WaveformView.h"
#include "core/Document.h"

#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

OverviewBar::OverviewBar(WaveformView *view, QWidget *parent) : QWidget(parent), m_view(view)
{
    setFixedHeight(38);
    setCursor(Qt::PointingHandCursor);
    connect(view, &WaveformView::viewChanged, this, qOverload<>(&OverviewBar::update));
    connect(view->document(), &Document::audioChanged, this, qOverload<>(&OverviewBar::update));
    connect(view->document(), &Document::selectionChanged, this, qOverload<>(&OverviewBar::update));
}

void OverviewBar::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x18, 0x18, 0x18));
    Document *doc = m_view->document();
    const int64_t n = doc->frames();
    if (n == 0 || doc->channels() == 0)
        return;
    const PeakCache &pk = m_view->peaks();
    const int w = width() - 46;
    const double fpp = double(n) / std::max(1, w);
    const int mid = height() / 2;
    const double half = height() / 2.0 - 3;
    p.setPen(Theme::waveform().darker(150));
    for (int x = 0; x < w; ++x) {
        float lo = 0, hi = 0;
        for (int c = 0; c < doc->channels(); ++c) {
            float mn, mx;
            pk.range(doc->buffer(), c, int64_t(x * fpp), std::max(int64_t(x * fpp) + 1, int64_t((x + 1) * fpp)), mn, mx);
            lo = std::min(lo, mn);
            hi = std::max(hi, mx);
        }
        p.drawLine(x, int(mid - hi * half), x, int(mid - lo * half));
    }
    if (doc->hasSelection()) {
        const double x0 = doc->selectionStart() / fpp, x1 = doc->selectionEnd() / fpp;
        p.fillRect(QRectF(x0, 0, std::max(1.0, x1 - x0), height()), QColor(45, 140, 235, 60));
    }
    const double vx = m_view->leftFrame() / fpp;
    const double vw = std::max(3.0, m_view->visibleFrames() / fpp);
    p.setPen(QPen(QColor(0xe0, 0xe0, 0xe0), 1));
    p.setBrush(QColor(255, 255, 255, 22));
    p.drawRect(QRectF(vx, 1, std::min(vw, w - vx - 1), height() - 3));
    if (m_view->playhead() >= 0) {
        p.setPen(Theme::playhead());
        const double px = m_view->playhead() / fpp;
        p.drawLine(QPointF(px, 0), QPointF(px, height()));
    }
}

void OverviewBar::centreOn(int x)
{
    const int64_t n = m_view->document()->frames();
    const int w = std::max(1, width() - 46);
    const double frame = double(x) / w * n;
    m_view->scrollTo(frame - m_view->visibleFrames() / 2);
}

void OverviewBar::mousePressEvent(QMouseEvent *e)
{
    centreOn(e->pos().x());
}

void OverviewBar::mouseMoveEvent(QMouseEvent *e)
{
    if (e->buttons() & Qt::LeftButton)
        centreOn(e->pos().x());
}

EditorWidget::EditorWidget(Document *doc, QWidget *parent) : QWidget(parent), m_doc(doc)
{
    m_view = new WaveformView(doc, this);
    m_overview = new OverviewBar(m_view, this);
    m_scroll = new QScrollBar(Qt::Horizontal, this);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_overview);
    lay->addWidget(m_view, 1);
    lay->addWidget(m_scroll);
    connect(m_view, &WaveformView::viewChanged, this, &EditorWidget::syncScrollBar);
    connect(m_scroll, &QScrollBar::valueChanged, this, [this](int v) {
        if (!m_syncing)
            m_view->scrollTo(double(v) * m_view->framesPerPixel());
    });
}

void EditorWidget::syncScrollBar()
{
    m_syncing = true;
    const double fpp = m_view->framesPerPixel();
    const double totalPx = double(m_doc->frames()) / fpp;
    const int page = m_view->laneWidth();
    m_scroll->setRange(0, int(std::max(0.0, std::min(2e9, totalPx - page))));
    m_scroll->setPageStep(page);
    m_scroll->setSingleStep(std::max(1, page / 20));
    m_scroll->setValue(int(std::min(2e9, m_view->leftFrame() / fpp)));
    m_syncing = false;
}
