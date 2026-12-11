#include "WaveformView.h"

#include "Theme.h"
#include "core/Analysis.h"
#include "core/Document.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

namespace {
constexpr int kRuler = 24;
constexpr int kScale = 46; // amplitude / frequency scale on the right
constexpr int kGap = 2;
constexpr double kMinFpp = 1.0 / 64.0;

QRgb heat(double t) // 0..1 → black, indigo, magenta, orange, yellow, white
{
    static const QColor stops[] = {QColor(0, 0, 0), QColor(32, 12, 74), QColor(120, 28, 109), QColor(212, 72, 66),
                                   QColor(250, 160, 30), QColor(252, 254, 164)};
    t = std::clamp(t, 0.0, 1.0) * 5.0;
    const int i = std::min(4, int(t));
    const double f = t - i;
    const QColor &a = stops[i], &b = stops[i + 1];
    return qRgb(int(a.red() + (b.red() - a.red()) * f), int(a.green() + (b.green() - a.green()) * f),
                int(a.blue() + (b.blue() - a.blue()) * f));
}
} // namespace

WaveformView::WaveformView(Document *doc, QWidget *parent) : QWidget(parent), m_doc(doc), m_autoScroll(new QTimer(this))
{
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumHeight(160);
    setAttribute(Qt::WA_OpaquePaintEvent);
    m_autoScroll->setInterval(30);
    connect(m_autoScroll, &QTimer::timeout, this, &WaveformView::autoScrollTick);
    connect(doc, &Document::audioChanged, this, [this] {
        clampView();
        update();
        emit viewChanged();
    });
    connect(doc, &Document::selectionChanged, this, qOverload<>(&WaveformView::update));
    connect(doc, &Document::markersChanged, this, qOverload<>(&WaveformView::update));
}

const PeakCache &WaveformView::peaks()
{
    if (m_doc && m_peaksRevision != m_doc->revision()) {
        m_peaks.build(m_doc->buffer());
        m_peaksRevision = m_doc->revision();
    }
    return m_peaks;
}

void WaveformView::setMode(Mode m)
{
    if (m_mode == m)
        return;
    m_mode = m;
    m_specKey.clear();
    update();
}

int WaveformView::laneWidth() const
{
    return std::max(1, width() - kScale);
}

QRect WaveformView::lanesRect() const
{
    return QRect(0, kRuler, laneWidth(), height() - kRuler);
}

QRect WaveformView::laneRect(int c) const
{
    const int n = std::max(1, m_doc ? m_doc->channels() : 1);
    const QRect all = lanesRect();
    const int h = (all.height() - kGap * (n - 1)) / n;
    return QRect(0, all.top() + c * (h + kGap), all.width(), h);
}

double WaveformView::frameAt(double x) const
{
    return m_left + x * m_fpp;
}

double WaveformView::xAt(double frame) const
{
    return (frame - m_left) / m_fpp;
}

void WaveformView::clampView()
{
    if (!m_doc)
        return;
    const double n = double(m_doc->frames());
    const double maxFpp = std::max(kMinFpp, n / laneWidth());
    m_fpp = std::clamp(m_fpp, kMinFpp, std::max(kMinFpp, maxFpp));
    const double vis = m_fpp * laneWidth();
    m_left = std::clamp(m_left, 0.0, std::max(0.0, n - vis));
}

void WaveformView::setView(double left, double fpp)
{
    m_fitPending = false;
    m_left = left;
    m_fpp = fpp;
    clampView();
    update();
    emit viewChanged();
}

void WaveformView::scrollTo(double left)
{
    setView(left, m_fpp);
}

void WaveformView::zoomBy(double factor, double anchorFrame)
{
    const double ax = xAt(anchorFrame);
    const double fpp = m_fpp / factor;
    setView(anchorFrame - ax * std::clamp(fpp, kMinFpp, 1e12), fpp);
}

