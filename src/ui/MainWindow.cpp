#include "MainWindow.h"

#include "Dialogs.h"
#include "EditorWidget.h"
#include "EffectDialog.h"
#include "Theme.h"
#include "TransportBar.h"
#include "WaveformView.h"
#include "core/Analysis.h"
#include "core/AudioEngine.h"
#include "core/Document.h"
#include "core/Dsp.h"
#include "core/FFmpeg.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QPushButton>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressDialog>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTableWidget>
#include <QTimer>
#include <QToolBar>
#include <QUndoGroup>
#include <QUndoStack>
#include <QVBoxLayout>
#include <QtConcurrent>
#include <atomic>
#include <cmath>

namespace {

// "1:02:03.5", "2:03.250", "83.5" → seconds; returns false for anything else.
bool parseTime(const QString &text, double &seconds)
{
    const QStringList parts = text.trimmed().split(QLatin1Char(':'));
    if (parts.isEmpty() || parts.size() > 3)
        return false;
    double total = 0;
    for (const QString &p : parts) {
        bool ok = false;
        const double v = p.toDouble(&ok);
        if (!ok || v < 0)
            return false;
        total = total * 60 + v;
    }
    seconds = total;
    return true;
}

const char *kAudioFilter =
    "Audio and video files (*.wav *.wave *.flac *.mp3 *.m4a *.aac *.ogg *.oga *.opus *.aif *.aiff *.aifc *.wma *.ac3 "
    "*.mka *.caf *.mp4 *.mov *.mkv *.webm *.avi);;All files (*)";

} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("Open Audio Editor"));
    setAcceptDrops(true);
    setDockNestingEnabled(true);

    m_engine = new AudioEngine(this);
    m_undoGroup = new QUndoGroup(this);

    m_stack = new QStackedWidget(this);
    auto *empty = new QLabel(tr("Open a file (Ctrl+O), drop one here, or press Shift+Space to record."), this);
    empty->setAlignment(Qt::AlignCenter);
    empty->setObjectName(QStringLiteral("muted"));
    m_stack->addWidget(empty);

    buildActions();

    auto *central = new QWidget(this);
    auto *lay = new QVBoxLayout(central);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addWidget(m_stack, 1);
    m_transport = new TransportBar(m_actions.value(QStringLiteral("start")), m_playAct,
                                   m_actions.value(QStringLiteral("stop")), m_recordAct, m_loopAct,
                                   m_actions.value(QStringLiteral("end")), central);
    lay->addWidget(m_transport);
    m_meter = new LevelMeter(central);
    lay->addWidget(m_meter);
    setCentralWidget(central);

    buildMenus();
    buildDocks();

    m_statusFormat = new QLabel(this);
    m_statusSel = new QLabel(this);
    m_statusHover = new QLabel(this);
    statusBar()->addWidget(m_statusHover, 1);
    statusBar()->addPermanentWidget(m_statusSel);
    statusBar()->addPermanentWidget(m_statusFormat);

    connect(m_transport, &TransportBar::selectionEdited, this, &MainWindow::selectionFieldEdited);
    connect(m_engine, &AudioEngine::levels, m_meter, &LevelMeter::setLevels);
    m_liveTimer = new QTimer(this);
    m_liveTimer->setSingleShot(true);
    m_liveTimer->setInterval(140);
    connect(m_liveTimer, &QTimer::timeout, this, &MainWindow::rerenderPreview);
    connect(m_engine, &AudioEngine::positionChanged, this, [this](qint64 f) {
        if (m_previewing) {
            if (m_activeDialog)
                m_activeDialog->setPreviewPosition(f);
            return;
        }
        if (EditorWidget *ed = editorFor(m_playDoc)) {
            ed->view()->setPlayhead(f);
            ed->view()->followPlayhead();
        }
        if (m_playDoc)
            m_transport->setTime(m_playDoc->formatTime(f));
    });
    connect(m_engine, &AudioEngine::playbackStopped, this, [this] {
        if (m_restartingPreview)
            return;
        if (m_activeDialog)
            m_activeDialog->setPreviewPosition(-1);
        if (EditorWidget *ed = editorFor(m_playDoc))
            ed->view()->setPlayhead(-1);
        m_playDoc = nullptr;
        m_previewing = false;
        if (m_activeDialog)
            m_activeDialog->setPreviewPlaying(false);
        updateUi();
    });
    connect(m_engine, &AudioEngine::recordingProgress, this,
            [this](double s) { m_transport->setTime(formatTime(s)); });

    QSettings s;
    restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray());
    restoreState(s.value(QStringLiteral("window/state")).toByteArray());
    if (!s.contains(QStringLiteral("window/geometry")))
        resize(1400, 820);
    updateUi();

    if (!FFmpeg::available())
        QTimer::singleShot(300, this, [this] {
            QMessageBox::warning(this, tr("FFmpeg not found"),
                                 tr("Open Audio Editor uses FFmpeg to open and save audio, but it isn't next to the "
                                    "program or on PATH (%1).\n\nRun scripts/fetch-ffmpeg.ps1 and rebuild.")
                                     .arg(FFmpeg::ffmpegPath()));
        });
}

MainWindow::~MainWindow()
{
    m_engine->stop();
}

void MainWindow::prepareScreenshot(const QString &selection, bool spectral)
{
    if (spectral) {
        m_spectralAct->setChecked(false);
        m_spectralAct->trigger(); // checks it and switches every editor
    }
    Document *d = currentDoc();
    const QStringList ab = selection.split(QLatin1Char(':'));
    if (d && ab.size() == 2)
        d->setSelection(int64_t(ab[0].toDouble() * d->sampleRate()), int64_t(ab[1].toDouble() * d->sampleRate()));
}

