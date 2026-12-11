#include "EffectVisuals.h"

#include "core/Analysis.h"
#include "core/Dsp.h"
#include "core/FFmpeg.h"

#include <QFutureWatcher>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>
#include <deque>

// ============================================================================ shared helpers
namespace {

const QColor kBg(0x16, 0x18, 0x20);
const QColor kPanel(0x1c, 0x1f, 0x29);
const QColor kBorder(0x30, 0x34, 0x42);
const QColor kGrid(0x2c, 0x30, 0x3c);
const QColor kText(0x9a, 0x9f, 0xae);
const QColor kGreen(0x3e, 0xd6, 0x8e);
const QColor kAmber(0xf2, 0xc4, 0x4a);
const QColor kRed(0xff, 0x5a, 0x5a);
const QColor kTeal(0x3f, 0xc8, 0xe0);
const QColor kViolet(0xa7, 0x7b, 0xff);

double clampd(double v, double lo, double hi) { return std::max(lo, std::min(hi, v)); }

void panel(QPainter &p, const QRectF &r, const QString &title = {})
{
    p.setPen(QPen(kBorder, 1));
    p.setBrush(kPanel);
    p.drawRoundedRect(r, 6, 6);
    p.setBrush(Qt::NoBrush);
    if (!title.isEmpty()) {
        QFont f = p.font();
        f.setPointSizeF(7.5);
        f.setBold(true);
        p.setFont(f);
        p.setPen(kText);
        p.drawText(r.adjusted(8, 4, -8, 0), Qt::AlignLeft | Qt::AlignTop, title.toUpper());
    }
}

void smallFont(QPainter &p, double pt = 7.5, bool bold = false)
{
    QFont f = p.font();
    f.setPointSizeF(pt);
    f.setBold(bold);
    p.setFont(f);
}

// Per-block level in dB (peak or RMS), all channels combined. -100 for silence.
std::vector<float> envelopeDb(const AudioBuffer &b, int64_t block, bool rms)
{
    std::vector<float> out;
    const int64_t n = b.frames();
    block = std::max<int64_t>(1, block);
    for (int64_t s = 0; s < n; s += block) {
        const int64_t e = std::min(n, s + block);
        double acc = 0;
        for (int c = 0; c < b.channels(); ++c) {
            const float *x = b.channel(c);
            for (int64_t i = s; i < e; ++i)
                acc = rms ? acc + double(x[i]) * x[i] : std::max(acc, double(std::fabs(x[i])));
        }
        double lin = rms ? std::sqrt(acc / double((e - s) * std::max(1, b.channels()))) : acc;
        out.push_back(lin > 1e-5 ? float(20 * std::log10(lin)) : -100.0f);
    }
    return out;
}

AudioBuffer applied(const Effects::Effect *fx, const AudioBuffer &src, const Effects::Values &v)
{
    AudioBuffer b = src;
    QString err;
    if (!fx->apply(b, v, &err))
        return src;
    return b;
}

// Magnitude response of a linear effect, measured by running it on an impulse.
std::vector<double> responseDb(const Effects::Effect *fx, const Effects::Values &v, int rate, int n = 16384)
{
    AudioBuffer imp(1, n, rate);
    imp.channel(0)[0] = 1.0f;
    QString err;
    fx->apply(imp, v, &err);
    std::vector<double> re(static_cast<size_t>(n)), im(static_cast<size_t>(n), 0.0);
    for (int i = 0; i < n && i < imp.frames(); ++i)
        re[size_t(i)] = imp.channel(0)[i];
    Analysis::fft(re, im);
    std::vector<double> out(static_cast<size_t>(n / 2 + 1));
    for (int k = 0; k <= n / 2; ++k) {
        const double m = std::sqrt(re[size_t(k)] * re[size_t(k)] + im[size_t(k)] * im[size_t(k)]);
        out[size_t(k)] = m > 1e-9 ? 20 * std::log10(m) : -180;
    }
    return out;
}

QRgb heat(double t)
{
    static const QColor stops[] = {QColor(10, 10, 22), QColor(40, 16, 84), QColor(128, 32, 116), QColor(214, 74, 70),
                                   QColor(250, 164, 34), QColor(252, 250, 170)};
    t = clampd(t, 0, 1) * 5.0;
    const int i = std::min(4, int(t));
    const double f = t - i;
    const QColor &a = stops[i], &b = stops[i + 1];
    return qRgb(int(a.red() + (b.red() - a.red()) * f), int(a.green() + (b.green() - a.green()) * f),
                int(a.blue() + (b.blue() - a.blue()) * f));
}

QString dbText(double db) { return db <= -99 ? QStringLiteral("-∞") : QString::number(db, 'f', 1); }

} // namespace

// ============================================================================ base

EffectVisual::EffectVisual(const Effects::Effect &fx, ComputeFn compute, QWidget *parent)
    : QWidget(parent), m_fx(fx), m_compute(std::move(compute)), m_debounce(new QTimer(this))
{
    m_debounce->setSingleShot(true);
    m_debounce->setInterval(120);
    connect(m_debounce, &QTimer::timeout, this, &EffectVisual::runCompute);
    setMouseTracking(true);
    m_values = fx.defaults();
}

void EffectVisual::setSource(const AudioBuffer &src)
{
    m_src = src;
    requestCompute();
}

void EffectVisual::setValues(const Effects::Values &v)
{
    bool changed = false;
    for (auto it = v.begin(); it != v.end(); ++it)
        if (m_values.value(it.key(), std::nan("")) != it.value()) {
            m_values.insert(it.key(), it.value());
            changed = true;
        }
    if (changed) {
        requestCompute();
        update();
    }
}

void EffectVisual::setPlayhead(int64_t frame)
{
    if (frame == m_playhead)
        return;
    m_playhead = frame;
    playheadMoved();
}

void EffectVisual::requestCompute()
{
    if (m_compute)
        m_debounce->start();
}

void EffectVisual::runCompute()
{
    if (m_computing) {
        m_pending = true;
        return;
    }
    m_computing = true;
    const ComputeFn fn = m_compute;
    const AudioBuffer src = m_src;
    const Effects::Values vals = m_values;
    auto *watcher = new QFutureWatcher<std::any>(this);
    connect(watcher, &QFutureWatcher<std::any>::finished, this, [this, watcher] {
        accept(watcher->result());
        watcher->deleteLater();
        m_computing = false;
        update();
        if (m_pending) {
            m_pending = false;
            runCompute();
        }
    });
    watcher->setFuture(QtConcurrent::run([fn, src, vals] { return fn(src, vals); }));
}

void EffectVisual::edit(const QString &key, double value)
{
    for (const Effects::Param &p : m_fx.params)
        if (p.key == key) {
            value = clampd(value, p.min, p.max);
            const double scale = std::pow(10.0, p.decimals);
            value = std::round(value * scale) / scale;
        }
    if (m_values.value(key) == value)
        return;
    m_values.insert(key, value);
    emit valuesEdited(m_values);
    requestCompute();
    update();
}

// ============================================================================ dynamics
// Compressor, limiter and gate: transfer curve with draggable handles, a live dot that rides the
// curve during preview, level meters, and a history box of input, output and gain reduction.
namespace {

struct DynData
{
    std::vector<float> in, out;
    int64_t block = 480;
};

class DynamicsVisual : public EffectVisual
{
public:
    DynamicsVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx,
                       [pfx = &fx](const AudioBuffer &src, const Effects::Values &v) -> std::any {
                           DynData d;
                           if (src.isEmpty())
                               return d;
                           d.block = std::max<int64_t>(1, src.sampleRate() / 100);
                           d.in = envelopeDb(src, d.block, false);
                           d.out = envelopeDb(applied(pfx, src, v), d.block, false);
                           return d;
                       },
                       parent)
    {
    }

protected:
    void accept(std::any data) override { m_data = std::any_cast<DynData>(data); }

    void playheadMoved() override
    {
        if (m_playhead < 0)
            m_trail.clear();
        else if (const int k = blockAt(m_playhead); k >= 0)
            m_trail.push_back(QPointF(m_data.in[size_t(k)], m_data.out[size_t(k)]));
        while (m_trail.size() > 26)
            m_trail.pop_front();
        update();
    }

    double curve(double x) const
    {
        const QString id = m_fx.id;
        if (id == QLatin1String("limiter"))
            return std::min(x + val(QStringLiteral("input")), val(QStringLiteral("ceiling")));
        if (id == QLatin1String("gate"))
            return x >= val(QStringLiteral("threshold")) ? x : x + val(QStringLiteral("floor"));
        Dsp::CompressorSettings s;
        s.thresholdDb = val(QStringLiteral("threshold"));
        s.ratio = val(QStringLiteral("ratio"));
        s.kneeDb = val(QStringLiteral("knee"));
        s.makeupDb = val(QStringLiteral("makeup"));
        return Dsp::compressorCurveDb(s, x);
    }

