#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

// Shared look with Open Media Encoder: dark Fusion palette, blue accent, runtime vector icons.
namespace Theme {
void apply(QApplication &app);
QColor accent();
QColor panel();
inline QColor waveform() { return QColor(0x3e, 0xd6, 0x8e); }
inline QColor waveformSelected() { return QColor(0x9a, 0xf5, 0xc8); }
inline QColor playhead() { return QColor(0xff, 0xd0, 0x40); }
inline QColor marker() { return QColor(0xff, 0x8a, 0x3d); }
// Vector icons drawn at runtime: play, pause, stop, record, loop, start, end, zoomin, zoomout,
// zoomfit, zoomsel, undo, redo, cut, copy, paste, marker, waveform, spectral, new, folder, save,
// export, fx, trash, info, settings, audio.
QIcon icon(const QString &name, const QColor &color = QColor());
} // namespace Theme