QWidget *MainWindow::effectDialogForScreenshot(const QString &id, double playheadSeconds)
{
    Document *d = currentDoc();
    const Effects::Effect *fx = Effects::find(id);
    if (!d || !fx)
        return nullptr;
    auto *dlg = new EffectDialog(*fx, tr("Applies to the selection."), [](const Effects::Values &) {}, [] {}, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    m_previewSource = previewSliceFor(d);
    dlg->setPreviewSource(m_previewSource);
    dlg->show();
    if (playheadSeconds >= 0) {
        // Walk the playhead up to the requested spot so trails and analyzers have history.
        const int rate = d->sampleRate();
        for (int i = 0; i <= 24; ++i)
            QTimer::singleShot(1200 + i * 25, dlg, [dlg, rate, playheadSeconds, i] {
                dlg->setPreviewPosition(int64_t((playheadSeconds - (24 - i) * 0.02) * rate));
            });
    }
    return dlg;
}

// ---------------------------------------------------------------- setup

QAction *MainWindow::act(const QString &text, const QString &icon, const QKeySequence &key, std::function<void()> fn)
{
    auto *a = new QAction(text, this);
    if (!icon.isEmpty())
        a->setIcon(Theme::icon(icon));
    if (!key.isEmpty()) {
        a->setShortcut(key);
        a->setShortcutContext(Qt::WindowShortcut);
    }
    connect(a, &QAction::triggered, this, [fn] { fn(); });
    addAction(a);
    return a;
}

void MainWindow::buildActions()
{
    auto add = [this](const QString &id, QAction *a) { m_actions.insert(id, a); };
    add(QStringLiteral("new"), act(tr("&New File…"), QStringLiteral("new"), QKeySequence::New, [this] { newFile(); }));
    add(QStringLiteral("open"), act(tr("&Open…"), QStringLiteral("folder"), QKeySequence::Open, [this] { openFiles(); }));
    add(QStringLiteral("save"), act(tr("&Save"), QStringLiteral("save"), QKeySequence::Save, [this] { save(currentDoc()); }));
    add(QStringLiteral("saveas"),
        act(tr("Save &As…"), QString(), QKeySequence(QStringLiteral("Ctrl+Shift+S")), [this] { saveAs(currentDoc()); }));
    add(QStringLiteral("export"), act(tr("&Export a Copy…"), QStringLiteral("export"),
                                      QKeySequence(QStringLiteral("Ctrl+Alt+S")), [this] { exportAudio(false); }));
    add(QStringLiteral("exportsel"), act(tr("Export &Selection…"), QString(), {}, [this] { exportAudio(true); }));
    add(QStringLiteral("close"), act(tr("&Close"), QString(), QKeySequence::Close, [this] { closeDocument(currentDoc()); }));

    QAction *undo = m_undoGroup->createUndoAction(this, tr("&Undo"));
    undo->setIcon(Theme::icon(QStringLiteral("undo")));
    undo->setShortcut(QKeySequence::Undo);
    QAction *redo = m_undoGroup->createRedoAction(this, tr("&Redo"));
    redo->setIcon(Theme::icon(QStringLiteral("redo")));
    redo->setShortcuts({QKeySequence::Redo, QKeySequence(QStringLiteral("Ctrl+Y"))});
    addAction(undo);
    addAction(redo);
    add(QStringLiteral("undo"), undo);
    add(QStringLiteral("redo"), redo);
    add(QStringLiteral("cut"), act(tr("Cu&t"), QStringLiteral("cut"), QKeySequence::Cut, [this] { cutSelection(); }));
    add(QStringLiteral("copy"), act(tr("&Copy"), QStringLiteral("copy"), QKeySequence::Copy, [this] { copySelection(); }));
    add(QStringLiteral("paste"), act(tr("&Paste"), QStringLiteral("paste"), QKeySequence::Paste, [this] { paste(); }));
    add(QStringLiteral("pastenew"),
        act(tr("Paste to &New File"), QString(), QKeySequence(QStringLiteral("Ctrl+Alt+V")), [this] { pasteToNew(); }));
    add(QStringLiteral("mixpaste"),
        act(tr("&Mix Paste…"), QString(), QKeySequence(QStringLiteral("Ctrl+Shift+V")), [this] { mixPaste(); }));
    add(QStringLiteral("delete"), act(tr("&Delete"), QStringLiteral("trash"), QKeySequence::Delete, [this] { deleteSelection(); }));
    add(QStringLiteral("crop"), act(tr("C&rop (keep only the selection)"), QString(), QKeySequence(QStringLiteral("Ctrl+T")),
                                    [this] { crop(); }));
    add(QStringLiteral("zerocross"), act(tr("Snap Selection to &Zero Crossings"), QString(), QKeySequence(QStringLiteral("Shift+Z")),
                                         [this] { snapToZeroCrossings(); }));
    m_actions.value(QStringLiteral("zerocross"))
        ->setStatusTip(tr("Move the selection edges to the nearest points where the waveform crosses zero, for click-free cuts"));
    add(QStringLiteral("selectall"), act(tr("Select &All"), QString(), QKeySequence::SelectAll, [this] {
            if (Document *d = currentDoc())
                d->selectAll();
        }));
    add(QStringLiteral("deselect"), act(tr("D&eselect"), QString(), QKeySequence(QStringLiteral("Ctrl+Shift+A")), [this] {
            if (Document *d = currentDoc())
                d->setCursor(d->selectionStart());
        }));
    add(QStringLiteral("convert"), act(tr("Con&vert Sample Type…"), QString(), QKeySequence(QStringLiteral("Shift+T")),
                                       [this] { convertSampleType(); }));
    add(QStringLiteral("marker"), act(tr("Add &Marker"), QStringLiteral("marker"), QKeySequence(QStringLiteral("M")),
                                      [this] { addMarker(); }));
    add(QStringLiteral("nextmarker"), act(tr("Next Marker"), QString(), QKeySequence(QStringLiteral("Ctrl+Right")),
                                          [this] { jumpMarker(1); }));
    add(QStringLiteral("prevmarker"), act(tr("Previous Marker"), QString(), QKeySequence(QStringLiteral("Ctrl+Left")),
                                          [this] { jumpMarker(-1); }));

    // Transport.
    m_playAct = act(tr("Play / Stop"), QStringLiteral("play"), QKeySequence(QStringLiteral("Space")), [this] { togglePlay(); });
    add(QStringLiteral("play"), m_playAct);
    add(QStringLiteral("stop"), act(tr("Stop"), QStringLiteral("stop"), {}, [this] {
            if (m_engine->isRecording())
                toggleRecord();
            stopPlayback();
        }));
    m_recordAct = act(tr("Record"), QStringLiteral("record"), QKeySequence(QStringLiteral("Shift+Space")), [this] { toggleRecord(); });
    m_recordAct->setIcon(Theme::icon(QStringLiteral("record"), QColor(0xff, 0x5a, 0x5a)));
    add(QStringLiteral("record"), m_recordAct);
    m_loopAct = act(tr("Loop Playback"), QStringLiteral("loop"), QKeySequence(QStringLiteral("Ctrl+L")), [] {});
    m_loopAct->setCheckable(true);
    add(QStringLiteral("loop"), m_loopAct);
    add(QStringLiteral("start"), act(tr("Go to Start"), QStringLiteral("start"), QKeySequence(QStringLiteral("Home")), [this] {
            if (Document *d = currentDoc()) {
                d->setCursor(0);
                if (EditorWidget *e = currentEditor())
                    e->view()->scrollTo(0);
                if (m_engine->isPlaying() && !m_previewing)
                    startPlayback(0);
            }
        }));
    add(QStringLiteral("end"), act(tr("Go to End"), QStringLiteral("end"), QKeySequence(QStringLiteral("End")), [this] {
            if (Document *d = currentDoc()) {
                stopPlayback();
                d->setCursor(d->frames());
                if (EditorWidget *e = currentEditor())
                    e->view()->scrollTo(double(d->frames()));
            }
        }));

    // View.
    add(QStringLiteral("zoomin"), act(tr("Zoom &In"), QStringLiteral("zoomin"), QKeySequence(QStringLiteral("=")), [this] {
            if (EditorWidget *e = currentEditor())
                e->view()->zoomBy(2.0, e->view()->leftFrame() + e->view()->visibleFrames() / 2);
        }));
    add(QStringLiteral("zoomout"), act(tr("Zoom &Out"), QStringLiteral("zoomout"), QKeySequence(QStringLiteral("-")), [this] {
            if (EditorWidget *e = currentEditor())
                e->view()->zoomBy(0.5, e->view()->leftFrame() + e->view()->visibleFrames() / 2);
        }));
    add(QStringLiteral("zoomfit"), act(tr("Zoom Out &Full"), QStringLiteral("zoomfit"), QKeySequence(QStringLiteral("\\")), [this] {
            if (EditorWidget *e = currentEditor())
                e->view()->zoomToFit();
        }));
    add(QStringLiteral("zoomsel"), act(tr("Zoom to &Selection"), QStringLiteral("zoomsel"), QKeySequence(QStringLiteral("Ctrl+E")), [this] {
            if (EditorWidget *e = currentEditor())
                if (e->document()->hasSelection())
                    e->view()->zoomToRange(e->document()->selectionStart(), e->document()->selectionEnd());
        }));
    m_spectralAct = act(tr("Spectral Frequency Display"), QStringLiteral("spectral"), QKeySequence(QStringLiteral("D")), [this] {
        const bool on = m_spectralAct->isChecked();
        for (EditorWidget *e : std::as_const(m_editors))
            e->view()->setMode(on ? WaveformView::Mode::Spectral : WaveformView::Mode::Waveform);
    });
    m_spectralAct->setCheckable(true);
    add(QStringLiteral("spectral"), m_spectralAct);

    // Analyze.
    add(QStringLiteral("stats"), act(tr("&Amplitude Statistics…"), QStringLiteral("info"), QKeySequence(QStringLiteral("Ctrl+I")), [this] {
            Document *d = currentDoc();
            if (!d || d->frames() == 0)
                return;
            int64_t s, n;
            d->effectiveRange(s, n);
            const AudioBuffer slice = d->buffer().slice(s, n);
            Analysis::Stats st;
            if (!runBusy(tr("Measuring…"), [&](QString *) {
                    st = Analysis::stats(slice);
                    return true;
                }))
                return;
            StatsDialog dlg(st, d->hasSelection() ? tr("Selection, %1").arg(formatTime(slice.seconds())) : tr("Whole file"), this);
            dlg.exec();
        }));
    add(QStringLiteral("spectrum"), act(tr("&Frequency Analysis…"), QString(), QKeySequence(QStringLiteral("Alt+Z")), [this] {
            Document *d = currentDoc();
            if (!d || d->frames() == 0)
                return;
            int64_t s, n;
            d->effectiveRange(s, n);
            SpectrumDialog dlg(d->buffer().slice(s, n), d->hasSelection() ? tr("Selection") : tr("Whole file"), this);
            dlg.exec();
        }));
}

void MainWindow::buildMenus()
{
    auto a = [this](const char *id) { return m_actions.value(QString::fromLatin1(id)); };
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addAction(a("new"));
    file->addAction(a("open"));
    m_recentMenu = file->addMenu(tr("Open &Recent"));
    rebuildRecentMenu();
    file->addSeparator();
    file->addAction(a("save"));
    file->addAction(a("saveas"));
    file->addAction(a("export"));
    file->addAction(a("exportsel"));
    file->addSeparator();
    file->addAction(a("close"));
    file->addAction(tr("E&xit"), QKeySequence::Quit, this, &QWidget::close);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    edit->addAction(a("undo"));
    edit->addAction(a("redo"));
    edit->addSeparator();
    for (const char *id : {"cut", "copy", "paste", "pastenew", "mixpaste", "delete", "crop"})
        edit->addAction(a(id));
    edit->addSeparator();
    edit->addAction(a("selectall"));
    edit->addAction(a("deselect"));
    edit->addAction(a("zerocross"));
    edit->addSeparator();
    edit->addAction(tr("Insert &Silence…"), this, [this] { generate(QStringLiteral("silence")); });
    edit->addAction(a("convert"));
    edit->addSeparator();
    edit->addAction(a("marker"));
    edit->addAction(a("nextmarker"));
    edit->addAction(a("prevmarker"));

    m_effectsMenu = menuBar()->addMenu(tr("Effe&cts"));
    QHash<QString, QMenu *> groups;
    for (const QString &g : Effects::groups())
        groups.insert(g, m_effectsMenu->addMenu(g));
    for (const Effects::Effect &e : Effects::all()) {
        const QString id = e.id;
        QAction *ea = groups.value(e.group)->addAction(e.params.isEmpty() ? e.name : e.name + QStringLiteral("…"),
                                                        this, [this, id] { runEffect(id, true); });
        m_actions.insert(QStringLiteral("fx.") + id, ea);
    }
    // Audition's quick shortcuts for the most used ones.
    m_actions.value(QStringLiteral("fx.normalize"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    m_actions.value(QStringLiteral("fx.amplify"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+G")));
    m_actions.value(QStringLiteral("fx.silence"))->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Del")));
    m_effectsMenu->addSeparator();
    QAction *again = m_effectsMenu->addAction(tr("Repeat Last Effect"), this, [this] {
        const QString last = QSettings().value(QStringLiteral("effects/last")).toString();
        if (!last.isEmpty())
            runEffect(last, false);
    });
    again->setShortcut(QKeySequence(QStringLiteral("Ctrl+R")));
    addAction(again);

    QMenu *gen = menuBar()->addMenu(tr("&Generate"));
    gen->addAction(tr("&Tone…"), this, [this] { generate(QStringLiteral("tone")); });
    gen->addAction(tr("&Noise…"), this, [this] { generate(QStringLiteral("noise")); });
    gen->addAction(tr("&Silence…"), this, [this] { generate(QStringLiteral("silence")); });

    QMenu *an = menuBar()->addMenu(tr("&Analyze"));
    an->addAction(a("stats"));
    an->addAction(a("spectrum"));

    QMenu *view = menuBar()->addMenu(tr("&View"));
    for (const char *id : {"zoomin", "zoomout", "zoomfit", "zoomsel"})
        view->addAction(a(id));
    view->addSeparator();
    view->addAction(a("spectral"));

    QMenu *transport = menuBar()->addMenu(tr("&Transport"));
    for (const char *id : {"play", "stop", "record", "loop", "start", "end"})
        transport->addAction(a(id));

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&Keyboard Shortcuts"), this, [this] {
        QMessageBox::information(
            this, tr("Keyboard Shortcuts"),
            tr("<table cellspacing=4>"
               "<tr><td><b>Space</b></td><td>Play / stop</td></tr>"
               "<tr><td><b>Shift+Space</b></td><td>Record (inserts at the cursor)</td></tr>"
               "<tr><td><b>Ctrl+L</b></td><td>Loop playback</td></tr>"
               "<tr><td><b>Home / End</b></td><td>Go to start / end</td></tr>"
               "<tr><td><b>Wheel</b></td><td>Zoom at the pointer (Shift+wheel scrolls)</td></tr>"
               "<tr><td><b>= / - / \\</b></td><td>Zoom in / out / full</td></tr>"
               "<tr><td><b>Ctrl+E</b></td><td>Zoom to selection</td></tr>"
               "<tr><td><b>D</b></td><td>Spectral display</td></tr>"
               "<tr><td><b>Ctrl+T</b></td><td>Crop to selection</td></tr>"
               "<tr><td><b>Shift+Z</b></td><td>Snap selection edges to zero crossings</td></tr>"
               "<tr><td><b>Ctrl+Shift+V</b></td><td>Mix paste</td></tr>"
               "<tr><td><b>M</b></td><td>Add marker; Ctrl+Left/Right jumps between them</td></tr>"
               "<tr><td><b>Ctrl+Shift+N / G</b></td><td>Normalize / Amplify</td></tr>"
               "<tr><td><b>Ctrl+R</b></td><td>Repeat last effect with the same settings</td></tr>"
               "<tr><td><b>Ctrl+I / Alt+Z</b></td><td>Amplitude statistics / Frequency analysis</td></tr>"
               "</table>"));
    });
    help->addAction(tr("&About Open Audio Editor"), this, [this] {
        QMessageBox::about(this, tr("About Open Audio Editor"),
                           tr("<h3>Open Audio Editor %1</h3>"
                              "<p>A free audio editor built on Qt and FFmpeg.</p>"
                              "<p>Copyright © Tiny Moosh Games Inc. MIT License.</p>"
                              "<p>Uses FFmpeg (%2).</p>")
                               .arg(QStringLiteral(OAE_VERSION), QDir::toNativeSeparators(FFmpeg::ffmpegPath())));
    });

    auto *tb = addToolBar(tr("Main"));
    tb->setObjectName(QStringLiteral("mainToolbar"));
    tb->setMovable(false);
    tb->setIconSize(QSize(18, 18));
    for (const char *id : {"new", "open", "save", "export"})
        tb->addAction(a(id));
    tb->addSeparator();
    for (const char *id : {"undo", "redo"})
        tb->addAction(a(id));
    tb->addSeparator();
    for (const char *id : {"cut", "copy", "paste", "delete"})
        tb->addAction(a(id));
    tb->addSeparator();
    for (const char *id : {"zoomin", "zoomout", "zoomsel", "zoomfit"})
        tb->addAction(a(id));
    tb->addSeparator();
    tb->addAction(a("spectral"));
    tb->addAction(a("marker"));
    tb->addAction(a("stats"));
}

void MainWindow::buildDocks()
{
    auto *filesDock = new QDockWidget(tr("Files"), this);
    filesDock->setObjectName(QStringLiteral("filesDock"));
    m_files = new QListWidget(filesDock);
    m_files->setToolTip(tr("Open files. Double-click to close."));
    filesDock->setWidget(m_files);
    addDockWidget(Qt::LeftDockWidgetArea, filesDock);
    connect(m_files, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row < m_docs.size() && m_docs[row] != currentDoc())
            setCurrent(m_docs[row]);
    });
    connect(m_files, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *it) {
        const int row = m_files->row(it);
        if (row >= 0 && row < m_docs.size())
            closeDocument(m_docs[row]);
    });

    auto *markersDock = new QDockWidget(tr("Markers"), this);
    markersDock->setObjectName(QStringLiteral("markersDock"));
    m_markers = new QTableWidget(0, 2, markersDock);
    m_markers->setHorizontalHeaderLabels({tr("Name"), tr("Time")});
    m_markers->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_markers->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_markers->verticalHeader()->hide();
    m_markers->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_markers->setContextMenuPolicy(Qt::ActionsContextMenu);
    auto *del = new QAction(tr("Delete Marker"), m_markers);
    del->setShortcut(QKeySequence::Delete);
    del->setShortcutContext(Qt::WidgetShortcut);
    m_markers->addAction(del);
    connect(del, &QAction::triggered, this, [this] {
        if (Document *d = currentDoc())
            d->removeMarker(m_markers->currentRow());
    });
    markersDock->setWidget(m_markers);
    addDockWidget(Qt::LeftDockWidgetArea, markersDock);
    connect(m_markers, &QTableWidget::cellDoubleClicked, this, [this](int row, int col) {
        Document *d = currentDoc();
        if (!d || row < 0 || row >= d->markers().size() || col == 0)
            return;
        d->setCursor(d->markers()[row].frame);
        if (EditorWidget *e = currentEditor()) {
            WaveformView *v = e->view();
            v->scrollTo(double(d->markers()[row].frame) - v->visibleFrames() * 0.1);
        }
    });
    connect(m_markers, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *it) {
        if (m_refreshingMarkers || it->column() != 0)
            return;
        if (Document *d = currentDoc())
            d->renameMarker(it->row(), it->text());
    });
    resizeDocks({filesDock}, {220}, Qt::Horizontal);
}