void WaveformView::zoomToFit()
{
    if (!m_doc)
        return;
    setView(0, std::max(kMinFpp, double(m_doc->frames()) / laneWidth()));
}

void WaveformView::zoomToRange(int64_t start, int64_t end)
{
    if (end <= start)
        return;
    const double pad = (end - start) * 0.02;
    const double fpp = (end - start + 2 * pad) / laneWidth();
    setView(start - pad, fpp);
}

void WaveformView::setPlayhead(int64_t frame)
{
    if (frame == m_playhead)
        return;
    const int oldX = int(xAt(double(m_playhead)));
    m_playhead = frame;
    const int newX = int(xAt(double(frame)));
    // Wide enough for the 12 px head triangle plus antialiasing, or its edges are left behind.
    constexpr int kHalf = 9;
    update(QRect(oldX - kHalf, 0, 2 * kHalf + 1, height()));
    update(QRect(newX - kHalf, 0, 2 * kHalf + 1, height()));
}

void WaveformView::followPlayhead()
{
    if (m_playhead < 0 || m_dragging)
        return;
    const double vis = visibleFrames();
    if (double(m_playhead) > m_left + vis * 0.98 || double(m_playhead) < m_left)
        scrollTo(double(m_playhead) - vis * 0.02);
}

void WaveformView::resizeEvent(QResizeEvent *)
{
    if (m_fitPending && m_doc && m_doc->frames() > 0 && laneWidth() > 50) {
        zoomToFit();
        m_fitPending = true; // keep fitting until the user zooms
    } else {
        clampView();
    }
    emit viewChanged();
}

// ---------------------------------------------------------------- painting

