#include "Dialogs.h"

#include "Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>
#include <cmath>

// ---------------------------------------------------------------- export

ExportDialog::ExportDialog(const QString &title, const QString &path, const FFmpeg::ExportOptions &o, int sourceRate,
                           QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(title);
    setMinimumWidth(520);
    auto *lay = new QVBoxLayout(this);
    auto *form = new QFormLayout;
    lay->addLayout(form);

    auto *pathRow = new QHBoxLayout;
    m_path = new QLineEdit(path, this);
    auto *browse = new QPushButton(tr("Browse…"), this);
    pathRow->addWidget(m_path, 1);
    pathRow->addWidget(browse);
    form->addRow(tr("File"), pathRow);

    m_format = new QComboBox(this);
    for (const FFmpeg::FormatInfo &f : FFmpeg::exportFormats())
        m_format->addItem(f.name + (f.lossless ? tr("  (lossless)") : QString()), f.id);
    form->addRow(tr("Format"), m_format);

    m_depth = new QComboBox(this);
    m_depth->addItem(tr("16-bit"), 16);
    m_depth->addItem(tr("24-bit"), 24);
    m_depth->addItem(tr("32-bit float"), 32);
    m_depthLabel = new QLabel(tr("Bit depth"), this);
    form->addRow(m_depthLabel, m_depth);

    m_bitrate = new QComboBox(this);
    for (int k : {64, 96, 128, 160, 192, 224, 256, 320})
        m_bitrate->addItem(QStringLiteral("%1 kbps").arg(k), k);
    m_bitrateLabel = new QLabel(tr("Bit rate"), this);
    form->addRow(m_bitrateLabel, m_bitrate);

    auto *vbrRow = new QHBoxLayout;
    m_vbr = new QCheckBox(tr("Variable bit rate"), this);
    m_vbrQuality = new QComboBox(this);
    for (int q = 0; q <= 9; ++q)
        m_vbrQuality->addItem(q == 0 ? tr("V0 (best, ~245 kbps)") : q == 2 ? tr("V2 (~190 kbps)") : QStringLiteral("V%1").arg(q), q);
    vbrRow->addWidget(m_vbr);
    vbrRow->addWidget(m_vbrQuality, 1);
    m_vbrLabel = new QLabel(tr("MP3 mode"), this);
    form->addRow(m_vbrLabel, vbrRow);

    m_rate = new QComboBox(this);
    m_rate->addItem(tr("Keep (%1 Hz)").arg(sourceRate), 0);
    for (int r : {8000, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 192000})
        if (r != sourceRate)
            m_rate->addItem(QStringLiteral("%1 Hz").arg(r), r);
    form->addRow(tr("Sample rate"), m_rate);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Save)->setObjectName(QStringLiteral("primary"));
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        if (!m_path->text().trimmed().isEmpty())
            accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(browse, &QPushButton::clicked, this, &ExportDialog::browse);
    connect(m_format, &QComboBox::currentIndexChanged, this, &ExportDialog::formatChanged);
    connect(m_vbr, &QCheckBox::toggled, this, [this](bool on) {
        m_vbrQuality->setEnabled(on);
        m_bitrate->setEnabled(!on);
    });

    m_format->setCurrentIndex(std::max(0, m_format->findData(o.format)));
    m_depth->setCurrentIndex(std::max(0, m_depth->findData(o.bitDepth)));
    m_bitrate->setCurrentIndex(std::max(0, m_bitrate->findData(o.bitrateKbps)));
    m_vbr->setChecked(o.vbr);
    m_vbrQuality->setCurrentIndex(std::clamp(o.vbrQuality, 0, 9));
    m_vbrQuality->setEnabled(o.vbr);
    m_rate->setCurrentIndex(std::max(0, m_rate->findData(o.sampleRate)));
    formatChanged();
}