// ---------------------------------------------------------------- documents

Document *MainWindow::currentDoc() const
{
    auto *ed = qobject_cast<EditorWidget *>(m_stack->currentWidget());
    return ed ? ed->document() : nullptr;
}

EditorWidget *MainWindow::currentEditor() const
{
    return qobject_cast<EditorWidget *>(m_stack->currentWidget());
}

EditorWidget *MainWindow::editorFor(Document *doc) const
{
    return doc ? m_editors.value(doc) : nullptr;
}

Document *MainWindow::addDocument(Document *doc)
{
    doc->setParent(this);
    m_docs << doc;
    auto *ed = new EditorWidget(doc, m_stack);
    if (m_spectralAct->isChecked())
        ed->view()->setMode(WaveformView::Mode::Spectral);
    m_editors.insert(doc, ed);
    m_stack->addWidget(ed);
    m_undoGroup->addStack(doc->undoStack());
    connect(doc, &Document::titleChanged, this, [this] {
        refreshFiles();
        updateUi();
    });
    connect(doc, &Document::selectionChanged, this, [this, doc] {
        if (doc == currentDoc()) {
            updateSelectionFields();
            updateUi();
        }
    });
    connect(doc, &Document::audioChanged, this, [this, doc] {
        if (doc == m_playDoc && !m_previewing)
            stopPlayback();
        if (doc == currentDoc())
            updateUi();
    });
    connect(doc, &Document::markersChanged, this, [this, doc] {
        if (doc == currentDoc())
            refreshMarkers();
    });
    connect(doc->undoStack(), &QUndoStack::cleanChanged, this, [this] { refreshFiles(); });
    connect(ed->view(), &WaveformView::hoverInfo, m_statusHover, &QLabel::setText);
    connect(ed->view(), &WaveformView::seekRequested, this, [this, doc](qint64 f) {
        if (m_engine->isPlaying() && !m_previewing && doc == m_playDoc)
            startPlayback(f);
    });
    setCurrent(doc);
    refreshFiles();
    return doc;
}