void WaveformView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0x12, 0x12, 0x12));
    if (!m_doc || m_doc->channels() == 0) {
        p.setPen(QColor(0x70, 0x70, 0x70));
        p.drawText(rect(), Qt::AlignCenter, tr("Empty file. Record, paste or generate audio to begin."));
        return;
    }
    peaks();
    drawRuler(p);

    // Selection background spans every lane.
    const QRect lanes = lanesRect();
    if (m_doc->hasSelection()) {
        const double x0 = std::max(0.0, xAt(double(m_doc->selectionStart())));
        const double x1 = std::min(double(lanes.width()), xAt(double(m_doc->selectionEnd())));
        if (x1 > x0)
            p.fillRect(QRectF(x0, lanes.top(), std::max(1.0, x1 - x0), lanes.height()), QColor(255, 255, 255, 38));
    }

    if (m_mode == Mode::Spectral)
        drawSpectralLanes(p);
    else
        for (int c = 0; c < m_doc->channels(); ++c)
            drawWaveformLane(p, c, laneRect(c));

    if (m_doc->hasSelection() && m_mode == Mode::Spectral) {
        const double x0 = xAt(double(m_doc->selectionStart())), x1 = xAt(double(m_doc->selectionEnd()));
        p.fillRect(QRectF(x0, lanes.top(), x1 - x0, lanes.height()), QColor(255, 255, 255, 40));
    }

    // Markers.
    for (const Marker &m : m_doc->markers()) {
        const double x = xAt(double(m.frame));
        if (x < -1 || x > lanes.width() + 1)
            continue;
        p.setPen(QPen(Theme::marker(), 1, Qt::DashLine));
        p.drawLine(QPointF(x, kRuler), QPointF(x, height()));
    }

    // Cursor (when not selecting) and playhead.
    if (!m_doc->hasSelection()) {
        const double x = xAt(double(m_doc->cursor()));
        if (x >= 0 && x <= lanes.width()) {
            p.setPen(QPen(QColor(0xe8, 0xe8, 0xe8, 200), 1));
            p.drawLine(QPointF(x + 0.5, kRuler), QPointF(x + 0.5, height()));
        }
    }
    if (m_playhead >= 0) {
        const double x = xAt(double(m_playhead));
        if (x >= 0 && x <= lanes.width()) {
            p.setPen(QPen(Theme::playhead(), 1.5));
            p.drawLine(QPointF(x, 0), QPointF(x, height()));
            QPolygonF tri({QPointF(x - 6, 0), QPointF(x + 6, 0), QPointF(x, 8)});
            p.setBrush(Theme::playhead());
            p.setPen(Qt::NoPen);
            p.drawPolygon(tri);
        }
    }

    // Scale gutter.
    const QRect gutter(laneWidth(), 0, kScale, height());
    p.fillRect(gutter, QColor(0x1a, 0x1a, 0x1a));
    p.setPen(QColor(0x2a, 0x2a, 0x2a));
    p.drawLine(gutter.topLeft(), gutter.bottomLeft());
    QFont small = font();
    small.setPointSizeF(7.5);
    p.setFont(small);
    p.setPen(QColor(0x90, 0x90, 0x90));
    for (int c = 0; c < m_doc->channels(); ++c) {
        const QRect r = laneRect(c);
        if (m_mode == Mode::Waveform) {
            const int mid = r.center().y();
            const int half = r.height() / 2 - 2;
            const struct { double v; const char *t; } ticks[] = {{1.0, "0"}, {0.5, "-6"}, {0.25, "-12"}};
            for (const auto &t : ticks) {
                for (int s : {-1, 1}) {
                    if (s < 0 && t.v >= 1.0)
                        continue; // the lane below labels its own top edge
                    const int y = mid - int(s * t.v * half);
                    p.drawLine(gutter.left(), y, gutter.left() + 4, y);
                    p.drawText(QRect(gutter.left() + 6, y - 7, kScale - 8, 14), Qt::AlignVCenter | Qt::AlignLeft,
                               QString::fromLatin1(t.t));
                }
            }
            p.drawText(QRect(gutter.left() + 6, mid - 7, kScale - 8, 14), Qt::AlignVCenter, QStringLiteral("-∞"));
        } else {
            const double nyq = m_doc->sampleRate() / 2.0;
            for (double f : {100.0, 1000.0, 10000.0}) {
                if (f >= nyq)
                    continue;
                const double t = std::log(f / 40.0) / std::log(nyq / 40.0);
                const int y = r.bottom() - int(t * r.height());
                p.drawLine(gutter.left(), y, gutter.left() + 4, y);
                p.drawText(QRect(gutter.left() + 6, y - 7, kScale - 8, 14), Qt::AlignVCenter,
                           f >= 1000 ? QStringLiteral("%1k").arg(f / 1000) : QString::number(f));
            }
        }
        if (m_doc->channels() > 1) {
            static const char *names[] = {"L", "R", "C", "LFE", "Ls", "Rs", "7", "8"};
            p.setPen(QColor(0xc8, 0xc8, 0xc8));
            p.drawText(QRect(4, r.top() + 2, 40, 14), Qt::AlignLeft, QString::fromLatin1(names[std::min(c, 7)]));
            p.setPen(QColor(0x90, 0x90, 0x90));
        }
    }
}

