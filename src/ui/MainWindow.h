#pragma once

#include "core/AudioBuffer.h"
#include "core/Document.h"
#include "core/Effects.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include "EffectDialog.h"
#include <functional>

class AudioEngine;

class EditorWidget;
class EffectDialog;
class LevelMeter;
class QAction;
class QLabel;
class QListWidget;
class QMenu;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QUndoGroup;
class TransportBar;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    bool openPath(const QString &path);
    // Applies a selection ("START:END" seconds) and display mode for --screenshot.
    void prepareScreenshot(const QString &selection, bool spectral);
    // Opens an effect's dialog (non-modal) for --screenshot, optionally with a simulated preview
    // playhead at `playheadSeconds` into the preview.
    QWidget *effectDialogForScreenshot(const QString &id, double playheadSeconds);

protected:
    void closeEvent(QCloseEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;

private:
    // ---------------------------------------------------------------- setup
    void buildActions();
    void buildMenus();
    void buildDocks();
    QAction *act(const QString &text, const QString &icon, const QKeySequence &key, std::function<void()> fn);

    // ---------------------------------------------------------------- documents
    Document *currentDoc() const;
    EditorWidget *currentEditor() const;
    EditorWidget *editorFor(Document *doc) const;
    Document *addDocument(Document *doc);
    void setCurrent(Document *doc);
    bool closeDocument(Document *doc);
    bool maybeSave(Document *doc);
    void newFile();
    void openFiles();
    bool save(Document *doc);
    bool saveAs(Document *doc);
    void exportAudio(bool selectionOnly);
    void addRecent(const QString &path);
    void rebuildRecentMenu();

    // ---------------------------------------------------------------- editing
    void copySelection();
    void cutSelection();
    void paste();
    void pasteToNew();
    void mixPaste();
    void deleteSelection();
    void crop();
    void snapToZeroCrossings();
    void convertSampleType();
    void runEffect(const QString &id, bool withDialog);
    void generate(const QString &kind);
    // Runs fn on a worker thread with a busy dialog; returns false if it failed or was cancelled.
    bool runBusy(const QString &label, const std::function<bool(QString *)> &fn);
    bool conformToDocument(AudioBuffer &b, Document *doc);

    // ---------------------------------------------------------------- transport
    void togglePlay();
    void startPlayback(int64_t from);
    void stopPlayback();
    void toggleRecord();
    void previewEffect(const Effects::Effect &e, const Effects::Values &v);
    // Re-renders a running preview with new settings and carries on from the same spot.
    void rerenderPreview();
    AudioBuffer previewSliceFor(Document *d) const;

    // ---------------------------------------------------------------- markers / view
    void addMarker();
    void jumpMarker(int dir);
    void refreshMarkers();
    void refreshFiles();
    void updateUi();
    void updateSelectionFields();
    void updateStatus();
    void selectionFieldEdited(const QString &field, const QString &text);

    QStackedWidget *m_stack;
    QList<Document *> m_docs;
    QHash<Document *, EditorWidget *> m_editors;
    QUndoGroup *m_undoGroup;
    AudioEngine *m_engine;
    TransportBar *m_transport;
    LevelMeter *m_meter;
    QListWidget *m_files;
    QTableWidget *m_markers;
    QLabel *m_statusFormat, *m_statusSel, *m_statusHover;
    QMenu *m_recentMenu = nullptr;
    QMenu *m_effectsMenu = nullptr;

    QHash<QString, QAction *> m_actions;
    QAction *m_playAct = nullptr, *m_recordAct = nullptr, *m_loopAct = nullptr, *m_spectralAct = nullptr;

    AudioBuffer m_clipboard;
    QPointer<Document> m_playDoc;
    QPointer<Document> m_recDoc;
    int64_t m_recAt = 0;
    bool m_previewing = false;
    QPointer<EffectDialog> m_activeDialog;
    bool m_refreshingMarkers = false;
    AudioBuffer m_previewSource;
    QTimer *m_liveTimer = nullptr;
    const Effects::Effect *m_liveEffect = nullptr;
    Effects::Values m_liveValues;
    bool m_restartingPreview = false;
    bool m_liveBusy = false;
};