    int blockAt(int64_t frame) const
    {
        if (m_data.in.empty() || frame < 0)
            return -1;
        return int(std::min<int64_t>(int64_t(m_data.in.size()) - 1, frame / m_data.block));
    }

    // ------------------------------------------------------------ layout
    QRectF plotRect() const
    {
        const QRectF r = QRectF(rect()).adjusted(6, 6, -6, -6);
        const double top = r.height() * 0.64;
        const double side = std::min(top - 42, r.width() * 0.6 - 40);
        return QRectF(r.left() + 36, r.top() + 30, side, side);
    }
    QRectF meterRect() const
    {
        const QRectF r = QRectF(rect()).adjusted(6, 6, -6, -6);
        const QRectF pr = plotRect();
        return QRectF(pr.right() + 20, r.top(), r.right() - pr.right() - 20, pr.bottom() + 18 - r.top());
    }
    QRectF historyRect() const
    {
        const QRectF r = QRectF(rect()).adjusted(6, 6, -6, -6);
        const double y = plotRect().bottom() + 30;
        return QRectF(r.left(), y, r.width(), r.bottom() - y);
    }
    double lo() const { return m_fx.id == QLatin1String("gate") ? -90.0 : -60.0; }
    QPointF toPlot(double inDb, double outDb) const
    {
        const QRectF pr = plotRect();
        return QPointF(pr.left() + (clampd(inDb, lo(), 0) - lo()) / -lo() * pr.width(),
                       pr.bottom() - (clampd(outDb, lo() - 6, 6) - lo()) / -lo() * pr.height());
    }
    double inFromX(double x) const { return lo() + (x - plotRect().left()) / plotRect().width() * -lo(); }
    double outFromY(double y) const { return lo() + (plotRect().bottom() - y) / plotRect().height() * -lo(); }

    struct Handle
    {
        QPointF pos;
        QString key;
        bool vertical;
        QString tip;
    };
    QList<Handle> handles() const
    {
        QList<Handle> h;
        const QString id = m_fx.id;
        if (id == QLatin1String("compressor")) {
            const double t = val(QStringLiteral("threshold"));
            h << Handle{toPlot(t, curve(t)), QStringLiteral("threshold"), false, tr("Drag sideways: threshold")};
            h << Handle{toPlot(0, curve(0)), QStringLiteral("ratio"), true, tr("Drag up/down: ratio")};
            h << Handle{toPlot(lo(), curve(lo())), QStringLiteral("makeup"), true, tr("Drag up/down: make-up gain")};
        } else if (id == QLatin1String("limiter")) {
            const double c = val(QStringLiteral("ceiling"));
            h << Handle{toPlot(c - val(QStringLiteral("input")), c), QStringLiteral("ceiling"), true, tr("Drag up/down: ceiling")};
            h << Handle{toPlot(lo(), curve(lo())), QStringLiteral("input"), true, tr("Drag up/down: input boost")};
        } else {
            const double t = val(QStringLiteral("threshold"));
            h << Handle{toPlot(t, t), QStringLiteral("threshold"), false, tr("Drag sideways: threshold")};
            const double fx = (lo() + t) / 2; // on the turned-down part of the curve
            h << Handle{toPlot(fx, curve(fx)), QStringLiteral("floor"), true, tr("Drag up/down: how far it turns down")};
        }
        return h;
    }

    // ------------------------------------------------------------ painting
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        const QRectF pr = plotRect();
        panel(p, pr.adjusted(-34, -18, 8, 22), tr("Transfer curve"));

