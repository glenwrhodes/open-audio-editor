#pragma once

#include "core/Analysis.h"
#include "core/AudioBuffer.h"
#include "core/FFmpeg.h"

#include <QDialog>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;

// Save As / Export: file name, format and format options.
class ExportDialog : public QDialog
{
    Q_OBJECT
public:
    ExportDialog(const QString &title, const QString &path, const FFmpeg::ExportOptions &initial, int sourceRate,
                 QWidget *parent = nullptr);
    QString path() const;
    FFmpeg::ExportOptions options() const;

private:
    void formatChanged();
    void browse();

    QLineEdit *m_path;
    QComboBox *m_format, *m_depth, *m_bitrate, *m_rate, *m_vbrQuality;
    QCheckBox *m_vbr;
    QLabel *m_depthLabel, *m_bitrateLabel, *m_vbrLabel;
};

// Asks for a sample rate and channel count (New File, Convert Sample Type).
bool askAudioFormat(QWidget *parent, const QString &title, int &rate, int &channels);

class StatsDialog : public QDialog
{
    Q_OBJECT
public:
    StatsDialog(const Analysis::Stats &stats, const QString &scope, QWidget *parent = nullptr);
};

class SpectrumPlot : public QWidget
{
    Q_OBJECT
public:
    explicit SpectrumPlot(QWidget *parent = nullptr);
    void setData(std::vector<double> db, int sampleRate);
    QSize sizeHint() const override { return {720, 360}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    QRectF plotRect() const;
    std::vector<double> m_db;
    int m_rate = 48000;
    int m_hoverX = -1;
};

class SpectrumDialog : public QDialog
{
    Q_OBJECT
public:
    SpectrumDialog(const AudioBuffer &audio, const QString &scope, QWidget *parent = nullptr);

private:
    void recompute();
    AudioBuffer m_audio;
    QComboBox *m_size;
    SpectrumPlot *m_plot;
};
