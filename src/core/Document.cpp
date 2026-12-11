#include "Document.h"

#include <QFileInfo>
#include <QUndoCommand>
#include <QUndoStack>
#include <algorithm>
#include <cmath>

// "Replace range A with B". Stores only what changed, so undo memory is proportional to the edit.
class ReplaceCommand : public QUndoCommand
{
public:
    ReplaceCommand(Document *doc, int64_t start, int64_t count, const AudioBuffer &data, const QString &text,
                   bool selectAfter)
        : QUndoCommand(text), m_doc(doc), m_start(start), m_new(data), m_selectAfter(selectAfter)
    {
        m_old = doc->m_buffer.slice(start, count);
        m_oldRate = doc->m_buffer.sampleRate();
        m_newRate = data.sampleRate() > 0 ? data.sampleRate() : m_oldRate;
        m_oldMarkers = doc->m_markers;
        m_oldSel[0] = doc->m_selStart;
        m_oldSel[1] = doc->m_selEnd;
        m_oldSel[2] = doc->m_cursor;
        const bool whole = start == 0 && count == doc->m_buffer.frames();
        m_whole = whole;
        // Markers after the edit move with the audio; markers inside a removed stretch go to its start.
        const int64_t delta = data.frames() - count;
        const double scale = whole && count > 0 ? double(data.frames()) / double(count) : 1.0;
        m_newMarkers = m_oldMarkers;
        for (Marker &m : m_newMarkers) {
            if (whole)
                m.frame = int64_t(std::llround(m.frame * scale));
            else if (m.frame >= start + count)
                m.frame += delta;
            else if (m.frame > start + data.frames())
                m.frame = start + data.frames();
        }
    }

    void redo() override
    {
        AudioBuffer &b = m_doc->m_buffer;
        if (m_whole) {
            b = m_new;
        } else {
            b.replace(m_start, m_old.frames(), m_new);
        }
        b.setSampleRate(m_newRate);
        m_doc->m_markers = m_newMarkers;
        if (m_selectAfter && m_new.frames() > 0) {
            m_doc->m_selStart = m_start;
            m_doc->m_selEnd = m_start + m_new.frames();
        } else {
            m_doc->m_selStart = m_doc->m_selEnd = m_start + m_new.frames();
        }
        m_doc->m_cursor = m_doc->m_selStart;
        notify();
    }

    void undo() override
    {
        AudioBuffer &b = m_doc->m_buffer;
        if (m_whole) {
            b = m_old;
        } else {
            b.replace(m_start, m_new.frames(), m_old);
        }
        b.setSampleRate(m_oldRate);
        m_doc->m_markers = m_oldMarkers;
        m_doc->m_selStart = m_oldSel[0];
        m_doc->m_selEnd = m_oldSel[1];
        m_doc->m_cursor = m_oldSel[2];
        notify();
    }

private:
    void notify()
    {
        m_doc->bump();
        emit m_doc->audioChanged();
        emit m_doc->markersChanged();
        emit m_doc->selectionChanged();
    }

    Document *m_doc;
    int64_t m_start;
    AudioBuffer m_old, m_new;
    int m_oldRate = 0, m_newRate = 0;
    bool m_selectAfter;
    bool m_whole = false;
    QList<Marker> m_oldMarkers, m_newMarkers;
    int64_t m_oldSel[3] = {0, 0, 0};
};

Document::Document(QObject *parent) : QObject(parent), m_undo(new QUndoStack(this))
{
    static int counter = 0;
    m_untitled = ++counter;
    connect(m_undo, &QUndoStack::cleanChanged, this, &Document::titleChanged);
}

Document::~Document() = default;

void Document::setBuffer(const AudioBuffer &b)
{
    m_buffer = b;
    m_selStart = m_selEnd = m_cursor = 0;
    m_undo->clear();
    bump();
    emit audioChanged();
    emit selectionChanged();
}

void Document::setPath(const QString &path)
{
    m_path = path;
    emit titleChanged();
}