        // Grid and axes.
        smallFont(p);
        for (int db = int(lo()); db <= 0; db += 10) {
            const QPointF a = toPlot(db, lo()), b = toPlot(db, 0);
            p.setPen(QPen(kGrid, 1));
            p.drawLine(QPointF(a.x(), pr.top()), QPointF(a.x(), pr.bottom()));
            const double y = toPlot(lo(), db).y();
            p.drawLine(QPointF(pr.left(), y), QPointF(pr.right(), y));
            p.setPen(kText);
            p.drawText(QRectF(pr.left() - 32, y - 7, 28, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
            if (db > int(lo()))
                p.drawText(QRectF(a.x() - 14, pr.bottom() + 2, 28, 14), Qt::AlignCenter, QString::number(db));
            (void)b;
        }
        p.save();
        p.setClipRect(pr);
        p.setPen(QPen(QColor(255, 255, 255, 50), 1));
        p.drawLine(toPlot(lo(), lo()), toPlot(0, 0));

        // The curve.
        QPainterPath path;
        for (int i = 0; i <= 240; ++i) {
            const double x = lo() + i * (-lo()) / 240.0;
            const QPointF pt = toPlot(x, curve(x));
            i == 0 ? path.moveTo(pt) : path.lineTo(pt);
        }
        p.setPen(QPen(QColor(62, 214, 142, 70), 7, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(path);
        p.setPen(QPen(kGreen, 2.4, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(path);

        // Live: the trail and the current point.
        if (m_playhead >= 0 && !m_trail.empty()) {
            for (size_t i = 0; i < m_trail.size(); ++i) {
                const double a = double(i + 1) / m_trail.size();
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(242, 196, 74, int(30 + 120 * a)));
                p.drawEllipse(toPlot(m_trail[i].x(), m_trail[i].y()), 2 + 2 * a, 2 + 2 * a);
            }
            const QPointF cur = m_trail.back();
            p.setPen(QPen(QColor(255, 255, 255, 90), 1, Qt::DashLine));
            p.drawLine(toPlot(cur.x(), lo() - 6), toPlot(cur.x(), 6));
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(kGreen, 2));
            p.drawEllipse(toPlot(cur.x(), curve(cur.x())), 6, 6);
            p.setPen(Qt::NoPen);
            p.setBrush(kAmber);
            p.drawEllipse(toPlot(cur.x(), cur.y()), 5.5, 5.5);
        }
        p.restore();

        // Handles.
        for (const Handle &h : handles()) {
            const bool hot = h.key == m_hot;
            p.setPen(QPen(Qt::white, 1.5));
            p.setBrush(hot ? kAmber : QColor(0x24, 0x28, 0x34));
            p.drawEllipse(h.pos, hot ? 7 : 5.5, hot ? 7 : 5.5);
        }
        p.setPen(kText);
        smallFont(p, 7);
        p.drawText(QRectF(pr.left(), pr.bottom() + 14, pr.width(), 12), Qt::AlignCenter, tr("input level (dB)"));

        paintMeters(p);
        paintHistory(p);
    }

    void paintMeters(QPainter &p)
    {
        const QRectF r = meterRect();
        panel(p, r, tr("Now"));
        double in = -100, out = -100;
        bool live = false;
        if (const int k = blockAt(m_playhead); k >= 0) {
            in = m_data.in[size_t(k)];
            out = m_data.out[size_t(k)];
            live = true;
        }
        const double gr = live ? std::max(0.0, in - out) : 0;
        const QRectF bars = r.adjusted(14, 30, -14, -54);
        const double bw = std::min(26.0, bars.width() / 4.2);
        struct B
        {
            QString name;
            double value;
            QColor color;
            bool reduction;
        };
        const B items[] = {{tr("IN"), in, QColor(0xc8, 0xc8, 0xd0), false},
                           {tr("OUT"), out, kGreen, false},
                           {tr("GR"), gr, kRed, true}};
        for (int i = 0; i < 3; ++i) {
            const double x = bars.left() + i * (bars.width() - bw) / 2.0;
            const QRectF track(x, bars.top(), bw, bars.height());
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0x12, 0x14, 0x1a));
            p.drawRoundedRect(track, 3, 3);
            double frac;
            QRectF fill;
            if (items[i].reduction) {
                frac = clampd(items[i].value / 24.0, 0, 1);
                fill = QRectF(track.left(), track.top(), bw, track.height() * frac);
            } else {
                frac = clampd((items[i].value + 60) / 60.0, 0, 1);
                fill = QRectF(track.left(), track.bottom() - track.height() * frac, bw, track.height() * frac);
            }
            p.setBrush(items[i].color);
            p.drawRoundedRect(fill, 3, 3);
            smallFont(p, 7, true);
            p.setPen(kText);
            p.drawText(QRectF(x - 10, bars.bottom() + 4, bw + 20, 12), Qt::AlignCenter, items[i].name);
            smallFont(p, 8);
            p.setPen(items[i].color);
            const QString txt = !live ? QStringLiteral("–")
                                      : items[i].reduction ? (items[i].value < 0.05 ? QStringLiteral("0.0")
                                                                                    : QStringLiteral("-%1").arg(items[i].value, 0, 'f', 1))
                                                           : dbText(items[i].value);
            p.drawText(QRectF(x - 14, bars.bottom() + 17, bw + 28, 14), Qt::AlignCenter, txt);
        }
        smallFont(p, 7);
        p.setPen(kText);
        if (!live) {
            double maxGr = 0;
            for (size_t i = 0; i < m_data.in.size() && i < m_data.out.size(); ++i)
                if (m_data.in[i] > -60)
                    maxGr = std::max(maxGr, double(m_data.in[i] - m_data.out[i]));
            p.drawText(r.adjusted(8, 0, -8, -6), Qt::AlignBottom | Qt::AlignHCenter | Qt::TextWordWrap,
                       m_data.in.empty() ? tr("Analysing…")
                                         : tr("Up to %1 dB of gain reduction.\nPress Preview to watch it move.").arg(maxGr, 0, 'f', 1));
        }
    }

    void paintHistory(QPainter &p)
    {
        const QRectF r = historyRect();
        panel(p, r, tr("Input (grey) · output (green) · gain reduction (red)"));
        const QRectF a = r.adjusted(8, 20, -8, -8);
        if (m_data.in.empty())
            return;
        const size_t n = m_data.in.size();
        auto x = [&](size_t i) { return a.left() + double(i) / std::max<size_t>(1, n - 1) * a.width(); };
        auto y = [&](double db) { return a.bottom() - clampd((db + 60) / 60.0, 0, 1) * a.height(); };
        // Threshold / ceiling.
        const double thr = m_fx.id == QLatin1String("limiter") ? val(QStringLiteral("ceiling")) : val(QStringLiteral("threshold"));
        p.setPen(QPen(QColor(242, 196, 74, 140), 1, Qt::DashLine));
        p.drawLine(QPointF(a.left(), y(thr)), QPointF(a.right(), y(thr)));
        // Input fill.
        QPainterPath inPath;
        inPath.moveTo(a.left(), a.bottom());
        for (size_t i = 0; i < n; ++i)
            inPath.lineTo(x(i), y(m_data.in[i]));
        inPath.lineTo(a.right(), a.bottom());
        inPath.closeSubpath();
        p.fillPath(inPath, QColor(200, 200, 215, 55));
        // Gain reduction from the top.
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 90, 90, 150));
        const double colW = std::max(1.0, a.width() / n);
        for (size_t i = 0; i < n && i < m_data.out.size(); ++i) {
            const double gr = std::max(0.0, double(m_data.in[i] - m_data.out[i]));
            if (m_data.in[i] < -70 || gr < 0.05)
                continue;
            p.drawRect(QRectF(x(i) - colW / 2, a.top(), colW, a.height() * 0.45 * std::min(1.0, gr / 24.0)));
        }
        // Output line.
        QPainterPath outPath;
        for (size_t i = 0; i < m_data.out.size(); ++i)
            i == 0 ? outPath.moveTo(x(i), y(m_data.out[i])) : outPath.lineTo(x(i), y(m_data.out[i]));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(kGreen, 1.4));
        p.drawPath(outPath);
        if (const int k = blockAt(m_playhead); k >= 0) {
            p.setPen(QPen(kAmber, 1.5));
            p.drawLine(QPointF(x(size_t(k)), a.top()), QPointF(x(size_t(k)), a.bottom()));
        }
    }

    // ------------------------------------------------------------ mouse
    void mousePressEvent(QMouseEvent *e) override
    {
        m_drag.clear();
        for (const Handle &h : handles())
            if (QLineF(h.pos, e->position()).length() < 11)
                m_drag = h.key;
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const QPointF pos = e->position();
        if (m_drag.isEmpty()) {
            QString hot, tip;
            for (const Handle &h : handles())
                if (QLineF(h.pos, pos).length() < 11) {
                    hot = h.key;
                    tip = h.tip;
                }
            if (hot != m_hot) {
                m_hot = hot;
                setCursor(hot.isEmpty() ? Qt::ArrowCursor : Qt::SizeAllCursor);
                setToolTip(tip);
                update();
            }
            return;
        }
        const double inDb = inFromX(pos.x()), outDb = outFromY(pos.y());
        if (m_drag == QLatin1String("threshold")) {
            edit(m_drag, inDb);
        } else if (m_drag == QLatin1String("ratio")) {
            const double t = val(QStringLiteral("threshold"));
            const double rise = outDb - val(QStringLiteral("makeup")) - t; // output above threshold at 0 dB in
            edit(m_drag, rise <= 0.05 ? 30.0 : -t / rise);
        } else if (m_drag == QLatin1String("makeup")) {
            edit(m_drag, outDb - lo());
        } else if (m_drag == QLatin1String("ceiling")) {
            edit(m_drag, outDb);
        } else if (m_drag == QLatin1String("input")) {
            edit(m_drag, outDb - lo());
        } else if (m_drag == QLatin1String("floor")) {
            edit(m_drag, outDb - (lo() + val(QStringLiteral("threshold"))) / 2);
        }
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_drag.clear(); }

private:
    DynData m_data;
    std::deque<QPointF> m_trail;
    QString m_drag, m_hot;
};

// ============================================================================ spectrum
// EQ, filters, hum, noise reduction, de-esser: the selection's spectrum before (grey) and after
// (green), the filter's exact response curve (yellow) with draggable nodes, and a live analyzer.
struct SpecData
{
    std::vector<double> src, out, response;
    AudioBuffer processed;
};

bool isLinear(const QString &id)
{
    return id == QLatin1String("highpass") || id == QLatin1String("lowpass") || id == QLatin1String("eqband") ||
           id == QLatin1String("graphiceq") || id == QLatin1String("hum");
}

class SpectrumVisual : public EffectVisual
{
public:
    SpectrumVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx,
                       [pfx = &fx](const AudioBuffer &src, const Effects::Values &v) -> std::any {
                           SpecData d;
                           const int rate = src.sampleRate() > 0 ? src.sampleRate() : 48000;
                           if (isLinear(pfx->id))
                               d.response = responseDb(pfx, v, rate);
                           if (!src.isEmpty()) {
                               d.src = Analysis::averageSpectrum(src, 4096);
                               d.processed = applied(pfx, src, v);
                               d.out = Analysis::averageSpectrum(d.processed, 4096);
                           }
                           return d;
                       },
                       parent)
    {
    }

