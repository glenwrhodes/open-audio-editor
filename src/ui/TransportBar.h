#pragma once

#include <QWidget>

class QLabel;
class QLineEdit;
class QToolButton;
class QAction;

// Horizontal peak meters (-60..0 dBFS) with peak hold.
class LevelMeter : public QWidget
{
    Q_OBJECT
public:
    explicit LevelMeter(QWidget *parent = nullptr);
    void setLevels(float left, float right);
    QSize sizeHint() const override { return {600, 34}; }

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;

private:
    float m_level[2] = {0, 0};
    float m_hold[2] = {-100, -100};
    qint64 m_holdTime[2] = {0, 0};
    bool m_clip[2] = {false, false};
};

// Transport buttons, the big time readout and editable selection fields.
class TransportBar : public QWidget
{
    Q_OBJECT
public:
    TransportBar(QAction *start, QAction *play, QAction *stop, QAction *record, QAction *loop, QAction *end,
                 QWidget *parent = nullptr);

    void setTime(const QString &text);
    void setSelection(const QString &start, const QString &end, const QString &duration, bool enabled);
    void setRecording(bool on);

signals:
    // User typed a new value: "start", "end" or "duration".
    void selectionEdited(const QString &field, const QString &text);

private:
    QLabel *m_time;
    QLineEdit *m_start, *m_end, *m_dur;
};
