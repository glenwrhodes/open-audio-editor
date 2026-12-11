#pragma once

#include "core/AudioBuffer.h"
#include "core/Effects.h"

#include <QWidget>
#include <any>
#include <functional>

class QTimer;

// Live picture of what an effect does, shown in its dialog. It redraws as the settings change
// (heavy work runs on a worker thread, debounced) and follows the preview playhead. Some visuals have
// handles that edit the settings directly, e.g. dragging a compressor's threshold.
class EffectVisual : public QWidget
{
    Q_OBJECT
public:
    // The visual for an effect, or nullptr if it doesn't have one.
    static EffectVisual *create(const Effects::Effect &fx, QWidget *parent);

    void setSource(const AudioBuffer &src); // the audio the preview plays (selection, up to ~8 s)
    void setValues(const Effects::Values &v);
    void setPlayhead(int64_t frame); // position in the preview, -1 when stopped
    QSize sizeHint() const override { return {640, 430}; }
    QSize minimumSizeHint() const override { return {480, 340}; }

signals:
    void valuesEdited(const Effects::Values &values); // the user dragged a handle

protected:
    using ComputeFn = std::function<std::any(const AudioBuffer &src, const Effects::Values &v)>;
    EffectVisual(const Effects::Effect &fx, ComputeFn compute, QWidget *parent);

    // Receives what ComputeFn produced (GUI thread).
    virtual void accept(std::any data) = 0;
    virtual void playheadMoved() { update(); }

    double val(const QString &key) const { return m_values.value(key); }
    // Sets one value from a handle drag: clamps it to the parameter's range and tells the dialog.
    void edit(const QString &key, double value);
    void requestCompute();
    bool computing() const { return m_computing; }

    const Effects::Effect &m_fx;
    AudioBuffer m_src;
    Effects::Values m_values;
    int64_t m_playhead = -1;

private:
    void runCompute();
    ComputeFn m_compute;
    QTimer *m_debounce;
    quint64 m_generation = 0;
    bool m_computing = false;
    bool m_pending = false;
};