protected:
    void accept(std::any data) override { m_data = std::any_cast<SpecData>(data); }

    void playheadMoved() override
    {
        m_live.clear();
        if (m_playhead >= 0 && !m_data.processed.isEmpty()) {
            std::vector<double> re, im;
            Analysis::stftColumn(m_data.processed.channel(0), m_data.processed.frames(), m_playhead, 4096, m_live, re, im);
        }
        update();
    }

    int rate() const { return m_src.sampleRate() > 0 ? m_src.sampleRate() : 48000; }
    double nyq() const { return rate() / 2.0; }
    QRectF plot() const { return QRectF(rect()).adjusted(44, 26, -44, -26); }
    double xFor(double f) const
    {
        const QRectF r = plot();
        return r.left() + std::log(clampd(f, 20, nyq()) / 20.0) / std::log(nyq() / 20.0) * r.width();
    }
    double fAt(double x) const
    {
        const QRectF r = plot();
        return 20.0 * std::pow(nyq() / 20.0, clampd((x - r.left()) / r.width(), 0, 1));
    }
    // Spectrum axis: -100..0 dBFS. Response axis: ±24 dB.
    double ySpec(double db) const { return plot().bottom() - clampd((db + 100) / 100.0, 0, 1) * plot().height(); }
    double yResp(double db) const { return plot().center().y() - clampd(db, -24, 24) / 24.0 * plot().height() / 2; }
    double respAt(double y) const { return (plot().center().y() - y) / (plot().height() / 2) * 24.0; }

    double binValue(const std::vector<double> &v, double f0, double f1) const
    {
        if (v.empty())
            return -200;
        const int n = int(v.size());
        int b0 = int(f0 / nyq() * (n - 1)), b1 = std::max(b0 + 1, int(f1 / nyq() * (n - 1)));
        double best = -200;
        for (int b = std::max(0, b0); b < std::min(b1, n); ++b)
            best = std::max(best, v[size_t(b)]);
        return best;
    }

    // smooth: moving-average half-width in pixels (spectra look like hair without it).
    QPainterPath curvePath(const std::vector<double> &v, bool response, int smooth = 3) const
    {
        QPainterPath path;
        const QRectF r = plot();
        const int w = int(r.width());
        std::vector<double> vals(static_cast<size_t>(w + 1));
        for (int px = 0; px <= w; ++px) {
            const double f0 = fAt(r.left() + px), f1 = fAt(r.left() + px + 1);
            if (response) {
                const int n = int(v.size());
                const double pos = clampd(std::sqrt(f0 * f1) / nyq() * (n - 1), 0, n - 1);
                const int i0 = int(pos), i1 = std::min(n - 1, i0 + 1);
                vals[size_t(px)] = v[size_t(i0)] + (v[size_t(i1)] - v[size_t(i0)]) * (pos - i0);
            } else {
                vals[size_t(px)] = std::max(-120.0, binValue(v, f0, f1));
            }
        }
        for (int px = 0; px <= w; ++px) {
            double val = vals[size_t(px)];
            if (!response && smooth > 0) {
                double sum = 0;
                int cnt = 0;
                for (int k = std::max(0, px - smooth); k <= std::min(w, px + smooth); ++k) {
                    sum += vals[size_t(k)];
                    ++cnt;
                }
                val = sum / cnt;
            }
            const QPointF pt(r.left() + px, response ? yResp(val) : ySpec(val));
            px == 0 ? path.moveTo(pt) : path.lineTo(pt);
        }
        return path;
    }

    struct Node
    {
        QPointF pos;
        QString xKey, yKey;
    };
    QList<Node> nodes() const
    {
        QList<Node> n;
        const QString id = m_fx.id;
        if (id == QLatin1String("eqband")) {
            const bool notch = int(val(QStringLiteral("type"))) == 3;
            n << Node{QPointF(xFor(val(QStringLiteral("freq"))), yResp(notch ? -24 : val(QStringLiteral("gain")))),
                      QStringLiteral("freq"), notch ? QString() : QStringLiteral("gain")};
        } else if (id == QLatin1String("highpass") || id == QLatin1String("lowpass")) {
            n << Node{QPointF(xFor(val(QStringLiteral("freq"))), yResp(-3)), QStringLiteral("freq"), QString()};
        } else if (id == QLatin1String("graphiceq")) {
            for (size_t i = 0; i < Dsp::kGraphicEqBands.size(); ++i)
                if (Dsp::kGraphicEqBands[i] < nyq() * 0.9)
                    n << Node{QPointF(xFor(Dsp::kGraphicEqBands[i]), yResp(val(QStringLiteral("b%1").arg(i)))), QString(),
                              QStringLiteral("b%1").arg(i)};
        }
        return n;
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        const QRectF r = plot();
        const bool linear = isLinear(m_fx.id);
        panel(p, r.adjusted(-40, -22, 40, 22),
              linear ? tr("Response (yellow) over the spectrum before (grey) and after (green)")
                     : tr("Spectrum before (grey) and after (green); red is what's removed"));
        smallFont(p);
        for (double f : {20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0}) {
            if (f > nyq())
                break;
            p.setPen(QPen(kGrid, 1));
            p.drawLine(QPointF(xFor(f), r.top()), QPointF(xFor(f), r.bottom()));
            p.setPen(kText);
            p.drawText(QRectF(xFor(f) - 20, r.bottom() + 3, 40, 14), Qt::AlignCenter,
                       f >= 1000 ? QStringLiteral("%1k").arg(f / 1000) : QString::number(int(f)));
        }
        for (int db = -100; db <= 0; db += 20) {
            p.setPen(kText);
            p.drawText(QRectF(r.left() - 40, ySpec(db) - 7, 34, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
        }
        if (linear) {
            for (int db = -24; db <= 24; db += 6) {
                p.setPen(QPen(db == 0 ? QColor(255, 255, 255, 60) : kGrid, 1, db == 0 ? Qt::SolidLine : Qt::DotLine));
                p.drawLine(QPointF(r.left(), yResp(db)), QPointF(r.right(), yResp(db)));
                p.setPen(kAmber.darker(120));
                p.drawText(QRectF(r.right() + 6, yResp(db) - 7, 34, 14), Qt::AlignLeft | Qt::AlignVCenter,
                           (db > 0 ? QStringLiteral("+") : QString()) + QString::number(db));
            }
        }
        p.save();
        p.setClipRect(r);
        if (!m_data.src.empty()) {
            QPainterPath src = curvePath(m_data.src, false);
            QPainterPath fill = src;
            fill.lineTo(r.right(), r.bottom());
            fill.lineTo(r.left(), r.bottom());
            fill.closeSubpath();
            p.fillPath(fill, QColor(200, 200, 215, 45));
            if (!linear && !m_data.out.empty()) {
                // Shade the difference: what the effect took out.
                for (int px = 0; px < int(r.width()); ++px) {
                    const double f0 = fAt(r.left() + px), f1 = fAt(r.left() + px + 1);
                    const double a = binValue(m_data.src, f0, f1), b = binValue(m_data.out, f0, f1);
                    if (a - b > 0.5) {
                        p.setPen(QPen(QColor(255, 90, 90, 110), 1));
                        p.drawLine(QPointF(r.left() + px, ySpec(a)), QPointF(r.left() + px, ySpec(b)));
                    }
                }
            }
            if (!m_data.out.empty()) {
                p.setPen(QPen(kGreen, 1.3));
                p.setBrush(Qt::NoBrush);
                p.drawPath(curvePath(m_data.out, false));
            }
        }
        if (!m_live.empty()) {
            p.setPen(QPen(QColor(255, 255, 255, 190), 1.2));
            p.drawPath(curvePath(m_live, false, 7));
        }
        if (linear && !m_data.response.empty()) {
            const QPainterPath resp = curvePath(m_data.response, true);
            p.setPen(QPen(QColor(242, 196, 74, 60), 7));
            p.drawPath(resp);
            p.setPen(QPen(kAmber, 2.2));
            p.drawPath(resp);
        }
        p.restore();
        for (const Node &n : nodes()) {
            const bool hot = (n.xKey + n.yKey) == m_hot;
            p.setPen(QPen(Qt::white, 1.5));
            p.setBrush(hot ? kAmber : QColor(0x24, 0x28, 0x34));
            p.drawEllipse(n.pos, hot ? 7.5 : 6, hot ? 7.5 : 6);
        }
        if (m_fx.id == QLatin1String("eqband")) {
            smallFont(p, 7);
            p.setPen(kText);
            p.drawText(QRectF(r.left() + 6, r.top() + 4, 300, 12), Qt::AlignLeft,
                       tr("Drag the node; mouse wheel over it changes the width (Q)"));
        }
        if (m_playhead >= 0) {
            smallFont(p, 7);
            p.setPen(Qt::white);
            p.drawText(QRectF(r.right() - 160, r.top() + 4, 154, 12), Qt::AlignRight, tr("white: live analyzer"));
        }
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        m_drag = -1;
        const auto ns = nodes();
        for (int i = 0; i < ns.size(); ++i)
            if (QLineF(ns[i].pos, e->position()).length() < 12)
                m_drag = i;
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const auto ns = nodes();
        if (m_drag < 0 || m_drag >= ns.size()) {
            QString hot;
            for (const Node &n : ns)
                if (QLineF(n.pos, e->position()).length() < 12)
                    hot = n.xKey + n.yKey;
            if (hot != m_hot) {
                m_hot = hot;
                setCursor(hot.isEmpty() ? Qt::ArrowCursor : Qt::SizeAllCursor);
                update();
            }
            return;
        }
        const Node &n = ns[m_drag];
        if (!n.xKey.isEmpty())
            edit(n.xKey, fAt(e->position().x()));
        if (!n.yKey.isEmpty())
            edit(n.yKey, respAt(e->position().y()));
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_drag = -1; }
    void wheelEvent(QWheelEvent *e) override
    {
        if (m_fx.id != QLatin1String("eqband"))
            return;
        const double q = val(QStringLiteral("q")) * std::pow(1.15, e->angleDelta().y() / 120.0);
        edit(QStringLiteral("q"), q);
        e->accept();
    }

private:
    SpecData m_data;
    std::vector<double> m_live;
    int m_drag = -1;
    QString m_hot;
};

// ============================================================================ reverb and echo
// Top: the room's decay (impulse response per channel) with RT60. Bottom, the "comet": the bright
// line is now; to its left is what has played (white = dry, colour = reverb energy); to its right is
// a projection of how the current moment will ring out, from the impulse response.
struct TailData
{
    std::vector<float> irL, irR, irMean; // dB relative to the loudest point
    double irBlockSec = 0.005;
    double rt60 = -1;
    std::vector<float> dry, wet;
    double envBlockSec = 0.02;
};

class TailVisual : public EffectVisual
{
public:
    TailVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx,
                       [pfx = &fx](const AudioBuffer &src, const Effects::Values &v) -> std::any {
                           TailData d;
                           const bool reverb = pfx->id == QLatin1String("reverb");
                           const int rate = src.sampleRate() > 0 ? src.sampleRate() : 48000;
                           Effects::Values wetOnly = v;
                           if (reverb) {
                               wetOnly.insert(QStringLiteral("dry"), 0);
                               wetOnly.insert(QStringLiteral("tail"), 0);
                           }
                           // Impulse response.
                           AudioBuffer imp(2, int64_t(rate) * 6, rate);
                           imp.channel(0)[0] = imp.channel(1)[0] = 0.5f;
                           const AudioBuffer ir = applied(pfx, imp, wetOnly);
                           d.irBlockSec = reverb ? 0.005 : 0.0015;
                           const int64_t blk = std::max<int64_t>(1, int64_t(d.irBlockSec * rate));
                           auto chanEnv = [&](int c) {
                               AudioBuffer one(1, 0, rate);
                               one.channelVector(0) = ir.channelVector(std::min(c, ir.channels() - 1));
                               return envelopeDb(one, blk, reverb);
                           };
                           d.irL = chanEnv(0);
                           d.irR = chanEnv(1);
                           float peak = -100;
                           for (size_t i = 0; i < d.irL.size(); ++i) {
                               const double pl = std::pow(10.0, d.irL[i] / 10.0), pr = std::pow(10.0, d.irR[i] / 10.0);
                               d.irMean.push_back(float(10 * std::log10(std::max(1e-12, (pl + pr) / 2))));
                               peak = std::max(peak, std::max(d.irL[i], d.irR[i]));
                           }
                           for (auto *v2 : {&d.irL, &d.irR, &d.irMean})
                               for (float &x : *v2)
                                   x = x <= -99 ? -120.0f : x - peak; // silence stays at the floor
                           // RT60: time to fall 60 dB from the peak, else extrapolated from -5..-35 dB.
                           const auto pk = std::max_element(d.irMean.begin(), d.irMean.end()) - d.irMean.begin();
                           double t5 = -1, t35 = -1;
                           for (size_t i = size_t(pk); i < d.irMean.size(); ++i) {
                               if (t5 < 0 && d.irMean[i] < -5)
                                   t5 = (i - pk) * d.irBlockSec;
                               if (t35 < 0 && d.irMean[i] < -35)
                                   t35 = (i - pk) * d.irBlockSec;
                               if (d.irMean[i] < -60) {
                                   d.rt60 = (i - pk) * d.irBlockSec;
                                   break;
                               }
                           }
                           if (d.rt60 < 0 && t5 >= 0 && t35 > t5)
                               d.rt60 = 2 * (t35 - t5);
                           if (!src.isEmpty()) {
                               const int64_t eb = std::max<int64_t>(1, int64_t(d.envBlockSec * src.sampleRate()));
                               d.dry = envelopeDb(src, eb, true);
                               AudioBuffer wet = applied(pfx, src, wetOnly);
                               if (!reverb) // echo: keep only what the effect added
                                   for (int c = 0; c < wet.channels() && c < src.channels(); ++c)
                                       for (int64_t i = 0; i < std::min(wet.frames(), src.frames()); ++i)
                                           wet.channel(c)[i] -= src.channel(c)[i];
                               d.wet = envelopeDb(wet, eb, true);
                           }
                           return d;
                       },
                       parent)
    {
    }

protected:
    void accept(std::any data) override { m_data = std::any_cast<TailData>(data); }

    QRectF decayRect() const
    {
        const QRectF r = QRectF(rect()).adjusted(6, 6, -6, -6);
        return QRectF(r.left(), r.top(), r.width(), r.height() * 0.44);
    }
    QRectF cometRect() const
    {
        const QRectF r = QRectF(rect()).adjusted(6, 6, -6, -6);
        const QRectF d = decayRect();
        return QRectF(r.left(), d.bottom() + 8, r.width(), r.bottom() - d.bottom() - 8);
    }

    double spanSeconds() const
    {
        const bool reverb = m_fx.id == QLatin1String("reverb");
        if (reverb)
            return clampd(m_data.rt60 > 0 ? m_data.rt60 * 1.15 : 2.0, 0.6, 6.0);
        // Echo: up to where the taps drop below -60 dB.
        double last = 0.5;
        for (size_t i = 0; i < m_data.irMean.size(); ++i)
            if (m_data.irMean[i] > -60)
                last = i * m_data.irBlockSec;
        return clampd(last + 0.15, 0.3, 6.0);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        paintDecay(p);
        paintComet(p);
    }

    void paintDecay(QPainter &p)
    {
        const bool reverb = m_fx.id == QLatin1String("reverb");
        const QRectF box = decayRect();
        panel(p, box, reverb ? tr("Room decay: left (teal) and right (violet)") : tr("Echo train"));
        const QRectF r = box.adjusted(36, 22, -12, -20);
        if (m_data.irMean.empty())
            return;
        const double span = spanSeconds();
        auto x = [&](double t) { return r.left() + t / span * r.width(); };
        auto y = [&](double db) { return r.bottom() - clampd((db + 70) / 70.0, 0, 1) * r.height(); };
        smallFont(p);
        for (int db = -60; db <= 0; db += 20) {
            p.setPen(QPen(kGrid, 1));
            p.drawLine(QPointF(r.left(), y(db)), QPointF(r.right(), y(db)));
            p.setPen(kText);
            p.drawText(QRectF(r.left() - 34, y(db) - 7, 30, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(db));
        }
        const double step = span > 3 ? 1.0 : span > 1.2 ? 0.5 : span > 0.6 ? 0.2 : 0.1;
        for (double t = 0; t <= span + 1e-9; t += step) {
            p.setPen(kText);
            p.drawText(QRectF(x(t) - 20, r.bottom() + 2, 40, 14), Qt::AlignCenter, QStringLiteral("%1 s").arg(t, 0, 'g', 3));
        }
        p.save();
        p.setClipRect(r);
        if (reverb) {
            const double pre = val(QStringLiteral("predelay")) / 1000.0;
            if (pre > 0) {
                p.fillRect(QRectF(r.left(), r.top(), x(pre) - r.left(), r.height()), QColor(255, 255, 255, 12));
            }
            for (const auto &[env, color] : {std::make_pair(&m_data.irL, kTeal), std::make_pair(&m_data.irR, kViolet)}) {
                QPainterPath path;
                path.moveTo(r.left(), r.bottom());
                for (size_t i = 0; i < env->size(); ++i) {
                    const double t = i * m_data.irBlockSec;
                    if (t > span)
                        break;
                    path.lineTo(x(t), y((*env)[i]));
                }
                path.lineTo(x(std::min(span, env->size() * m_data.irBlockSec)), r.bottom());
                path.closeSubpath();
                QColor c = color;
                c.setAlpha(80);
                p.fillPath(path, c);
                p.setPen(QPen(color, 1.2));
                p.setBrush(Qt::NoBrush);
                p.drawPath(path);
            }
        } else {
            // Echo: one spike per repeat.
            const auto &e = m_data.irMean;
            for (size_t i = 0; i + 1 < e.size(); ++i) {
                const double t = i * m_data.irBlockSec;
                if (t > span)
                    break;
                if (e[i] > -60 && (i == 0 || e[i] >= e[i - 1]) && e[i] > e[i + 1]) {
                    const QColor c = i * m_data.irBlockSec < 0.003 ? QColor(240, 240, 240) : kTeal;
                    p.setPen(QPen(c, 2.5, Qt::SolidLine, Qt::RoundCap));
                    p.drawLine(QPointF(x(t), r.bottom()), QPointF(x(t), y(e[i])));
                    p.setPen(Qt::NoPen);
                    p.setBrush(c);
                    p.drawEllipse(QPointF(x(t), y(e[i])), 3.5, 3.5);
                }
            }
        }
        p.restore();
        smallFont(p, 8, true);
        if (reverb && m_data.rt60 > 0) {
            const double t = std::min(m_data.rt60, span);
            p.setPen(QPen(kAmber, 1, Qt::DashLine));
            p.drawLine(QPointF(x(t), r.top()), QPointF(x(t), r.bottom()));
            p.setPen(kAmber);
            p.drawText(QRectF(x(t) - 150, r.top(), 146, 14), Qt::AlignRight,
                       tr("RT60 %1 s").arg(m_data.rt60, 0, 'f', 2));
        }
        if (!reverb) {
            p.setPen(kTeal);
            p.drawText(QRectF(r.right() - 220, r.top(), 216, 14), Qt::AlignRight,
                       tr("repeats every %1 ms").arg(int(val(QStringLiteral("delay")))));
        }
        if (computing()) {
            smallFont(p, 7);
            p.setPen(kText);
            p.drawText(box.adjusted(0, 4, -8, 0), Qt::AlignRight | Qt::AlignTop, tr("updating…"));
        }
    }

    void paintComet(QPainter &p)
    {
        const QRectF box = cometRect();
        panel(p, box, tr("Comet: what has played (left) · now · how this moment rings out (right)"));
        const QRectF r = box.adjusted(10, 22, -10, -18);
        if (m_data.dry.empty())
            return;
        const double nowX = r.left() + r.width() * 0.66;
        const double past = 3.0;                             // seconds shown left of now
        const double secPerPx = past / (nowX - r.left());
        const double blk = m_data.envBlockSec;
        int nowBlock;
        if (m_playhead >= 0) {
            nowBlock = int(std::min<int64_t>(int64_t(m_data.dry.size()) - 1, int64_t(m_playhead / (blk * std::max(1, m_src.sampleRate())))));
        } else {
            nowBlock = int(std::max_element(m_data.dry.begin(), m_data.dry.end()) - m_data.dry.begin());
        }
        auto y = [&](double db) { return r.bottom() - clampd((db + 60) / 60.0, 0, 1) * r.height(); };
        p.save();
        p.setClipRect(r);
        // Past: reverb energy as a glow, dry signal as a white outline.
        QPainterPath dryPath;
        bool started = false;
        for (int px = int(r.left()); px < int(nowX); ++px) {
            const double t = (px - nowX) * secPerPx;
            const int k = nowBlock + int(std::floor(t / blk));
            if (k < 0)
                continue;
            if (k < int(m_data.wet.size())) {
                const double w = m_data.wet[size_t(k)];
                const double fade = 0.35 + 0.65 * (1.0 - (nowX - px) / (nowX - r.left()));
                QLinearGradient g(0, y(w), 0, r.bottom());
                g.setColorAt(0, QColor(63, 200, 224, int(200 * fade)));
                g.setColorAt(1, QColor(167, 123, 255, int(40 * fade)));
                p.fillRect(QRectF(px, y(w), 1.2, r.bottom() - y(w)), g);
            }
            const QPointF pt(px, y(m_data.dry[size_t(std::min<int>(k, int(m_data.dry.size()) - 1))]));
            started ? dryPath.lineTo(pt) : dryPath.moveTo(pt);
            started = true;
        }
        p.setPen(QPen(QColor(255, 255, 255, 200), 1.2));
        p.drawPath(dryPath);

        // Future: the current level shaped by the impulse response.
        const double nowDry = m_data.dry[size_t(nowBlock)];
        const double futureSpan = (r.right() - nowX) * secPerPx;
        QPainterPath comet;
        comet.moveTo(nowX, r.bottom());
        for (int px = int(nowX); px <= int(r.right()); ++px) {
            const double t = (px - nowX) * secPerPx;
            const size_t i = size_t(t / m_data.irBlockSec);
            const double db = i < m_data.irMean.size() ? nowDry + m_data.irMean[i] : -100;
            comet.lineTo(px, y(db));
        }
        comet.lineTo(r.right(), r.bottom());
        comet.closeSubpath();
        QLinearGradient cg(nowX, 0, r.right(), 0);
        cg.setColorAt(0, QColor(242, 196, 74, 200));
        cg.setColorAt(0.4, QColor(63, 200, 224, 120));
        cg.setColorAt(1, QColor(167, 123, 255, 10));
        p.fillPath(comet, cg);
        p.setPen(QPen(QColor(242, 196, 74, 160), 1, Qt::DashLine));
        p.setBrush(Qt::NoBrush);
        p.drawPath(comet);
        p.restore();

        // Now line and head.
        p.setPen(QPen(kAmber, 2));
        p.drawLine(QPointF(nowX, r.top()), QPointF(nowX, r.bottom()));
        p.setPen(Qt::NoPen);
        QRadialGradient halo(QPointF(nowX, y(nowDry)), 14);
        halo.setColorAt(0, QColor(255, 240, 200, 255));
        halo.setColorAt(1, QColor(242, 196, 74, 0));
        p.setBrush(halo);
        p.drawEllipse(QPointF(nowX, y(nowDry)), 14, 14);
        smallFont(p, 7);
        p.setPen(kText);
        p.drawText(QRectF(r.left(), r.bottom() + 2, 120, 12), Qt::AlignLeft, tr("%1 s ago").arg(past, 0, 'f', 0));
        p.drawText(QRectF(nowX - 60, r.bottom() + 2, 120, 12), Qt::AlignCenter,
                   m_playhead >= 0 ? tr("now") : tr("loudest moment"));
        p.drawText(QRectF(r.right() - 120, r.bottom() + 2, 120, 12), Qt::AlignRight,
                   tr("+%1 s").arg(futureSpan, 0, 'f', 1));
    }

private:
    TailData m_data;
};

// ============================================================================ modulation
// Chorus, flanger, phaser: pink noise through the effect, as a spectrogram. The moving notches are
// the sweep you hear. A scan line plays across it and the LFO is drawn on top.
struct ModData
{
    QImage image;
    double seconds = 4;
};

class ModulationVisual : public EffectVisual
{
public:
    ModulationVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx,
                       [pfx = &fx](const AudioBuffer &, const Effects::Values &v) -> std::any {
                           ModData d;
                           const int rate = 44100;
                           AudioBuffer noise = Dsp::noise(Dsp::NoiseColor::Pink, -12, d.seconds, rate, 2, 7);
                           const AudioBuffer out = applied(pfx, noise, v);
                           const int cols = 360, rows = 150;
                           QImage img(cols, rows, QImage::Format_RGB32);
                           std::vector<double> db, re, im;
                           const double nyq = rate / 2.0;
                           std::vector<std::vector<double>> colsDb(static_cast<size_t>(cols));
                           double peak = -200;
                           for (int c = 0; c < cols; ++c) {
                               const int64_t centre = int64_t((c + 0.5) / cols * out.frames());
                               Analysis::stftColumn(out.channel(0), out.frames(), centre, 2048, db, re, im);
                               colsDb[size_t(c)] = db;
                               for (double x : db)
                                   peak = std::max(peak, x);
                           }
                           for (int c = 0; c < cols; ++c)
                               for (int y = 0; y < rows; ++y) {
                                   const double t = 1.0 - double(y) / (rows - 1);
                                   const double f = 60.0 * std::pow(nyq / 60.0, t);
                                   const auto &col = colsDb[size_t(c)];
                                   const int bin = std::clamp(int(f / nyq * (col.size() - 1)), 0, int(col.size()) - 1);
                                   img.setPixel(c, y, heat((col[size_t(bin)] - peak + 48) / 48.0));
                               }
                           d.image = img;
                           return d;
                       },
                       parent),
          m_anim(new QTimer(this))
    {
        m_anim->setInterval(33);
        connect(m_anim, &QTimer::timeout, this, [this] {
            m_scan = std::fmod(m_scan + 0.033, m_data.seconds);
            update();
        });
        m_anim->start();
        // Doesn't depend on the selection, so compute straight away.
        requestCompute();
    }

protected:
    void accept(std::any data) override { m_data = std::any_cast<ModData>(data); }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        const QRectF box = QRectF(rect()).adjusted(6, 6, -6, -6);
        panel(p, box, tr("Pink noise through the effect: the moving notches are the sweep you hear"));
        const QRectF r = box.adjusted(40, 46, -12, -22);
        if (!m_data.image.isNull())
            p.drawImage(r, m_data.image);
        smallFont(p);
        p.setPen(kText);
        const double nyq = 22050;
        for (double f : {100.0, 1000.0, 10000.0}) {
            const double t = std::log(f / 60.0) / std::log(nyq / 60.0);
            const double yy = r.bottom() - t * r.height();
            p.drawText(QRectF(r.left() - 38, yy - 7, 34, 14), Qt::AlignRight | Qt::AlignVCenter,
                       f >= 1000 ? QStringLiteral("%1k").arg(f / 1000) : QString::number(int(f)));
        }
        for (int s = 0; s <= int(m_data.seconds); ++s)
            p.drawText(QRectF(r.left() + s / m_data.seconds * r.width() - 20, r.bottom() + 3, 40, 14), Qt::AlignCenter,
                       QStringLiteral("%1 s").arg(s));
        // LFO strip above the spectrogram.
        const double speed = val(QStringLiteral("speed"));
        const QRectF lfo(r.left(), box.top() + 22, r.width(), 18);
        QPainterPath path;
        for (int px = 0; px <= int(lfo.width()); ++px) {
            const double t = px / lfo.width() * m_data.seconds;
            const QPointF pt(lfo.left() + px, lfo.center().y() - std::sin(2 * 3.14159265358979 * speed * t) * lfo.height() / 2);
            px == 0 ? path.moveTo(pt) : path.lineTo(pt);
        }
        p.setPen(QPen(kAmber, 1.4));
        p.drawPath(path);
        p.setPen(kAmber);
        p.drawText(QRectF(box.left() + 4, lfo.top(), 34, lfo.height()), Qt::AlignLeft | Qt::AlignVCenter, tr("LFO"));
        p.drawText(QRectF(lfo.right() - 300, lfo.top() - 14, 300, 12), Qt::AlignRight,
                   tr("%1 Hz · one sweep every %2 s").arg(speed, 0, 'f', 2).arg(1.0 / std::max(0.01, speed), 0, 'f', 1));
        // Scan line.
        const double sx = r.left() + m_scan / m_data.seconds * r.width();
        p.setPen(QPen(QColor(255, 255, 255, 150), 1.5));
        p.drawLine(QPointF(sx, lfo.top()), QPointF(sx, r.bottom()));
        if (computing()) {
            p.setPen(kText);
            p.drawText(box.adjusted(0, 4, -8, 0), Qt::AlignRight | Qt::AlignTop, tr("updating…"));
        }
    }