QString Document::displayName() const
{
    return m_path.isEmpty() ? tr("Untitled %1").arg(m_untitled) : QFileInfo(m_path).fileName();
}

bool Document::canSaveInPlace() const
{
    return !m_path.isEmpty() && !FFmpeg::formatForPath(m_path).isEmpty();
}

bool Document::isModified() const
{
    return !m_undo->isClean() || (m_path.isEmpty() && m_buffer.frames() > 0);
}

void Document::setClean()
{
    m_undo->setClean();
    emit titleChanged();
}

void Document::setSelection(int64_t a, int64_t b)
{
    const int64_t n = frames();
    a = std::clamp<int64_t>(a, 0, n);
    b = std::clamp<int64_t>(b, 0, n);
    if (a > b)
        std::swap(a, b);
    if (a == m_selStart && b == m_selEnd && m_cursor == a)
        return;
    m_selStart = a;
    m_selEnd = b;
    m_cursor = a;
    emit selectionChanged();
}

void Document::setCursor(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, frames());
    if (m_selStart == frame && m_selEnd == frame && m_cursor == frame)
        return;
    m_selStart = m_selEnd = m_cursor = frame;
    emit selectionChanged();
}

void Document::selectAll()
{
    setSelection(0, frames());
}

void Document::effectiveRange(int64_t &start, int64_t &count) const
{
    if (hasSelection()) {
        start = m_selStart;
        count = selectionLength();
    } else {
        start = 0;
        count = frames();
    }
}

void Document::addMarker(int64_t frame, const QString &name)
{
    Marker m;
    m.frame = std::clamp<int64_t>(frame, 0, frames());
    m.name = name.isEmpty() ? tr("Marker %1").arg(m_markers.size() + 1) : name;
    auto it = std::lower_bound(m_markers.begin(), m_markers.end(), m.frame,
                               [](const Marker &a, int64_t f) { return a.frame < f; });
    m_markers.insert(it, m);
    emit markersChanged();
}

void Document::renameMarker(int index, const QString &name)
{
    if (index < 0 || index >= m_markers.size())
        return;
    m_markers[index].name = name;
    emit markersChanged();
}

void Document::removeMarker(int index)
{
    if (index < 0 || index >= m_markers.size())
        return;
    m_markers.removeAt(index);
    emit markersChanged();
}

void Document::setMarkers(const QList<Marker> &m)
{
    m_markers = m;
    emit markersChanged();
}

void Document::replaceRange(int64_t start, int64_t count, const AudioBuffer &data, const QString &text,
                            bool selectAfter)
{
    AudioBuffer d = data;
    if (d.sampleRate() <= 0)
        d.setSampleRate(sampleRate());
    m_undo->push(new ReplaceCommand(this, start, count, d, text, selectAfter));
}

void Document::replaceAll(const AudioBuffer &data, const QString &text)
{
    m_undo->push(new ReplaceCommand(this, 0, frames(), data, text, false));
}

void Document::deleteRange(int64_t start, int64_t count, const QString &text)
{
    AudioBuffer empty(channels(), 0, sampleRate());
    m_undo->push(new ReplaceCommand(this, start, count, empty, text, false));
}

void Document::insertAt(int64_t at, const AudioBuffer &data, const QString &text)
{
    m_undo->push(new ReplaceCommand(this, at, 0, data, text, true));
}

QString Document::formatTime(int64_t frame) const
{
    return ::formatTime(sampleRate() > 0 ? double(frame) / sampleRate() : 0.0, frames() >= int64_t(3600) * sampleRate());
}

void Document::bump()
{
    ++m_revision;
}

QString formatTime(double seconds, bool withHours)
{
    if (seconds < 0)
        seconds = 0;
    const int64_t ms = int64_t(std::llround(seconds * 1000.0));
    const int64_t h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, r = ms % 1000;
    if (withHours || h > 0)
        return QStringLiteral("%1:%2:%3.%4")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'))
            .arg(r, 3, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2.%3").arg(m).arg(s, 2, 10, QLatin1Char('0')).arg(r, 3, 10, QLatin1Char('0'));
}