void WaveformView::drawRuler(QPainter &p)
{
    const QRect r(0, 0, laneWidth(), kRuler);
    p.fillRect(QRect(0, 0, width(), kRuler), QColor(0x1e, 0x1e, 0x1e));
    p.setPen(QColor(0x2c, 0x2c, 0x2c));
    p.drawLine(0, kRuler - 1, width(), kRuler - 1);
    const int rate = std::max(1, m_doc->sampleRate());
    const double pxPerSec = rate / m_fpp;
    static const double steps[] = {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30,
                                   60, 120, 300, 600, 900, 1800, 3600};
    double step = steps[std::size(steps) - 1];
    for (double s : steps)
        if (s * pxPerSec >= 90) {
            step = s;
            break;
        }
    const double t0 = m_left / rate, t1 = (m_left + visibleFrames()) / rate;
    QFont small = font();
    small.setPointSizeF(7.5);
    p.setFont(small);
    const bool hours = m_doc->frames() >= int64_t(3600) * rate;
    for (double t = std::floor(t0 / step) * step; t <= t1 + step; t += step) {
        const double x = xAt(t * rate);
        if (x < -100 || x > r.width() + 100)
            continue;
        p.setPen(QColor(0x6a, 0x6a, 0x6a));
        p.drawLine(QPointF(x, kRuler - 9), QPointF(x, kRuler - 1));
        for (int k = 1; k < 5; ++k) {
            const double xs = x + k * step * pxPerSec / 5;
            p.drawLine(QPointF(xs, kRuler - 4), QPointF(xs, kRuler - 1));
        }
        QString label = formatTime(t, hours);
        if (step >= 1)
            label = label.section(QLatin1Char('.'), 0, 0);
        p.setPen(QColor(0xa8, 0xa8, 0xa8));
        p.drawText(QRectF(x + 3, 1, 120, kRuler - 10), Qt::AlignLeft | Qt::AlignVCenter, label);
    }
    // Selection band in the ruler.
    if (m_doc->hasSelection()) {
        const double x0 = xAt(double(m_doc->selectionStart())), x1 = xAt(double(m_doc->selectionEnd()));
        p.fillRect(QRectF(x0, kRuler - 4, x1 - x0, 3), Theme::accent());
    }
    // Marker flags.
    for (const Marker &m : m_doc->markers()) {
        const double x = xAt(double(m.frame));
        if (x < -150 || x > r.width())
            continue;
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::marker());
        p.drawPolygon(QPolygonF({QPointF(x, 2), QPointF(x + 7, 6), QPointF(x, 10)}));
        p.setPen(Theme::marker().lighter(120));
        p.drawText(QRectF(x + 9, 0, 140, 12), Qt::AlignLeft | Qt::AlignVCenter, m.name);
    }
}

void WaveformView::drawWaveformLane(QPainter &p, int c, const QRect &r)
{
    const AudioBuffer &b = m_doc->buffer();
    const int mid = r.center().y();
    const double half = r.height() / 2.0 - 2;
    p.setPen(QColor(0x26, 0x26, 0x26));
    p.drawLine(r.left(), int(mid - half * 0.5), r.right(), int(mid - half * 0.5));
    p.drawLine(r.left(), int(mid + half * 0.5), r.right(), int(mid + half * 0.5));
    p.setPen(QColor(0x34, 0x34, 0x34));
    p.drawLine(r.left(), mid, r.right(), mid);

    const int64_t n = b.frames();
    const int64_t s0 = m_doc->selectionStart(), s1 = m_doc->selectionEnd();
    const bool sel = m_doc->hasSelection();
    const QColor normal = Theme::waveform(), selected = Theme::waveformSelected(), clip(0xff, 0x4d, 0x4d);
    if (m_fpp >= 1.0) {
        for (int x = 0; x < r.width(); ++x) {
            const int64_t f0 = int64_t(frameAt(x)), f1 = int64_t(frameAt(x + 1));
            if (f0 >= n)
                break;
            float mn, mx;
            m_peaks.range(b, c, f0, std::max(f0 + 1, f1), mn, mx);
            const bool clipped = mx >= 0.9999f || mn <= -0.9999f;
            p.setPen(clipped ? clip : (sel && f1 > s0 && f0 < s1 ? selected : normal));
            const int y0 = int(mid - std::clamp(mx, -1.0f, 1.0f) * half);
            const int y1 = int(mid - std::clamp(mn, -1.0f, 1.0f) * half);
            p.drawLine(x, y0, x, std::max(y0, y1));
        }
        return;
    }
    // Zoomed in past one sample per pixel: connect the samples, with dots when they're far apart.
    const float *x = b.channel(c);
    const int64_t first = std::max<int64_t>(0, int64_t(std::floor(m_left)) - 1);
    const int64_t last = std::min<int64_t>(n - 1, int64_t(std::ceil(frameAt(r.width()))) + 1);
    QPainterPath path;
    for (int64_t i = first; i <= last; ++i) {
        const QPointF pt(xAt(double(i)), mid - std::clamp(x[i], -1.0f, 1.0f) * half);
        if (i == first)
            path.moveTo(pt);
        else
            path.lineTo(pt);
    }
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(normal, 1.2));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    if (m_fpp < 0.2) {
        p.setBrush(normal);
        p.setPen(Qt::NoPen);
        for (int64_t i = first; i <= last; ++i)
            p.drawEllipse(QPointF(xAt(double(i)), mid - std::clamp(x[i], -1.0f, 1.0f) * half), 2.5, 2.5);
    }
    p.setRenderHint(QPainter::Antialiasing, false);
}

