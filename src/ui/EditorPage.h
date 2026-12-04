#pragma once

#include "AppContext.h"

#include <QWidget>

class QLabel;
class QPlainTextEdit;
class QPoint;
class QPushButton;
class QSortFilterProxyModel;
class QTimer;
class QTreeView;
class QFileSystemModel;

namespace nixm {

class NixHighlighter;

/// The escape hatch: a plain Nix editor over the very same buffers the
/// structured pages edit, so anything the parser does not model can still be
/// changed by hand.
class EditorPage : public QWidget
{
    Q_OBJECT

public:
    explicit EditorPage(const AppContext &ctx, QWidget *parent = nullptr);

    /// Opens a file; with `line` (1-based) the cursor goes to that line.
    void openFile(const QString &absPath, int line = 0);
    QString currentFile() const { return m_currentPath; }

public slots:
    void refresh();
    void applyTheme();
    /// Re-reads the buffer when another page changed it.
    void syncFromBuffer();

signals:
    void configModified();
    /// Files appeared or disappeared, so every page has to re-read the tree.
    void projectStructureChanged();
    /// Rewritten buffers should be written to disk now.
    void saveRequested();
    void statusMessage(const QString &text);
    /// "Git history…" from the file tree's context menu.
    void fileHistoryRequested(const QString &absPath);

private:
    void buildUi();
    void onTreeActivated(const QModelIndex &index);
    void commitToBuffer();
    void reloadFromDisk();
    void showTreeMenu(const QPoint &pos);
    /// Deletes what is selected in the file tree, imports included.
    void deleteSelected();
    void deletePaths(const QStringList &paths);
    /// Empties the editor pane after its file went away.
    void closeFile();
    /// Absolute paths selected in the file tree.
    QStringList selectedPaths() const;

    AppContext m_ctx;
    QString m_currentPath;
    bool m_loading = false;

    QFileSystemModel *m_fsModel = nullptr;
    QTreeView *m_tree = nullptr;
    QPlainTextEdit *m_editor = nullptr;
    NixHighlighter *m_highlighter = nullptr;
    QLabel *m_header = nullptr;
    QPushButton *m_reload = nullptr;
    QPushButton *m_delete = nullptr;
    QTimer *m_debounce = nullptr;
};

} // namespace nixm
