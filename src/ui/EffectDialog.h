#pragma once

#include "core/AudioBuffer.h"
#include "core/Effects.h"

#include <QDialog>
#include <QHash>
#include <functional>

class EffectVisual;
class QPushButton;

// Parameter dialog built from an effect's parameter list, with Preview, remembered settings and, for
// most effects, a live visual whose handles edit the same settings.
class EffectDialog : public QDialog
{
    Q_OBJECT
public:
    using PreviewFn = std::function<void(const Effects::Values &)>;
    EffectDialog(const Effects::Effect &effect, const QString &scopeText, PreviewFn preview, std::function<void()> stop,
                 QWidget *parent = nullptr);

    Effects::Values values() const;
    void setPreviewPlaying(bool playing);
    // The audio the preview plays, for the visual.
    void setPreviewSource(const AudioBuffer &audio);
    // Preview playhead within that audio, -1 when stopped.
    void setPreviewPosition(int64_t frame);

    static Effects::Values remembered(const Effects::Effect &effect);

signals:
    void valuesChanged(const Effects::Values &values);

protected:
    void done(int r) override;

private:
    void setValues(const Effects::Values &v);
    void controlsChanged();

    const Effects::Effect &m_effect;
    QHash<QString, std::function<double()>> m_getters;
    QHash<QString, std::function<void(double)>> m_setters;
    PreviewFn m_preview;
    std::function<void()> m_stop;
    QPushButton *m_previewButton;
    bool m_playing = false;
    bool m_settingValues = false;
    EffectVisual *m_visual = nullptr;
};
