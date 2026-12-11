#pragma once

#include "AudioBuffer.h"
#include "FFmpeg.h"

#include <QList>
#include <QObject>
#include <QString>

class QUndoStack;

struct Marker
{
    int64_t frame = 0;
    QString name;
};

// One open audio file: samples, where it came from, selection, markers and undo history.
class Document : public QObject
{
    Q_OBJECT
public:
    explicit Document(QObject *parent = nullptr);
    ~Document() override;

    const AudioBuffer &buffer() const { return m_buffer; }
    int sampleRate() const { return m_buffer.sampleRate(); }
    int channels() const { return m_buffer.channels(); }
    int64_t frames() const { return m_buffer.frames(); }
    quint64 revision() const { return m_revision; }

    // Initial content (not undoable).
    void setBuffer(const AudioBuffer &b);

    QString path() const { return m_path; }
    void setPath(const QString &path);
    QString displayName() const;
    FFmpeg::ProbeInfo sourceInfo() const { return m_sourceInfo; }
    void setSourceInfo(const FFmpeg::ProbeInfo &info) { m_sourceInfo = info; }
    FFmpeg::ExportOptions saveOptions() const { return m_saveOptions; }
    void setSaveOptions(const FFmpeg::ExportOptions &o) { m_saveOptions = o; }
    // Saving writes back to path() with saveOptions(); false for files we can't encode (e.g. .wma).
    bool canSaveInPlace() const;

    bool isModified() const;
    void setClean();
    QUndoStack *undoStack() const { return m_undo; }

    // ---------------------------------------------------------------- selection
    int64_t selectionStart() const { return m_selStart; }
    int64_t selectionEnd() const { return m_selEnd; }
    int64_t selectionLength() const { return m_selEnd - m_selStart; }
    bool hasSelection() const { return m_selEnd > m_selStart; }
    int64_t cursor() const { return m_cursor; }
    void setSelection(int64_t a, int64_t b); // order doesn't matter; cursor moves to the start
    void setCursor(int64_t frame);           // clears the selection
    void selectAll();
    // Selection, or the whole file when nothing is selected.
    void effectiveRange(int64_t &start, int64_t &count) const;

    // ---------------------------------------------------------------- markers
    const QList<Marker> &markers() const { return m_markers; }
    void addMarker(int64_t frame, const QString &name = {});
    void renameMarker(int index, const QString &name);
    void removeMarker(int index);
    void setMarkers(const QList<Marker> &m);

    // ---------------------------------------------------------------- edits (undoable)
    // Replaces [start, start + count) with `data`. The new data is selected afterwards unless
    // `selectAfter` is false, in which case the cursor goes to the end of the new data.
    void replaceRange(int64_t start, int64_t count, const AudioBuffer &data, const QString &text,
                      bool selectAfter = true);
    // Replaces the whole buffer (sample rate or channel conversion).
    void replaceAll(const AudioBuffer &data, const QString &text);
    void deleteRange(int64_t start, int64_t count, const QString &text);
    void insertAt(int64_t at, const AudioBuffer &data, const QString &text);

    QString formatTime(int64_t frame) const;

signals:
    void audioChanged();
    void selectionChanged();
    void markersChanged();
    void titleChanged();

private:
    friend class ReplaceCommand;
    void bump();

    AudioBuffer m_buffer;
    QString m_path;
    FFmpeg::ProbeInfo m_sourceInfo;
    FFmpeg::ExportOptions m_saveOptions;
    QUndoStack *m_undo;
    quint64 m_revision = 0;
    int64_t m_selStart = 0, m_selEnd = 0, m_cursor = 0;
    QList<Marker> m_markers;
    int m_untitled = 0;
};

QString formatTime(double seconds, bool withHours = false);