private:
    ModData m_data;
    QTimer *m_anim;
    double m_scan = 0;
};

// ============================================================================ before / after
// Level, fade, restoration and time effects: the waveform before (grey) and after (green), with
// clipping in red, 0 dBFS lines, and the change in peak, loudness and length.
struct LevelData
{
    std::vector<std::pair<float, float>> before, after;
    double lenBefore = 0, lenAfter = 0;
    double peakBefore = -200, peakAfter = -200, lufsBefore = -200, lufsAfter = -200;
    bool clipped = false;
};

class LevelVisual : public EffectVisual
{
public:
    LevelVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx,
                       [pfx = &fx](const AudioBuffer &src, const Effects::Values &v) -> std::any {
                           LevelData d;
                           if (src.isEmpty())
                               return d;
                           const AudioBuffer out = applied(pfx, src, v);
                           const int64_t total = std::max(src.frames(), out.frames());
                           const int cols = 700;
                           auto minmax = [&](const AudioBuffer &b, std::vector<std::pair<float, float>> &dst) {
                               dst.assign(static_cast<size_t>(cols), {0.0f, 0.0f});
                               for (int c = 0; c < cols; ++c) {
                                   const int64_t s = int64_t(double(c) / cols * total), e = int64_t(double(c + 1) / cols * total);
                                   float mn = 0, mx = 0;
                                   for (int ch = 0; ch < b.channels(); ++ch)
                                       for (int64_t i = s; i < std::min(e, b.frames()); ++i) {
                                           mn = std::min(mn, b.channel(ch)[i]);
                                           mx = std::max(mx, b.channel(ch)[i]);
                                       }
                                   dst[size_t(c)] = {mn, mx};
                               }
                           };
                           minmax(src, d.before);
                           minmax(out, d.after);
                           d.lenBefore = src.seconds();
                           d.lenAfter = out.seconds();
                           d.peakBefore = Dsp::gainToDb(src.peak());
                           d.peakAfter = Dsp::gainToDb(out.peak());
                           d.clipped = out.peak() > 1.0f;
                           if (src.seconds() >= 0.5) {
                               d.lufsBefore = Analysis::integratedLoudness(src);
                               d.lufsAfter = Analysis::integratedLoudness(out);
                           }
                           return d;
                       },
                       parent)
    {
    }