void ExportDialog::formatChanged()
{
    const QString id = m_format->currentData().toString();
    const bool lossless = id == QLatin1String("wav") || id == QLatin1String("flac") || id == QLatin1String("aiff");
    m_depth->setVisible(lossless);
    m_depthLabel->setVisible(lossless);
    if (id == QLatin1String("flac") && m_depth->currentData().toInt() == 32)
        m_depth->setCurrentIndex(1);
    m_bitrate->setVisible(!lossless);
    m_bitrateLabel->setVisible(!lossless);
    const bool mp3 = id == QLatin1String("mp3");
    m_vbr->setVisible(mp3);
    m_vbrQuality->setVisible(mp3);
    m_vbrLabel->setVisible(mp3);
    m_bitrate->setEnabled(!(mp3 && m_vbr->isChecked()));
    // Keep the file extension in step with the format.
    QString p = m_path->text().trimmed();
    if (!p.isEmpty()) {
        for (const FFmpeg::FormatInfo &f : FFmpeg::exportFormats())
            if (f.id == id) {
                const QFileInfo fi(p);
                p = fi.path() == QLatin1String(".") && !p.contains(QLatin1Char('/')) && !p.contains(QLatin1Char('\\'))
                        ? fi.completeBaseName() + QLatin1Char('.') + f.extension
                        : QDir(fi.path()).filePath(fi.completeBaseName() + QLatin1Char('.') + f.extension);
                m_path->setText(QDir::toNativeSeparators(p));
            }
    }
}

void ExportDialog::browse()
{
    const QString id = m_format->currentData().toString();
    QString filter;
    for (const FFmpeg::FormatInfo &f : FFmpeg::exportFormats())
        if (f.id == id)
            filter = QStringLiteral("%1 (*.%2)").arg(f.name, f.extension);
    const QString p = QFileDialog::getSaveFileName(this, windowTitle(), m_path->text(), filter);
    if (p.isEmpty())
        return;
    m_path->setText(QDir::toNativeSeparators(p));
    const QString fmt = FFmpeg::formatForPath(p);
    if (!fmt.isEmpty())
        m_format->setCurrentIndex(std::max(0, m_format->findData(fmt)));
}

QString ExportDialog::path() const
{
    return QDir::fromNativeSeparators(m_path->text().trimmed());
}

FFmpeg::ExportOptions ExportDialog::options() const
{
    FFmpeg::ExportOptions o;
    o.format = m_format->currentData().toString();
    o.bitDepth = m_depth->currentData().toInt();
    o.bitrateKbps = m_bitrate->currentData().toInt();
    o.vbr = m_vbr->isChecked();
    o.vbrQuality = m_vbrQuality->currentData().toInt();
    o.sampleRate = m_rate->currentData().toInt();
    return o;
}

// ---------------------------------------------------------------- new file / convert

bool askAudioFormat(QWidget *parent, const QString &title, int &rate, int &channels)
{
    QDialog d(parent);
    d.setWindowTitle(title);
    auto *lay = new QVBoxLayout(&d);
    auto *form = new QFormLayout;
    lay->addLayout(form);
    auto *rateBox = new QComboBox(&d);
    for (int r : {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000})
        rateBox->addItem(QStringLiteral("%1 Hz").arg(r), r);
    rateBox->setCurrentIndex(std::max(0, rateBox->findData(rate)));
    form->addRow(QObject::tr("Sample rate"), rateBox);
    auto *chBox = new QComboBox(&d);
    chBox->addItem(QObject::tr("Mono"), 1);
    chBox->addItem(QObject::tr("Stereo"), 2);
    if (channels > 2)
        chBox->addItem(QObject::tr("%1 channels (keep)").arg(channels), channels);
    chBox->setCurrentIndex(std::max(0, chBox->findData(channels)));
    form->addRow(QObject::tr("Channels"), chBox);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &d);
    lay->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    if (d.exec() != QDialog::Accepted)
        return false;
    rate = rateBox->currentData().toInt();
    channels = chBox->currentData().toInt();
    return true;
}

// ---------------------------------------------------------------- statistics

namespace {
QString db(double v, const QString &unit = QStringLiteral(" dB"))
{
    return v <= -199 ? QStringLiteral("-∞") : QString::number(v, 'f', 2) + unit;
}
} // namespace

