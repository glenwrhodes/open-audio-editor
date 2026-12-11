#include "EffectDialog.h"

#include "Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QVBoxLayout>
#include <cmath>

namespace {
QString settingsKey(const Effects::Effect &e, const QString &param)
{
    return QStringLiteral("effects/%1/%2").arg(e.id, param);
}
} // namespace

Effects::Values EffectDialog::remembered(const Effects::Effect &effect)
{
    QSettings s;
    Effects::Values v = effect.defaults();
    for (const Effects::Param &p : effect.params) {
        const QVariant saved = s.value(settingsKey(effect, p.key));
        if (saved.isValid())
            v.insert(p.key, std::clamp(saved.toDouble(), p.min, p.kind == Effects::Param::Kind::Toggle ? 1.0 : p.max));
    }
    return v;
}

EffectDialog::EffectDialog(const Effects::Effect &effect, const QString &scopeText, PreviewFn preview,
                           std::function<void()> stop, QWidget *parent)
    : QDialog(parent), m_effect(effect), m_preview(std::move(preview)), m_stop(std::move(stop))
{
    setWindowTitle(effect.name);
    auto *lay = new QVBoxLayout(this);
    auto *title = new QLabel(effect.name, this);
    title->setObjectName(QStringLiteral("sectionTitle"));
    lay->addWidget(title);
    auto *desc = new QLabel(effect.description, this);
    desc->setObjectName(QStringLiteral("muted"));
    desc->setWordWrap(true);
    lay->addWidget(desc);
    lay->addSpacing(6);

    const bool graphic = effect.id == QLatin1String("graphiceq");
    auto *form = new QFormLayout;
    auto *grid = new QGridLayout;
    if (graphic)
        lay->addLayout(grid);
    else
        lay->addLayout(form);

    int col = 0;
    for (const Effects::Param &p : effect.params) {
        const QString key = p.key;
        if (p.kind == Effects::Param::Kind::Choice) {
            auto *box = new QComboBox(this);
            box->addItems(p.choices);
            form->addRow(p.label, box);
            m_getters.insert(key, [box] { return double(box->currentIndex()); });
            m_setters.insert(key, [box](double v) { box->setCurrentIndex(int(v)); });
            continue;
        }
        if (p.kind == Effects::Param::Kind::Toggle) {
            auto *box = new QCheckBox(p.label, this);
            form->addRow(QString(), box);
            m_getters.insert(key, [box] { return box->isChecked() ? 1.0 : 0.0; });
            m_setters.insert(key, [box](double v) { box->setChecked(v > 0.5); });
            continue;
        }
        auto *spin = new QDoubleSpinBox(this);
        spin->setRange(p.min, p.max);
        spin->setDecimals(p.decimals);
        spin->setSingleStep(p.step);
        spin->setSuffix(p.suffix);
        spin->setKeyboardTracking(false);
        const double scale = std::pow(10.0, p.decimals);
        auto *slider = new QSlider(graphic ? Qt::Vertical : Qt::Horizontal, this);
        slider->setRange(int(std::lround(p.min * scale)), int(std::lround(p.max * scale)));
        connect(slider, &QSlider::valueChanged, spin, [spin, scale](int v) {
            if (std::lround(spin->value() * scale) != v)
                spin->setValue(v / scale);
        });
        connect(spin, &QDoubleSpinBox::valueChanged, slider,
                [slider, scale](double v) { slider->setValue(int(std::lround(v * scale))); });
        if (graphic) {
            slider->setMinimumHeight(160);
            spin->setButtonSymbols(QAbstractSpinBox::NoButtons);
            spin->setFixedWidth(58);
            spin->setSuffix(QString());
            auto *lbl = new QLabel(p.label, this);
            lbl->setAlignment(Qt::AlignCenter);
            grid->addWidget(slider, 0, col, Qt::AlignHCenter);
            grid->addWidget(spin, 1, col, Qt::AlignHCenter);
            grid->addWidget(lbl, 2, col, Qt::AlignHCenter);
            ++col;
        } else {
            auto *row = new QHBoxLayout;
            slider->setMinimumWidth(220);
            spin->setMinimumWidth(110);
            row->addWidget(slider, 1);
            row->addWidget(spin);
            form->addRow(p.label, row);
        }
        m_getters.insert(key, [spin] { return spin->value(); });
        m_setters.insert(key, [spin](double v) { spin->setValue(v); });
    }
    if (effect.params.isEmpty()) {
        auto *none = new QLabel(tr("This effect has no settings."), this);
        none->setObjectName(QStringLiteral("muted"));
        lay->addWidget(none);
    }

    lay->addSpacing(8);
    auto *scope = new QLabel(scopeText, this);
    scope->setObjectName(QStringLiteral("muted"));
    lay->addWidget(scope);

    auto *buttons = new QDialogButtonBox(this);
    m_previewButton = buttons->addButton(tr("Preview"), QDialogButtonBox::ActionRole);
    m_previewButton->setIcon(Theme::icon(QStringLiteral("play")));
    m_previewButton->setToolTip(tr("Play the first few seconds with these settings"));
    auto *reset = buttons->addButton(tr("Reset"), QDialogButtonBox::ResetRole);
    auto *apply = buttons->addButton(tr("Apply"), QDialogButtonBox::AcceptRole);
    apply->setObjectName(QStringLiteral("primary"));
    apply->setDefault(true);
    buttons->addButton(QDialogButtonBox::Cancel);
    lay->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(reset, &QPushButton::clicked, this, [this] { setValues(m_effect.defaults()); });
    connect(m_previewButton, &QPushButton::clicked, this, [this] {
        if (m_playing) {
            if (m_stop)
                m_stop();
        } else if (m_preview) {
            m_preview(values());
        }
    });
    if (!m_preview)
        m_previewButton->hide();
    setValues(remembered(effect));
}

Effects::Values EffectDialog::values() const
{
    Effects::Values v;
    for (auto it = m_getters.begin(); it != m_getters.end(); ++it)
        v.insert(it.key(), it.value()());
    return v;
}

void EffectDialog::setValues(const Effects::Values &v)
{
    for (auto it = v.begin(); it != v.end(); ++it)
        if (m_setters.contains(it.key()))
            m_setters.value(it.key())(it.value());
}

void EffectDialog::setPreviewPlaying(bool playing)
{
    m_playing = playing;
    m_previewButton->setText(playing ? tr("Stop") : tr("Preview"));
    m_previewButton->setIcon(Theme::icon(playing ? QStringLiteral("stop") : QStringLiteral("play")));
}

void EffectDialog::done(int r)
{
    if (m_playing && m_stop)
        m_stop();
    if (r == QDialog::Accepted) {
        QSettings s;
        const Effects::Values v = values();
        for (auto it = v.begin(); it != v.end(); ++it)
            s.setValue(settingsKey(m_effect, it.key()), it.value());
    }
    QDialog::done(r);
}
