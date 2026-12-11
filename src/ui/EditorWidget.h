#pragma once

#include <QWidget>

class Document;
class QScrollBar;
class WaveformView;

// Whole-file strip above the editor: shows the waveform of the entire file and the visible window.
class OverviewBar : public QWidget
{
    Q_OBJECT
public:
    OverviewBar(WaveformView *view, QWidget *parent = nullptr);
    QSize sizeHint() const override { return {400, 38}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;

private:
    void centreOn(int x);
    WaveformView *m_view;
};

// One open file in the editor area: overview, waveform view and scrollbar.
class EditorWidget : public QWidget
{
    Q_OBJECT
public:
    explicit EditorWidget(Document *doc, QWidget *parent = nullptr);
    Document *document() const { return m_doc; }
    WaveformView *view() const { return m_view; }

private:
    void syncScrollBar();

    Document *m_doc;
    WaveformView *m_view;
    OverviewBar *m_overview;
    QScrollBar *m_scroll;
    bool m_syncing = false;
};