void MainWindow::setCurrent(Document *doc)
{
    EditorWidget *ed = editorFor(doc);
    if (!ed)
        return;
    m_stack->setCurrentWidget(ed);
    m_undoGroup->setActiveStack(doc->undoStack());
    const int row = int(m_docs.indexOf(doc));
    if (m_files->currentRow() != row)
        m_files->setCurrentRow(row);
    refreshMarkers();
    updateSelectionFields();
    updateUi();
    ed->view()->setFocus();
}

void MainWindow::refreshFiles()
{
    const QSignalBlocker block(m_files);
    m_files->clear();
    for (Document *d : std::as_const(m_docs)) {
        auto *it = new QListWidgetItem(Theme::icon(QStringLiteral("audio")), d->displayName() + (d->isModified() ? QStringLiteral(" *") : QString()));
        it->setToolTip(d->path().isEmpty() ? tr("Not saved yet") : QDir::toNativeSeparators(d->path()));
        m_files->addItem(it);
    }
    m_files->setCurrentRow(int(m_docs.indexOf(currentDoc())));
}

bool MainWindow::maybeSave(Document *doc)
{
    if (!doc || !doc->isModified() || doc->frames() == 0)
        return true;
    setCurrent(doc);
    const auto r = QMessageBox::question(this, tr("Save changes?"),
                                         tr("Save changes to %1 before closing?").arg(doc->displayName()),
                                         QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (r == QMessageBox::Cancel)
        return false;
    if (r == QMessageBox::Save)
        return save(doc);
    return true;
}

bool MainWindow::closeDocument(Document *doc)
{
    if (!doc || !maybeSave(doc))
        return false;
    if (doc == m_playDoc)
        stopPlayback();
    if (doc == m_recDoc && m_engine->isRecording())
        m_engine->stopRecording();
    EditorWidget *ed = m_editors.take(doc);
    m_undoGroup->removeStack(doc->undoStack());
    m_docs.removeAll(doc);
    m_stack->removeWidget(ed);
    ed->deleteLater();
    doc->deleteLater();
    if (!m_docs.isEmpty())
        setCurrent(m_docs.last());
    else
        m_stack->setCurrentIndex(0);
    refreshFiles();
    refreshMarkers();
    updateUi();
    return true;
}

void MainWindow::newFile()
{
    QSettings s;
    int rate = s.value(QStringLiteral("new/rate"), 48000).toInt();
    int ch = s.value(QStringLiteral("new/channels"), 2).toInt();
    if (!askAudioFormat(this, tr("New Audio File"), rate, ch))
        return;
    s.setValue(QStringLiteral("new/rate"), rate);
    s.setValue(QStringLiteral("new/channels"), ch);
    auto *doc = new Document;
    doc->setBuffer(AudioBuffer(ch, 0, rate));
    FFmpeg::ExportOptions o;
    doc->setSaveOptions(o);
    addDocument(doc);
}

void MainWindow::openFiles()
{
    QSettings s;
    const QStringList paths = QFileDialog::getOpenFileNames(this, tr("Open Audio"), s.value(QStringLiteral("dirs/open")).toString(),
                                                            tr(kAudioFilter));
    if (paths.isEmpty())
        return;
    s.setValue(QStringLiteral("dirs/open"), QFileInfo(paths.first()).absolutePath());
    for (const QString &p : paths)
        openPath(p);
}

bool MainWindow::openPath(const QString &pathIn)
{
    const QString path = QFileInfo(pathIn).absoluteFilePath();
    for (Document *d : std::as_const(m_docs))
        if (QFileInfo(d->path()) == QFileInfo(path)) {
            setCurrent(d);
            return true;
        }
    FFmpeg::ProbeInfo info;
    AudioBuffer buf;
    QProgressDialog progress(tr("Opening %1…").arg(QFileInfo(path).fileName()), tr("Cancel"), 0, 1000, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    std::atomic_bool cancel{false};
    std::atomic<double> fraction{0};
    QString err;
    auto future = QtConcurrent::run([&] {
        info = FFmpeg::probe(path);
        if (!info.ok) {
            err = info.error;
            return false;
        }
        return FFmpeg::decode(path, buf, &err, [&](double f) { fraction = f; }, &cancel);
    });
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcher<bool>::finished, &loop, &QEventLoop::quit);
    connect(&progress, &QProgressDialog::canceled, this, [&] { cancel = true; });
    QTimer tick;
    connect(&tick, &QTimer::timeout, this, [&] { progress.setValue(int(fraction.load() * 1000)); });
    tick.start(50);
    watcher.setFuture(future);
    loop.exec();
    tick.stop();
    progress.reset();
    if (!future.result()) {
        if (!cancel)
            QMessageBox::warning(this, tr("Could not open file"), tr("%1\n\n%2").arg(QDir::toNativeSeparators(path), err));
        return false;
    }
    auto *doc = new Document;
    doc->setBuffer(buf);
    doc->setPath(path);
    doc->setSourceInfo(info);
    doc->setSaveOptions(FFmpeg::defaultOptionsFor(path, info));
    addDocument(doc);
    addRecent(path);
    return true;
}

bool MainWindow::save(Document *doc)
{
    if (!doc)
        return false;
    if (!doc->canSaveInPlace())
        return saveAs(doc);
    stopPlayback();
    QString err;
    const AudioBuffer &b = doc->buffer();
    const QString path = doc->path();
    const FFmpeg::ExportOptions o = doc->saveOptions();
    if (!runBusy(tr("Saving %1…").arg(doc->displayName()), [&](QString *e) { return FFmpeg::encode(b, path, o, e); }))
        return false;
    doc->setClean();
    refreshFiles();
    statusBar()->showMessage(tr("Saved %1").arg(QDir::toNativeSeparators(path)), 4000);
    return true;
}

bool MainWindow::saveAs(Document *doc)
{
    if (!doc)
        return false;
    QSettings s;
    QString suggested = doc->path();
    if (suggested.isEmpty())
        suggested = QDir(s.value(QStringLiteral("dirs/save"), QStandardPaths::writableLocation(QStandardPaths::MusicLocation))
                             .toString())
                        .filePath(doc->displayName() + QStringLiteral(".wav"));
    ExportDialog dlg(tr("Save As"), QDir::toNativeSeparators(suggested), doc->saveOptions(), doc->sampleRate(), this);
    if (dlg.exec() != QDialog::Accepted)
        return false;
    const QString path = dlg.path();
    FFmpeg::ExportOptions o = dlg.options();
    stopPlayback();
    AudioBuffer b = doc->buffer();
    if (!runBusy(tr("Saving…"), [&](QString *e) { return FFmpeg::encode(b, path, o, e); }))
        return false;
    s.setValue(QStringLiteral("dirs/save"), QFileInfo(path).absolutePath());
    o.sampleRate = 0;
    doc->setPath(path);
    doc->setSaveOptions(o);
    doc->setClean();
    addRecent(path);
    refreshFiles();
    return true;
}

void MainWindow::exportAudio(bool selectionOnly)
{
    Document *doc = currentDoc();
    if (!doc || doc->frames() == 0)
        return;
    if (selectionOnly && !doc->hasSelection()) {
        statusBar()->showMessage(tr("Select some audio to export first"), 3000);
        return;
    }
    QSettings s;
    const QString base = doc->path().isEmpty() ? doc->displayName() : QFileInfo(doc->path()).completeBaseName();
    FFmpeg::ExportOptions o = doc->saveOptions();
    const QString fmt = s.value(QStringLiteral("export/format"), o.format).toString();
    o.format = fmt;
    QString ext = QStringLiteral("wav");
    for (const FFmpeg::FormatInfo &f : FFmpeg::exportFormats())
        if (f.id == fmt)
            ext = f.extension;
    const QString dir = s.value(QStringLiteral("dirs/export"), doc->path().isEmpty()
                                                                  ? QStandardPaths::writableLocation(QStandardPaths::MusicLocation)
                                                                  : QFileInfo(doc->path()).absolutePath())
                            .toString();
    const QString suggested = QDir(dir).filePath(base + (selectionOnly ? tr(" (selection)") : tr(" (copy)")) + QLatin1Char('.') + ext);
    ExportDialog dlg(selectionOnly ? tr("Export Selection") : tr("Export a Copy"), QDir::toNativeSeparators(suggested), o,
                     doc->sampleRate(), this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString path = dlg.path();
    const FFmpeg::ExportOptions opt = dlg.options();
    const AudioBuffer b = selectionOnly ? doc->buffer().slice(doc->selectionStart(), doc->selectionLength()) : doc->buffer();
    if (!runBusy(tr("Exporting…"), [&](QString *e) { return FFmpeg::encode(b, path, opt, e); }))
        return;
    s.setValue(QStringLiteral("export/format"), opt.format);
    s.setValue(QStringLiteral("dirs/export"), QFileInfo(path).absolutePath());
    statusBar()->showMessage(tr("Exported %1").arg(QDir::toNativeSeparators(path)), 5000);
}

void MainWindow::addRecent(const QString &path)
{
    QSettings s;
    QStringList list = s.value(QStringLiteral("recent")).toStringList();
    list.removeAll(path);
    list.prepend(path);
    while (list.size() > 12)
        list.removeLast();
    s.setValue(QStringLiteral("recent"), list);
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!m_recentMenu)
        return;
    m_recentMenu->clear();
    const QStringList list = QSettings().value(QStringLiteral("recent")).toStringList();
    for (const QString &p : list)
        m_recentMenu->addAction(QDir::toNativeSeparators(p), this, [this, p] { openPath(p); });
    m_recentMenu->setEnabled(!list.isEmpty());
    if (!list.isEmpty()) {
        m_recentMenu->addSeparator();
        m_recentMenu->addAction(tr("Clear List"), this, [this] {
            QSettings().remove(QStringLiteral("recent"));
            rebuildRecentMenu();
        });
    }
}

// ---------------------------------------------------------------- editing

bool MainWindow::runBusy(const QString &label, const std::function<bool(QString *)> &fn)
{
    QString err;
    QProgressDialog progress(label, QString(), 0, 0, this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(400);
    progress.setCancelButton(nullptr);
    QApplication::setOverrideCursor(Qt::BusyCursor);
    auto future = QtConcurrent::run([&] { return fn(&err); });
    QFutureWatcher<bool> watcher;
    QEventLoop loop;
    connect(&watcher, &QFutureWatcher<bool>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(future);
    if (!future.isFinished())
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    QApplication::restoreOverrideCursor();
    progress.reset();
    const bool ok = future.result();
    if (!ok && !err.isEmpty())
        QMessageBox::warning(this, QApplication::applicationName(), err);
    return ok;
}

bool MainWindow::conformToDocument(AudioBuffer &b, Document *doc)
{
    if (!doc || doc->channels() == 0)
        return true;
    if (b.channels() != doc->channels())
        b = Dsp::toChannels(b, doc->channels());
    if (b.sampleRate() != doc->sampleRate() && !b.isEmpty()) {
        AudioBuffer out;
        const int rate = doc->sampleRate();
        if (!runBusy(tr("Converting sample rate…"), [&](QString *e) {
                return FFmpeg::filter(b, QStringLiteral("aresample=%1").arg(rate), out, e, rate);
            }))
            return false;
        b = std::move(out);
    }
    return true;
}

void MainWindow::copySelection()
{
    Document *d = currentDoc();
    if (!d || !d->hasSelection())
        return;
    m_clipboard = d->buffer().slice(d->selectionStart(), d->selectionLength());
    statusBar()->showMessage(tr("Copied %1").arg(formatTime(m_clipboard.seconds())), 2000);
    updateUi();
}

void MainWindow::cutSelection()
{
    Document *d = currentDoc();
    if (!d || !d->hasSelection())
        return;
    copySelection();
    d->deleteRange(d->selectionStart(), d->selectionLength(), tr("Cut"));
}

void MainWindow::paste()
{
    Document *d = currentDoc();
    if (!d || m_clipboard.isEmpty())
        return;
    AudioBuffer b = m_clipboard;
    if (!conformToDocument(b, d))
        return;
    if (d->channels() == 0) {
        d->replaceAll(b, tr("Paste"));
        return;
    }
    d->replaceRange(d->selectionStart(), d->selectionLength(), b, tr("Paste"));
}

void MainWindow::pasteToNew()
{
    if (m_clipboard.isEmpty())
        return;
    auto *doc = new Document;
    doc->setBuffer(m_clipboard);
    addDocument(doc);
}

void MainWindow::mixPaste()
{
    Document *d = currentDoc();
    if (!d || m_clipboard.isEmpty() || d->channels() == 0)
        return;
    bool ok = false;
    const double gain = QInputDialog::getDouble(this, tr("Mix Paste"), tr("Level of the pasted audio (dB):"),
                                                QSettings().value(QStringLiteral("mixpaste/gain"), 0.0).toDouble(), -60, 12, 1, &ok);
    if (!ok)
        return;
    QSettings().setValue(QStringLiteral("mixpaste/gain"), gain);
    AudioBuffer clip = m_clipboard;
    if (!conformToDocument(clip, d))
        return;
    const int64_t at = d->cursor();
    const int64_t span = std::min<int64_t>(clip.frames(), d->frames() - at);
    AudioBuffer region = d->buffer().slice(at, span);
    Dsp::mixInto(region, 0, clip, gain);
    d->replaceRange(at, span, region, tr("Mix Paste"));
}

void MainWindow::deleteSelection()
{
    Document *d = currentDoc();
    if (d && d->hasSelection())
        d->deleteRange(d->selectionStart(), d->selectionLength(), tr("Delete"));
}

void MainWindow::crop()
{
    Document *d = currentDoc();
    if (!d || !d->hasSelection())
        return;
    const AudioBuffer keep = d->buffer().slice(d->selectionStart(), d->selectionLength());
    const int64_t start = d->selectionStart();
    d->undoStack()->beginMacro(tr("Crop"));
    d->deleteRange(start + keep.frames(), d->frames() - start - keep.frames(), tr("Crop"));
    d->deleteRange(0, start, tr("Crop"));
    d->undoStack()->endMacro();
    d->selectAll();
}

void MainWindow::snapToZeroCrossings()
{
    Document *d = currentDoc();
    if (!d || !d->hasSelection())
        return;
    // Look up to 50 ms either way: enough to reach a crossing in anything above 10 Hz.
    const int64_t reach = std::max<int64_t>(1, d->sampleRate() / 20);
    const int64_t s = d->selectionStart(), e = d->selectionEnd();
    const int64_t ns = Dsp::nearestZeroCrossing(d->buffer(), s, reach);
    const int64_t ne = Dsp::nearestZeroCrossing(d->buffer(), e, reach);
    if (ne <= ns) {
        statusBar()->showMessage(tr("The selection is too short to snap to zero crossings"), 3000);
        return;
    }
    d->setSelection(ns, ne);
    const double ms = 1000.0 / d->sampleRate();
    statusBar()->showMessage(tr("Snapped to zero crossings (start %1%2 ms, end %3%4 ms)")
                                 .arg(ns >= s ? QStringLiteral("+") : QString())
                                 .arg((ns - s) * ms, 0, 'f', 2)
                                 .arg(ne >= e ? QStringLiteral("+") : QString())
                                 .arg((ne - e) * ms, 0, 'f', 2),
                             4000);
}

void MainWindow::convertSampleType()
{
    Document *d = currentDoc();
    if (!d || d->channels() == 0)
        return;
    int rate = d->sampleRate(), ch = d->channels();
    if (!askAudioFormat(this, tr("Convert Sample Type"), rate, ch))
        return;
    if (rate == d->sampleRate() && ch == d->channels())
        return;
    stopPlayback();
    AudioBuffer b = Dsp::toChannels(d->buffer(), ch);
    if (rate != d->sampleRate()) {
        AudioBuffer out;
        if (!runBusy(tr("Resampling…"), [&](QString *e) {
                return FFmpeg::filter(b, QStringLiteral("aresample=%1:resampler=swr:filter_size=64:cutoff=0.97").arg(rate),
                                      out, e, rate);
            }))
            return;
        b = std::move(out);
    }
    b.setSampleRate(rate);
    d->replaceAll(b, tr("Convert Sample Type"));
    updateStatus();
}

void MainWindow::runEffect(const QString &id, bool withDialog)
{
    Document *d = currentDoc();
    const Effects::Effect *fx = Effects::find(id);
    if (!d || !fx || d->frames() == 0)
        return;
    Effects::Values values = EffectDialog::remembered(*fx);
    const QString scope = d->hasSelection() ? tr("Applies to the selection (%1).").arg(formatTime(double(d->selectionLength()) / d->sampleRate()))
                                            : tr("Nothing is selected, so this applies to the whole file.");
    if (withDialog && !fx->params.isEmpty()) {
        EffectDialog dlg(*fx, scope, [this, fx](const Effects::Values &v) { previewEffect(*fx, v); },
                         [this] { stopPlayback(); }, this);
        m_previewSource = previewSliceFor(d);
        dlg.setPreviewSource(m_previewSource);
        // Changing a setting while the preview plays re-renders it, so you hear the change.
        connect(&dlg, &EffectDialog::valuesChanged, this, [this, fx](const Effects::Values &v) {
            m_liveEffect = fx;
            m_liveValues = v;
            if (m_previewing)
                m_liveTimer->start();
        });
        m_activeDialog = &dlg;
        const int r = dlg.exec();
        m_activeDialog = nullptr;
        m_liveTimer->stop();
        m_previewSource = AudioBuffer();
        if (r != QDialog::Accepted)
            return;
        values = dlg.values();
    }
    stopPlayback();
    int64_t start, count;
    d->effectiveRange(start, count);
    AudioBuffer work = d->buffer().slice(start, count);
    const Effects::Apply apply = fx->apply;
    if (!runBusy(tr("Applying %1…").arg(fx->name), [&](QString *e) { return apply(work, values, e); }))
        return;
    QSettings().setValue(QStringLiteral("effects/last"), id);
    d->replaceRange(start, count, work, fx->name, d->hasSelection());
    if (!d->hasSelection())
        d->setCursor(start);
}

AudioBuffer MainWindow::previewSliceFor(Document *d) const
{
    if (!d || d->frames() == 0)
        return {};
    int64_t start, count;
    d->effectiveRange(start, count);
    if (!d->hasSelection()) {
        // Preview from the cursor, so the user hears the part they're looking at.
        start = d->cursor() < d->frames() ? d->cursor() : 0;
        count = d->frames() - start;
    }
    count = std::min<int64_t>(count, int64_t(d->sampleRate()) * 8);
    return d->buffer().slice(start, count);
}

void MainWindow::previewEffect(const Effects::Effect &e, const Effects::Values &v)
{
    Document *d = currentDoc();
    if (!d)
        return;
    AudioBuffer work = m_previewSource.isEmpty() ? previewSliceFor(d) : m_previewSource;
    const Effects::Apply apply = e.apply;
    if (!runBusy(tr("Preparing preview…"), [&](QString *err) { return apply(work, v, err); }))
        return;
    stopPlayback();
    // Loops until stopped, like Audition, so settings can be adjusted while listening.
    if (m_engine->playCopy(work, 0, true)) {
        m_previewing = true;
        m_liveEffect = &e;
        m_liveValues = v;
        if (m_activeDialog)
            m_activeDialog->setPreviewPlaying(true);
    }
}

void MainWindow::rerenderPreview()
{
    if (!m_previewing || !m_liveEffect || m_previewSource.isEmpty())
        return;
    if (m_liveBusy) { // one render at a time; pick up the latest settings when it's done
        m_liveTimer->start();
        return;
    }
    m_liveBusy = true;
    const Effects::Apply apply = m_liveEffect->apply;
    const Effects::Values values = m_liveValues;
    const AudioBuffer src = m_previewSource;
    auto *watcher = new QFutureWatcher<AudioBuffer>(this);
    connect(watcher, &QFutureWatcher<AudioBuffer>::finished, this, [this, watcher] {
        AudioBuffer out = watcher->result();
        watcher->deleteLater();
        m_liveBusy = false;
        if (!m_previewing || out.isEmpty())
            return;
        const int64_t pos = m_engine->position();
        m_restartingPreview = true;
        const bool ok = m_engine->playCopy(out, pos, true);
        m_restartingPreview = false;
        if (!ok) {
            m_previewing = false;
            if (m_activeDialog)
                m_activeDialog->setPreviewPlaying(false);
        }
    });
    watcher->setFuture(QtConcurrent::run([apply, values, src] {
        AudioBuffer b = src;
        QString err;
        return apply(b, values, &err) ? b : AudioBuffer();
    }));
}

void MainWindow::generate(const QString &kind)
{
    Document *d = currentDoc();
    const int rate = d && d->channels() > 0 ? d->sampleRate() : 48000;
    const int ch = d && d->channels() > 0 ? d->channels() : 2;
    Effects::Effect g;
    g.id = QStringLiteral("gen.") + kind;
    Effects::Param dur;
    dur.key = QStringLiteral("seconds");
    dur.label = tr("Duration");
    dur.min = 0.01;
    dur.max = 3600;
    dur.def = kind == QLatin1String("silence") ? 1 : 5;
    dur.step = 0.5;
    dur.decimals = 3;
    dur.suffix = QStringLiteral(" s");
    if (kind == QLatin1String("tone")) {
        g.name = tr("Generate Tone");
        g.description = tr("Insert a test tone at the cursor.");
        Effects::Param wave;
        wave.key = QStringLiteral("wave");
        wave.label = tr("Waveform");
        wave.kind = Effects::Param::Kind::Choice;
        wave.choices = {tr("Sine"), tr("Square"), tr("Sawtooth"), tr("Triangle")};
        wave.max = 3;
        Effects::Param freq;
        freq.key = QStringLiteral("freq");
        freq.label = tr("Frequency");
        freq.min = 1;
        freq.max = rate / 2.0;
        freq.def = 440;
        freq.suffix = QStringLiteral(" Hz");
        Effects::Param amp;
        amp.key = QStringLiteral("amp");
        amp.label = tr("Level");
        amp.min = -60;
        amp.max = 0;
        amp.def = -6;
        amp.step = 0.5;
        amp.decimals = 1;
        amp.suffix = QStringLiteral(" dBFS");
        g.params = {wave, freq, amp, dur};
        g.apply = [rate, ch](AudioBuffer &b, const Effects::Values &v, QString *) {
            b = Dsp::tone(Dsp::Waveform(int(v.value(QStringLiteral("wave")))), v.value(QStringLiteral("freq")),
                          v.value(QStringLiteral("amp")), v.value(QStringLiteral("seconds")), rate, ch);
            return true;
        };
    } else if (kind == QLatin1String("noise")) {
        g.name = tr("Generate Noise");
        g.description = tr("Insert noise at the cursor.");
        Effects::Param color;
        color.key = QStringLiteral("color");
        color.label = tr("Colour");
        color.kind = Effects::Param::Kind::Choice;
        color.choices = {tr("White"), tr("Pink"), tr("Brown")};
        color.max = 2;
        color.def = 1;
        Effects::Param amp;
        amp.key = QStringLiteral("amp");
        amp.label = tr("Peak level");
        amp.min = -60;
        amp.max = 0;
        amp.def = -12;
        amp.step = 0.5;
        amp.decimals = 1;
        amp.suffix = QStringLiteral(" dBFS");
        g.params = {color, amp, dur};
        g.apply = [rate, ch](AudioBuffer &b, const Effects::Values &v, QString *) {
            b = Dsp::noise(Dsp::NoiseColor(int(v.value(QStringLiteral("color")))), v.value(QStringLiteral("amp")),
                           v.value(QStringLiteral("seconds")), rate, ch, unsigned(QDateTime::currentMSecsSinceEpoch()));
            return true;
        };
    } else {
        g.name = tr("Insert Silence");
        g.description = tr("Insert silence at the cursor.");
        g.params = {dur};
        g.apply = [rate, ch](AudioBuffer &b, const Effects::Values &v, QString *) {
            b = AudioBuffer(ch, int64_t(v.value(QStringLiteral("seconds")) * rate), rate);
            return true;
        };
    }
    const QString scope = d ? tr("Inserted at %1.").arg(d->formatTime(d->cursor())) : tr("Creates a new file.");
    EffectDialog::PreviewFn preview;
    if (kind != QLatin1String("silence"))
        preview = [this, &g](const Effects::Values &v) {
            Effects::Values shortened = v;
            shortened.insert(QStringLiteral("seconds"), std::min(4.0, v.value(QStringLiteral("seconds"))));
            AudioBuffer b;
            g.apply(b, shortened, nullptr);
            stopPlayback();
            if (m_engine->playCopy(b, 0, true)) {
                m_previewing = true;
                if (m_activeDialog)
                    m_activeDialog->setPreviewPlaying(true);
            }
        };
    EffectDialog dlg(g, scope, preview, [this] { stopPlayback(); }, this);
    m_activeDialog = &dlg;
    const int r = dlg.exec();
    m_activeDialog = nullptr;
    if (r != QDialog::Accepted)
        return;
    AudioBuffer b;
    g.apply(b, dlg.values(), nullptr);
    if (!d) {
        auto *doc = new Document;
        doc->setBuffer(b);
        addDocument(doc);
        return;
    }
    stopPlayback();
    if (d->channels() == 0)
        d->replaceAll(b, g.name);
    else
        d->insertAt(d->hasSelection() ? d->selectionStart() : d->cursor(), b, g.name);
}

// ---------------------------------------------------------------- transport

void MainWindow::togglePlay()
{
    if (m_engine->isRecording()) {
        toggleRecord();
        return;
    }
    if (m_engine->isPlaying()) {
        stopPlayback();
        return;
    }
    Document *d = currentDoc();
    if (!d)
        return;
    startPlayback(d->hasSelection() ? d->selectionStart() : d->cursor());
}

void MainWindow::startPlayback(int64_t from)
{
    Document *d = currentDoc();
    if (!d || d->frames() == 0)
        return;
    m_previewing = false;
    const bool loop = m_loopAct->isChecked();
    int64_t stopAt = 0, ls = 0, le = d->frames();
    if (d->hasSelection()) {
        ls = d->selectionStart();
        le = d->selectionEnd();
        if (from < ls || from >= le)
            from = ls;
        stopAt = le;
    }
    if (!loop && !d->hasSelection() && from >= d->frames())
        from = 0;
    if (!m_engine->play(&d->buffer(), from, stopAt, loop, ls, le)) {
        statusBar()->showMessage(m_engine->lastError(), 5000);
        return;
    }
    m_playDoc = d;
    updateUi();
}

void MainWindow::stopPlayback()
{
    if (m_engine->isPlaying())
        m_engine->stop();
}

void MainWindow::toggleRecord()
{
    if (m_engine->isRecording()) {
        AudioBuffer take = m_engine->stopRecording();
        m_transport->setRecording(false);
        Document *d = m_recDoc;
        m_recDoc = nullptr;
        updateUi();
        if (take.isEmpty())
            return;
        if (!d) {
            auto *doc = new Document;
            doc->setBuffer(take);
            addDocument(doc);
            return;
        }
        if (d->channels() == 0) {
            d->replaceAll(take, tr("Record"));
        } else {
            if (!conformToDocument(take, d))
                return;
            d->insertAt(std::min(m_recAt, d->frames()), take, tr("Record"));
        }
        setCurrent(d);
        return;
    }
    stopPlayback();
    Document *d = currentDoc();
    const int rate = d && d->channels() > 0 ? d->sampleRate() : 48000;
    const int ch = d && d->channels() > 0 ? d->channels() : 2;
    if (!m_engine->startRecording(rate, ch)) {
        QMessageBox::warning(this, tr("Record"), m_engine->lastError());
        return;
    }
    m_recDoc = d;
    m_recAt = d ? (d->hasSelection() ? d->selectionStart() : d->cursor()) : 0;
    m_transport->setRecording(true);
    updateUi();
}

// ---------------------------------------------------------------- markers / view

void MainWindow::addMarker()
{
    Document *d = currentDoc();
    if (!d || d->channels() == 0)
        return;
    const int64_t at = m_engine->isPlaying() && m_playDoc == d && !m_previewing ? m_engine->position() : d->cursor();
    d->addMarker(at);
    if (d->hasSelection() && !m_engine->isPlaying())
        d->addMarker(d->selectionEnd());
}

void MainWindow::jumpMarker(int dir)
{
    Document *d = currentDoc();
    if (!d || d->markers().isEmpty())
        return;
    const int64_t cur = d->cursor();
    int64_t target = -1;
    for (const Marker &m : d->markers()) {
        if (dir > 0 && m.frame > cur) {
            target = m.frame;
            break;
        }
        if (dir < 0 && m.frame < cur)
            target = m.frame;
    }
    if (target < 0)
        return;
    d->setCursor(target);
    if (EditorWidget *e = currentEditor()) {
        WaveformView *v = e->view();
        if (double(target) < v->leftFrame() || double(target) > v->leftFrame() + v->visibleFrames())
            v->scrollTo(double(target) - v->visibleFrames() * 0.1);
    }
}

void MainWindow::refreshMarkers()
{
    m_refreshingMarkers = true;
    Document *d = currentDoc();
    const int n = d ? int(d->markers().size()) : 0;
    m_markers->setRowCount(n);
    for (int i = 0; i < n; ++i) {
        const Marker &m = d->markers()[i];
        m_markers->setItem(i, 0, new QTableWidgetItem(m.name));
        auto *t = new QTableWidgetItem(d->formatTime(m.frame));
        t->setFlags(t->flags() & ~Qt::ItemIsEditable);
        m_markers->setItem(i, 1, t);
    }
    m_refreshingMarkers = false;
}

void MainWindow::updateSelectionFields()
{
    Document *d = currentDoc();
    if (!d) {
        m_transport->setSelection(QString(), QString(), QString(), false);
        return;
    }
    if (!m_engine->isPlaying() && !m_engine->isRecording())
        m_transport->setTime(d->formatTime(d->cursor()));
    m_transport->setSelection(d->formatTime(d->selectionStart()), d->formatTime(d->selectionEnd()),
                              d->formatTime(d->selectionLength()), d->channels() > 0);
}

void MainWindow::selectionFieldEdited(const QString &field, const QString &text)
{
    Document *d = currentDoc();
    double sec = 0;
    if (!d || !parseTime(text, sec)) {
        updateSelectionFields();
        return;
    }
    const int64_t f = int64_t(std::llround(sec * d->sampleRate()));
    int64_t a = d->selectionStart(), b = d->selectionEnd();
    if (field == QLatin1String("start"))
        a = f, b = std::max(b, f);
    else if (field == QLatin1String("end"))
        b = f;
    else
        b = a + f;
    if (a == b)
        d->setCursor(a);
    else
        d->setSelection(a, b);
    updateSelectionFields();
    if (EditorWidget *e = currentEditor())
        e->view()->setFocus();
}

void MainWindow::updateStatus()
{
    Document *d = currentDoc();
    if (!d || d->channels() == 0) {
        m_statusFormat->setText(d ? tr("Empty") : QString());
        m_statusSel->clear();
        return;
    }
    const double mb = double(d->frames()) * d->channels() * 4 / (1024.0 * 1024.0);
    const QString ch = d->channels() == 1 ? tr("Mono") : d->channels() == 2 ? tr("Stereo") : tr("%1 ch").arg(d->channels());
    m_statusFormat->setText(QStringLiteral("  %1 Hz · %2 · 32-bit float · %3 · %4 MB  ")
                                .arg(d->sampleRate())
                                .arg(ch, d->formatTime(d->frames()))
                                .arg(mb, 0, 'f', 1));
    m_statusSel->setText(d->hasSelection() ? tr("  Selection %1  ").arg(d->formatTime(d->selectionLength())) : QString());
}

void MainWindow::updateUi()
{
    Document *d = currentDoc();
    const bool has = d != nullptr;
    const bool audio = has && d->frames() > 0;
    const bool sel = has && d->hasSelection();
    const bool recording = m_engine->isRecording();
    for (const char *id : {"save", "saveas", "export", "close", "selectall", "convert", "marker", "zoomin", "zoomout",
                           "zoomfit", "stats", "spectrum", "nextmarker", "prevmarker"})
        m_actions.value(QString::fromLatin1(id))->setEnabled(has && !recording);
    for (const char *id : {"stats", "spectrum", "export"})
        m_actions.value(QString::fromLatin1(id))->setEnabled(audio && !recording);
    for (const char *id : {"cut", "copy", "delete", "crop", "exportsel", "zoomsel", "deselect", "zerocross"})
        m_actions.value(QString::fromLatin1(id))->setEnabled(sel && !recording);
    m_actions.value(QStringLiteral("paste"))->setEnabled(has && !m_clipboard.isEmpty() && !recording);
    m_actions.value(QStringLiteral("pastenew"))->setEnabled(!m_clipboard.isEmpty() && !recording);
    m_actions.value(QStringLiteral("mixpaste"))->setEnabled(audio && !m_clipboard.isEmpty() && !recording);
    if (m_effectsMenu)
        m_effectsMenu->setEnabled(audio && !recording);
    const bool playing = m_engine->isPlaying() && !m_previewing;
    m_playAct->setIcon(Theme::icon(playing ? QStringLiteral("pause") : QStringLiteral("play")));
    m_playAct->setEnabled(audio || recording);
    m_recordAct->setChecked(recording);
    QString title = QStringLiteral("Open Audio Editor");
    if (d)
        title = d->displayName() + (d->isModified() ? QStringLiteral(" *") : QString()) + QStringLiteral(" - ") + title;
    setWindowTitle(title);
    updateStatus();
}

// ---------------------------------------------------------------- window events

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (m_engine->isRecording())
        toggleRecord();
    for (Document *d : std::as_const(m_docs))
        if (!maybeSave(d)) {
            e->ignore();
            return;
        }
    m_engine->stop();
    QSettings s;
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    s.setValue(QStringLiteral("window/state"), saveState());
    e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile())
            openPath(u.toLocalFile());
}