protected:
    void accept(std::any data) override { m_data = std::any_cast<LevelData>(data); }

    QRectF plot() const { return QRectF(rect()).adjusted(46, 30, -14, -46); }
    double yFor(double v) const { return plot().center().y() - clampd(v, -1.25, 1.25) / 1.25 * plot().height() / 2; }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        const QRectF r = plot();
        panel(p, r.adjusted(-42, -26, 10, 42), tr("Waveform before (grey) and after (green)"));
        smallFont(p);
        for (double v : {1.0, 0.5, 0.0, -0.5, -1.0}) {
            const bool full = std::fabs(v) == 1.0;
            p.setPen(QPen(full ? QColor(255, 90, 90, 150) : kGrid, 1, full ? Qt::DashLine : Qt::SolidLine));
            p.drawLine(QPointF(r.left(), yFor(v)), QPointF(r.right(), yFor(v)));
            p.setPen(full ? kRed : kText);
            p.drawText(QRectF(r.left() - 44, yFor(v) - 7, 40, 14), Qt::AlignRight | Qt::AlignVCenter,
                       v == 0 ? QStringLiteral("-∞") : full ? QStringLiteral("0 dB") : QStringLiteral("-6"));
        }
        if (m_data.before.empty())
            return;
        const size_t n = m_data.before.size();
        const double colW = r.width() / n;
        for (size_t i = 0; i < n; ++i) {
            const double x = r.left() + (i + 0.5) * colW;
            p.setPen(QPen(QColor(200, 200, 215, 70), std::max(1.0, colW)));
            p.drawLine(QPointF(x, yFor(m_data.before[i].second)), QPointF(x, yFor(m_data.before[i].first)));
        }
        for (size_t i = 0; i < n; ++i) {
            const double x = r.left() + (i + 0.5) * colW;
            const auto [mn, mx] = m_data.after[i];
            const bool clip = mx > 1.0f || mn < -1.0f;
            p.setPen(QPen(clip ? QColor(255, 90, 90, 230) : QColor(62, 214, 142, 190), std::max(1.0, colW * 0.8)));
            p.drawLine(QPointF(x, yFor(mx)), QPointF(x, yFor(mn)));
        }
        // Outline of the original on top, so it stays visible where the new waveform covers it.
        QPainterPath top, bottom;
        for (size_t i = 0; i < n; ++i) {
            const double x = r.left() + (i + 0.5) * colW;
            i == 0 ? top.moveTo(x, yFor(m_data.before[i].second)) : top.lineTo(x, yFor(m_data.before[i].second));
            i == 0 ? bottom.moveTo(x, yFor(m_data.before[i].first)) : bottom.lineTo(x, yFor(m_data.before[i].first));
        }
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(220, 220, 232, 150), 1));
        p.drawPath(top);
        p.drawPath(bottom);
        // Length markers when the effect changes the length.
        const double total = std::max(m_data.lenBefore, m_data.lenAfter);
        if (std::fabs(m_data.lenBefore - m_data.lenAfter) > 0.001 && total > 0) {
            for (const auto &[len, color] : {std::make_pair(m_data.lenBefore, QColor(200, 200, 215)), std::make_pair(m_data.lenAfter, kGreen)}) {
                const double x = r.left() + len / total * r.width();
                p.setPen(QPen(color, 1.2, Qt::DashLine));
                p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
            }
        }
        // Normalize: the target line is a handle.
        if (m_fx.id == QLatin1String("normalize")) {
            const double t = std::pow(10.0, val(QStringLiteral("target")) / 20.0);
            p.setPen(QPen(kAmber, m_hot ? 2.4 : 1.4));
            p.drawLine(QPointF(r.left(), yFor(t)), QPointF(r.right(), yFor(t)));
            p.drawLine(QPointF(r.left(), yFor(-t)), QPointF(r.right(), yFor(-t)));
            smallFont(p, 7);
            p.setPen(kAmber);
            p.drawText(QRectF(r.right() - 220, yFor(t) - 15, 216, 12), Qt::AlignRight, tr("target peak, drag to change"));
        } else if (m_fx.id == QLatin1String("amplify")) {
            smallFont(p, 7);
            p.setPen(kText);
            p.drawText(QRectF(r.left() + 6, r.top() + 4, 300, 12), Qt::AlignLeft, tr("Drag up or down to change the gain"));
        }
        if (m_playhead >= 0 && total > 0 && m_src.sampleRate() > 0) {
            const double x = r.left() + (double(m_playhead) / m_src.sampleRate()) / total * r.width();
            p.setPen(QPen(kAmber, 1.5));
            p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        }
        // Summary.
        smallFont(p, 8.5, true);
        QStringList parts;
        parts << tr("Peak %1 → %2 dBFS").arg(dbText(m_data.peakBefore), dbText(m_data.peakAfter));
        if (m_data.lufsBefore > -70)
            parts << tr("Loudness %1 → %2 LUFS").arg(dbText(m_data.lufsBefore), dbText(m_data.lufsAfter));
        if (std::fabs(m_data.lenBefore - m_data.lenAfter) > 0.001)
            parts << tr("Length %1 → %2 s").arg(m_data.lenBefore, 0, 'f', 2).arg(m_data.lenAfter, 0, 'f', 2);
        if (m_fx.id == QLatin1String("speed"))
            parts << tr("Pitch %1%2 semitones")
                         .arg(val(QStringLiteral("speed")) >= 100 ? QStringLiteral("+") : QString())
                         .arg(12 * std::log2(val(QStringLiteral("speed")) / 100.0), 0, 'f', 1);
        p.setPen(m_data.clipped ? kRed : QColor(0xe0, 0xe0, 0xe6));
        if (m_data.clipped)
            parts << tr("CLIPS");
        p.drawText(QRectF(r.left(), r.bottom() + 16, r.width(), 18), Qt::AlignCenter, parts.join(QStringLiteral("   ·   ")));
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        m_pressY = e->position().y();
        m_startGain = val(QStringLiteral("gain"));
        m_dragging = m_fx.id == QLatin1String("amplify") ||
                     (m_fx.id == QLatin1String("normalize") && nearTarget(e->position().y()));
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const double y = e->position().y();
        if (!m_dragging) {
            const bool hot = m_fx.id == QLatin1String("normalize") && nearTarget(y);
            if (hot != m_hot) {
                m_hot = hot;
                update();
            }
            setCursor(m_fx.id == QLatin1String("amplify") || hot ? Qt::SizeVerCursor : Qt::ArrowCursor);
            return;
        }
        if (m_fx.id == QLatin1String("amplify")) {
            edit(QStringLiteral("gain"), m_startGain + (m_pressY - y) * 0.1);
        } else {
            const double v = std::fabs((plot().center().y() - y) / (plot().height() / 2) * 1.25);
            edit(QStringLiteral("target"), 20 * std::log10(std::max(0.01, v)));
        }
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_dragging = false; }

