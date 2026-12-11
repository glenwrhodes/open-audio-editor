#pragma once

#include "core/PeakCache.h"

#include <QImage>
#include <QPointer>
#include <QWidget>

class Document;

// The main editor surface: time ruler, one lane per channel (waveform or spectrogram), selection,
// cursor, playhead and markers.
class WaveformView : public QWidget
{
    Q_OBJECT
public:
    enum class Mode { Waveform, Spectral };

    explicit WaveformView(Document *doc, QWidget *parent = nullptr);

    Document *document() const { return m_doc; }
    const PeakCache &peaks();

    Mode mode() const { return m_mode; }
    void setMode(Mode m);

    // View: first visible frame and frames per pixel.
    double leftFrame() const { return m_left; }
    double framesPerPixel() const { return m_fpp; }
    double visibleFrames() const { return m_fpp * laneWidth(); }
    int laneWidth() const;
    void setView(double left, double fpp);
    void scrollTo(double left);
    void zoomBy(double factor, double anchorFrame);
    void zoomToFit();
    void zoomToRange(int64_t start, int64_t end);

    void setPlayhead(int64_t frame); // -1 hides it
    int64_t playhead() const { return m_playhead; }
    // Keeps the playhead visible by paging, as Audition does.
    void followPlayhead();

signals:
    void viewChanged();
    void seekRequested(qint64 frame);
    void hoverInfo(const QString &text);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    double frameAt(double x) const;
    double xAt(double frame) const;
    QRect laneRect(int channel) const;
    QRect lanesRect() const;
    void clampView();
    void drawRuler(QPainter &p);
    void drawWaveformLane(QPainter &p, int c, const QRect &r);
    void drawSpectralLanes(QPainter &p);
    void autoScrollTick();

    QPointer<Document> m_doc;
    PeakCache m_peaks;
    quint64 m_peaksRevision = ~quint64(0);
    Mode m_mode = Mode::Waveform;
    double m_left = 0;
    double m_fpp = 256;
    bool m_fitPending = true;
    int64_t m_playhead = -1;

    bool m_dragging = false;
    bool m_rulerDrag = false;
    int64_t m_anchor = 0;
    QPoint m_pressPos;
    int m_lastMouseX = 0;
    class QTimer *m_autoScroll;

    QImage m_spec;
    QString m_specKey;
};
