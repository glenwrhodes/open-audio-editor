#pragma once

#include "core/Effects.h"

#include <QDialog>
#include <QHash>
#include <functional>

class QPushButton;

// Parameter dialog built from an effect's parameter list, with Preview and remembered settings.
class EffectDialog : public QDialog
{
    Q_OBJECT
public:
    using PreviewFn = std::function<void(const Effects::Values &)>;
    EffectDialog(const Effects::Effect &effect, const QString &scopeText, PreviewFn preview, std::function<void()> stop,
                 QWidget *parent = nullptr);

    Effects::Values values() const;
    void setPreviewPlaying(bool playing);

    static Effects::Values remembered(const Effects::Effect &effect);

protected:
    void done(int r) override;

private:
    void setValues(const Effects::Values &v);

    const Effects::Effect &m_effect;
    QHash<QString, std::function<double()>> m_getters;
    QHash<QString, std::function<void(double)>> m_setters;
    PreviewFn m_preview;
    std::function<void()> m_stop;
    QPushButton *m_previewButton;
    bool m_playing = false;
};