void WaveformView::drawSpectralLanes(QPainter &p)
{
    const AudioBuffer &b = m_doc->buffer();
    const QRect lanes = lanesRect();
    const QString key = QStringLiteral("%1/%2/%3/%4x%5")
                            .arg(m_doc->revision())
                            .arg(m_left, 0, 'f', 2)
                            .arg(m_fpp, 0, 'g', 10)
                            .arg(lanes.width())
                            .arg(lanes.height());
    if (key != m_specKey) {
        m_specKey = key;
        m_spec = QImage(lanes.size(), QImage::Format_RGB32);
        m_spec.fill(Qt::black);
        const int fftSize = 2048;
        const int half = fftSize / 2 + 1;
        const double nyq = b.sampleRate() / 2.0;
        std::vector<double> db, re, im;
        for (int c = 0; c < b.channels(); ++c) {
            const QRect lr = laneRect(c).translated(0, -kRuler);
            // Map each image row of this lane to an FFT bin (log frequency, 40 Hz .. Nyquist).
            std::vector<int> rowBin(size_t(std::max(1, lr.height())));
            for (int y = 0; y < lr.height(); ++y) {
                const double t = 1.0 - double(y) / std::max(1, lr.height() - 1);
                const double f = 40.0 * std::pow(nyq / 40.0, t);
                rowBin[size_t(y)] = std::clamp(int(f / nyq * (half - 1)), 0, half - 1);
            }
            for (int x = 0; x < lr.width(); ++x) {
                const int64_t centre = int64_t(frameAt(x + 0.5));
                if (centre >= b.frames())
                    break;
                Analysis::stftColumn(b.channel(c), b.frames(), centre, fftSize, db, re, im);
                for (int y = 0; y < lr.height(); ++y) {
                    // Take the loudest bin between this row and the next so high octaves don't alias.
                    const int b0 = rowBin[size_t(y)];
                    const int b1 = y > 0 ? rowBin[size_t(y - 1)] : b0;
                    double v = db[size_t(b0)];
                    for (int k = b0 + 1; k < b1; ++k)
                        v = std::max(v, db[size_t(k)]);
                    const double t = (v + 110.0) / 110.0;
                    m_spec.setPixel(x, lr.top() + y, heat(t));
                }
            }
        }
    }
    p.drawImage(lanes.topLeft(), m_spec);
}

// ---------------------------------------------------------------- mouse

void WaveformView::mousePressEvent(QMouseEvent *e)
{
    if (!m_doc || e->button() != Qt::LeftButton)
        return;
    setFocus();
    m_pressPos = e->pos();
    m_lastMouseX = e->pos().x();
    const int64_t f = std::clamp<int64_t>(int64_t(std::llround(frameAt(e->pos().x()))), 0, m_doc->frames());
    if (e->pos().y() < kRuler) {
        m_rulerDrag = true;
        m_doc->setCursor(f);
        emit seekRequested(f);
        return;
    }
    if (e->modifiers() & Qt::ShiftModifier) {
        // Extend from whichever end of the selection is further away.
        const int64_t a = m_doc->selectionStart(), b = m_doc->selectionEnd();
        m_anchor = std::llabs(f - a) > std::llabs(f - b) ? a : b;
        m_doc->setSelection(m_anchor, f);
    } else {
        m_anchor = f;
    }
    m_dragging = true;
    m_autoScroll->start();
}