private:
    bool nearTarget(double y) const
    {
        const double t = std::pow(10.0, val(QStringLiteral("target")) / 20.0);
        return std::fabs(y - yFor(t)) < 8 || std::fabs(y - yFor(-t)) < 8;
    }
    LevelData m_data;
    bool m_dragging = false, m_hot = false;
    double m_pressY = 0, m_startGain = 0;
};

// ============================================================================ pitch
// A piano keyboard: where A4 (440 Hz) lands after the shift.
class PitchVisual : public EffectVisual
{
public:
    PitchVisual(const Effects::Effect &fx, QWidget *parent)
        : EffectVisual(fx, [](const AudioBuffer &, const Effects::Values &) -> std::any { return {}; }, parent)
    {
        setMinimumHeight(200);
    }
    QSize sizeHint() const override { return {640, 260}; }

protected:
    void accept(std::any) override {}

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), kBg);
        const QRectF box = QRectF(rect()).adjusted(6, 6, -6, -6);
        panel(p, box, tr("Where the note A4 lands"));
        const double semis = val(QStringLiteral("semitones"));
        const int from = 69;
        const double to = from + semis;
        const int lo = 45, hi = 94; // A2 .. A#6
        int whites = 0;
        for (int m = lo; m <= hi; ++m)
            if (!isBlack(m))
                ++whites;
        const QRectF kb = keyboardRect();
        const double ww = kb.width() / whites;
        auto keyRect = [&](int m) {
            int idx = 0;
            for (int k = lo; k < m; ++k)
                if (!isBlack(k))
                    ++idx;
            if (!isBlack(m))
                return QRectF(kb.left() + idx * ww, kb.top(), ww, kb.height());
            return QRectF(kb.left() + idx * ww - ww * 0.3, kb.top(), ww * 0.6, kb.height() * 0.62);
        };
        const int toKey = int(std::lround(to));
        for (int pass = 0; pass < 2; ++pass)
            for (int m = lo; m <= hi; ++m) {
                if (isBlack(m) != (pass == 1))
                    continue;
                QColor c = isBlack(m) ? QColor(0x22, 0x24, 0x2c) : QColor(0xe8, 0xe8, 0xec);
                if (m == from)
                    c = QColor(0x9a, 0x9f, 0xae);
                if (m == toKey)
                    c = kGreen;
                p.setPen(QPen(QColor(0x10, 0x10, 0x14), 1));
                p.setBrush(c);
                p.drawRoundedRect(keyRect(m), 2, 2);
            }
        // Arrow from A4 to the target.
        const QRectF a = keyRect(from), b = keyRect(std::clamp(toKey, lo, hi));
        const QPointF p0(a.center().x(), kb.top() - 6), p1(b.center().x(), kb.top() - 6);
        QPainterPath arc;
        arc.moveTo(p0);
        arc.cubicTo(QPointF(p0.x(), kb.top() - 40), QPointF(p1.x(), kb.top() - 40), p1);
        p.setPen(QPen(kAmber, 2));
        p.setBrush(Qt::NoBrush);
        p.drawPath(arc);
        p.setBrush(kAmber);
        p.drawEllipse(p1, 4, 4);
        smallFont(p, 9, true);
        p.setPen(QColor(0xe0, 0xe0, 0xe6));
        const double hz = 440.0 * std::pow(2.0, semis / 12.0);
        p.drawText(QRectF(box.left(), kb.bottom() + 10, box.width(), 18), Qt::AlignCenter,
                   tr("A4 → %1   (%2%3 semitones)   440 Hz → %4 Hz   length unchanged")
                       .arg(Analysis::noteName(hz))
                       .arg(semis >= 0 ? QStringLiteral("+") : QString())
                       .arg(semis, 0, 'f', 1)
                       .arg(hz, 0, 'f', 1));
    }

    void mousePressEvent(QMouseEvent *e) override { mouseMoveEvent(e); }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (!(e->buttons() & Qt::LeftButton))
            return;
        // Click or drag on the keyboard to choose the target note.
        const QRectF kb = keyboardRect();
        const int lo = 45, hi = 94;
        int whites = 0;
        for (int m = lo; m <= hi; ++m)
            if (!isBlack(m))
                ++whites;
        const int idx = std::clamp(int((e->position().x() - kb.left()) / (kb.width() / whites)), 0, whites - 1);
        int m = lo, count = -1;
        for (int k = lo; k <= hi; ++k)
            if (!isBlack(k) && ++count == idx) {
                m = k;
                break;
            }
        edit(QStringLiteral("semitones"), m - 69);
    }