StatsDialog::StatsDialog(const Analysis::Stats &s, const QString &scope, QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Amplitude Statistics"));
    setMinimumWidth(520);
    auto *lay = new QVBoxLayout(this);
    auto *head = new QLabel(scope, this);
    head->setObjectName(QStringLiteral("muted"));
    lay->addWidget(head);

    const int ch = int(s.channels.size());
    auto *table = new QTableWidget(11, ch, this);
    QStringList cols;
    static const char *names[] = {"Left", "Right", "Centre", "LFE", "Left surround", "Right surround"};
    for (int c = 0; c < ch; ++c)
        cols << (ch == 1 ? tr("Mono") : c < 6 ? tr(names[c]) : tr("Channel %1").arg(c + 1));
    table->setHorizontalHeaderLabels(cols);
    table->setVerticalHeaderLabels({tr("Peak amplitude"), tr("RMS amplitude"), tr("Maximum sample"),
                                    tr("Minimum sample"), tr("DC offset"), tr("Clipped samples"),
                                    tr("Integrated loudness"), tr("Loudness range"), tr("Max momentary"),
                                    tr("Max short-term"), tr("Duration")});
    for (int c = 0; c < ch; ++c) {
        const Analysis::ChannelStats &cs = s.channels[size_t(c)];
        const QStringList vals = {db(cs.peakDb, QStringLiteral(" dBFS")), db(cs.rmsDb, QStringLiteral(" dBFS")),
                                  QString::number(cs.maxSample, 'f', 5), QString::number(cs.minSample, 'f', 5),
                                  QString::number(cs.dcOffsetPercent, 'f', 4) + QStringLiteral(" %"),
                                  QString::number(cs.clipped)};
        for (int r = 0; r < vals.size(); ++r)
            table->setItem(r, c, new QTableWidgetItem(vals[r]));
    }
    const QStringList whole = {db(s.integratedLufs, QStringLiteral(" LUFS")),
                               QString::number(s.loudnessRange, 'f', 1) + QStringLiteral(" LU"),
                               db(s.maxMomentaryLufs, QStringLiteral(" LUFS")),
                               db(s.maxShortTermLufs, QStringLiteral(" LUFS")),
                               QString::number(s.seconds, 'f', 3) + QStringLiteral(" s")};
    for (int r = 0; r < whole.size(); ++r) {
        table->setItem(6 + r, 0, new QTableWidgetItem(whole[r]));
        if (ch > 1)
            table->setSpan(6 + r, 0, 1, ch);
    }
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setMinimumHeight(360);
    lay->addWidget(table);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    auto *copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(copy, &QPushButton::clicked, this, [table] {
        QString out;
        for (int r = 0; r < table->rowCount(); ++r) {
            out += table->verticalHeaderItem(r)->text();
            for (int c = 0; c < table->columnCount(); ++c)
                if (auto *it = table->item(r, c))
                    out += QLatin1Char('\t') + it->text();
            out += QLatin1Char('\n');
        }
        QApplication::clipboard()->setText(out);
    });
}

// ---------------------------------------------------------------- spectrum

SpectrumPlot::SpectrumPlot(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setMinimumSize(600, 300);
}

void SpectrumPlot::setData(std::vector<double> db, int sampleRate)
{
    m_db = std::move(db);
    m_rate = sampleRate;
    update();
}

QRectF SpectrumPlot::plotRect() const
{
    return QRectF(48, 12, width() - 60, height() - 40);
}