void WaveformView::mouseMoveEvent(QMouseEvent *e)
{
    m_lastMouseX = e->pos().x();
    if (m_doc) {
        const double f = std::clamp(frameAt(e->pos().x()), 0.0, double(m_doc->frames()));
        QString info = formatTime(f / std::max(1, m_doc->sampleRate()));
        if (m_mode == Mode::Spectral && e->pos().y() > kRuler) {
            for (int c = 0; c < m_doc->channels(); ++c) {
                const QRect r = laneRect(c);
                if (r.contains(e->pos())) {
                    const double nyq = m_doc->sampleRate() / 2.0;
                    const double t = 1.0 - double(e->pos().y() - r.top()) / std::max(1, r.height() - 1);
                    const double hz = 40.0 * std::pow(nyq / 40.0, t);
                    info += QStringLiteral("   %1 Hz (%2)").arg(int(hz)).arg(Analysis::noteName(hz));
                }
            }
        }
        emit hoverInfo(info);
    }
    if (m_rulerDrag && m_doc) {
        const int64_t f = std::clamp<int64_t>(int64_t(frameAt(e->pos().x())), 0, m_doc->frames());
        m_doc->setCursor(f);
        emit seekRequested(f);
        return;
    }
    if (!m_dragging || !m_doc)
        return;
    if ((e->pos() - m_pressPos).manhattanLength() < 3 && !(e->modifiers() & Qt::ShiftModifier))
        return;
    const int64_t f = std::clamp<int64_t>(int64_t(std::llround(frameAt(e->pos().x()))), 0, m_doc->frames());
    m_doc->setSelection(m_anchor, f);
}

void WaveformView::mouseReleaseEvent(QMouseEvent *e)
{
    m_autoScroll->stop();
    if (m_rulerDrag) {
        m_rulerDrag = false;
        return;
    }
    if (!m_dragging || !m_doc)
        return;
    m_dragging = false;
    if ((e->pos() - m_pressPos).manhattanLength() < 3 && !(e->modifiers() & Qt::ShiftModifier)) {
        m_doc->setCursor(m_anchor);
        emit seekRequested(m_anchor);
    }
}

void WaveformView::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (m_doc && e->button() == Qt::LeftButton && e->pos().y() >= kRuler) {
        m_dragging = false;
        m_autoScroll->stop();
        m_doc->selectAll();
    }
}

void WaveformView::autoScrollTick()
{
    if (!m_dragging || !m_doc)
        return;
    const int w = laneWidth();
    double dx = 0;
    if (m_lastMouseX < 0)
        dx = m_lastMouseX;
    else if (m_lastMouseX > w)
        dx = m_lastMouseX - w;
    if (dx == 0)
        return;
    scrollTo(m_left + dx * m_fpp * 0.5);
    const int64_t f = std::clamp<int64_t>(int64_t(frameAt(std::clamp(m_lastMouseX, 0, w))), 0, m_doc->frames());
    m_doc->setSelection(m_anchor, f);
}

void WaveformView::wheelEvent(QWheelEvent *e)
{
    if (!m_doc)
        return;
    const QPoint d = e->angleDelta();
    if ((e->modifiers() & Qt::ShiftModifier) || std::abs(d.x()) > std::abs(d.y())) {
        const int delta = std::abs(d.x()) > std::abs(d.y()) ? d.x() : d.y();
        scrollTo(m_left - delta / 120.0 * visibleFrames() * 0.15);
    } else {
        const double factor = std::pow(1.25, d.y() / 120.0);
        zoomBy(factor, frameAt(e->position().x()));
    }
    e->accept();
}

void WaveformView::leaveEvent(QEvent *)
{
    emit hoverInfo(QString());
}