private:
    QRectF keyboardRect() const
    {
        const QRectF box = QRectF(rect()).adjusted(6, 6, -6, -6);
        const double h = std::min(170.0, box.height() - 120);
        return QRectF(box.left() + 16, box.center().y() - h / 2 + 10, box.width() - 32, h);
    }
    static bool isBlack(int midi)
    {
        const int n = ((midi % 12) + 12) % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }
};

} // namespace

EffectVisual *EffectVisual::create(const Effects::Effect &fx, QWidget *parent)
{
    const QString id = fx.id;
    if (id == QLatin1String("compressor") || id == QLatin1String("limiter") || id == QLatin1String("gate"))
        return new DynamicsVisual(fx, parent);
    if (isLinear(id) || id == QLatin1String("denoise") || id == QLatin1String("deesser"))
        return new SpectrumVisual(fx, parent);
    if (id == QLatin1String("reverb") || id == QLatin1String("echo"))
        return new TailVisual(fx, parent);
    if (id == QLatin1String("chorus") || id == QLatin1String("flanger") || id == QLatin1String("phaser"))
        return new ModulationVisual(fx, parent);
    if (id == QLatin1String("pitch"))
        return new PitchVisual(fx, parent);
    static const QStringList level = {QStringLiteral("amplify"), QStringLiteral("normalize"), QStringLiteral("loudness"),
                                      QStringLiteral("fadein"),  QStringLiteral("fadeout"),   QStringLiteral("declick"),
                                      QStringLiteral("declip"),  QStringLiteral("stretch"),   QStringLiteral("speed"),
                                      QStringLiteral("width")};
    if (level.contains(id))
        return new LevelVisual(fx, parent);
    return nullptr;
}