void SpectrumPlot::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), QColor(0x14, 0x14, 0x14));
    const QRectF r = plotRect();
    const double nyq = m_rate / 2.0, fMin = 20.0;
    auto xFor = [&](double f) { return r.left() + std::log(f / fMin) / std::log(nyq / fMin) * r.width(); };
    auto yFor = [&](double d) { return r.top() + (0.0 - std::clamp(d, -120.0, 0.0)) / 120.0 * r.height(); };
    QFont small = font();
    small.setPointSizeF(7.5);
    p.setFont(small);
    for (double d = 0; d >= -120; d -= 12) {
        p.setPen(QColor(0x2a, 0x2a, 0x2a));
        p.drawLine(QPointF(r.left(), yFor(d)), QPointF(r.right(), yFor(d)));
        p.setPen(QColor(0x88, 0x88, 0x88));
        p.drawText(QRectF(0, yFor(d) - 7, 44, 14), Qt::AlignRight | Qt::AlignVCenter, QString::number(int(d)));
    }
    for (double f : {20.0, 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 20000.0}) {
        if (f > nyq)
            break;
        p.setPen(QColor(0x2a, 0x2a, 0x2a));
        p.drawLine(QPointF(xFor(f), r.top()), QPointF(xFor(f), r.bottom()));
        p.setPen(QColor(0x88, 0x88, 0x88));
        p.drawText(QRectF(xFor(f) - 25, r.bottom() + 4, 50, 14), Qt::AlignCenter,
                   f >= 1000 ? QStringLiteral("%1k").arg(f / 1000) : QString::number(int(f)));
    }
    if (m_db.size() < 2)
        return;
    const int half = int(m_db.size());
    QPainterPath path;
    bool started = false;
    // One point per pixel column: the loudest bin that maps there.
    for (int px = 0; px < int(r.width()); ++px) {
        const double f0 = fMin * std::pow(nyq / fMin, double(px) / r.width());
        const double f1 = fMin * std::pow(nyq / fMin, double(px + 1) / r.width());
        int b0 = int(f0 / nyq * (half - 1)), b1 = std::max(b0 + 1, int(f1 / nyq * (half - 1)));
        double v = -200;
        for (int b = b0; b < std::min(b1, half); ++b)
            v = std::max(v, m_db[size_t(b)]);
        const QPointF pt(r.left() + px, yFor(v));
        if (!started) {
            path.moveTo(pt);
            started = true;
        } else {
            path.lineTo(pt);
        }
    }
    QPainterPath fill = path;
    fill.lineTo(r.right(), r.bottom());
    fill.lineTo(r.left(), r.bottom());
    fill.closeSubpath();
    QLinearGradient g(0, r.top(), 0, r.bottom());
    g.setColorAt(0, QColor(62, 214, 142, 120));
    g.setColorAt(1, QColor(62, 214, 142, 10));
    p.fillPath(fill, g);
    p.setPen(QPen(Theme::waveform(), 1.4));
    p.drawPath(path);

    if (m_hoverX >= r.left() && m_hoverX <= r.right()) {
        const double f = fMin * std::pow(nyq / fMin, (m_hoverX - r.left()) / r.width());
        const int b = std::clamp(int(f / nyq * (half - 1)), 0, half - 1);
        p.setPen(QPen(QColor(255, 255, 255, 120), 1, Qt::DashLine));
        p.drawLine(QPointF(m_hoverX, r.top()), QPointF(m_hoverX, r.bottom()));
        p.setPen(Qt::white);
        p.drawText(QRectF(r.left() + 8, r.top() + 4, 300, 16), Qt::AlignLeft,
                   QStringLiteral("%1 Hz  %2   %3 dB")
                       .arg(int(f))
                       .arg(Analysis::noteName(f))
                       .arg(m_db[size_t(b)], 0, 'f', 1));
    }
}

void SpectrumPlot::mouseMoveEvent(QMouseEvent *e)
{
    m_hoverX = e->pos().x();
    update();
}

void SpectrumPlot::leaveEvent(QEvent *)
{
    m_hoverX = -1;
    update();
}

SpectrumDialog::SpectrumDialog(const AudioBuffer &audio, const QString &scope, QWidget *parent)
    : QDialog(parent), m_audio(audio)
{
    setWindowTitle(tr("Frequency Analysis"));
    auto *lay = new QVBoxLayout(this);
    auto *top = new QHBoxLayout;
    auto *head = new QLabel(scope, this);
    head->setObjectName(QStringLiteral("muted"));
    top->addWidget(head, 1);
    top->addWidget(new QLabel(tr("FFT size"), this));
    m_size = new QComboBox(this);
    for (int n : {1024, 2048, 4096, 8192, 16384})
        m_size->addItem(QString::number(n), n);
    m_size->setCurrentIndex(2);
    top->addWidget(m_size);
    lay->addLayout(top);
    m_plot = new SpectrumPlot(this);
    lay->addWidget(m_plot, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_size, &QComboBox::currentIndexChanged, this, &SpectrumDialog::recompute);
    resize(820, 460);
    recompute();
}

void SpectrumDialog::recompute()
{
    QApplication::setOverrideCursor(Qt::WaitCursor);
    m_plot->setData(Analysis::averageSpectrum(m_audio, m_size->currentData().toInt()), m_audio.sampleRate());
    QApplication::restoreOverrideCursor();
}
