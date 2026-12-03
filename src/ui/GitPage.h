#pragma once

#include "AppContext.h"
#include "core/GitRepo.h"

#include <QWidget>

#include <functional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QRadioButton;
class QStackedWidget;
class QTabWidget;
class QTableWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace nixm {

/// Version control for the configuration tree: what changed, staging, commits,
/// history, branches, undoing commits and resolving conflicts.
///
/// Every mutating command goes through the shared CommandRunner, so it shows up
/// in the log pane exactly as typed.
class GitPage : public QWidget
{
    Q_OBJECT

public:
    explicit GitPage(const AppContext &ctx, QWidget *parent = nullptr);

    const GitStatus &lastStatus() const { return m_status; }

public slots:
    void refresh();
    void applyTheme();
    /// Opens the History tab filtered to one file (absolute or repo-relative).
    void showFileHistory(const QString &path);

signals:
    void openFileRequested(const QString &absPath);
    void statusMessage(const QString &text);
    /// Emitted after a refresh so the header can show the branch.
    void repositoryStateChanged(const GitStatus &status);
    /// Asks MainWindow to flush dirty buffers before staging or committing.
    void saveRequested();
    /// A git command rewrote files on disk (switch, merge, revert, restore…),
    /// so every open buffer and page has to re-read them.
    void workingTreeChanged();

private:
    void buildUi();
    QWidget *buildSummary();
    QWidget *buildOperationBanner();
    QWidget *buildChangesTab();
    QWidget *buildChanges();
    QWidget *buildCommitBox();
    QWidget *buildHistoryTab();
    QWidget *buildBranchesTab();
    QWidget *buildSetupPage();

    void reloadChanges();
    void reloadHistory();
    void reloadBranches();
    void updateOperationBanner();
    void updateActions();

    void showDiffFor(QTreeWidgetItem *item);
    void showCommit(int row);
    void showCommitFileDiff();
    QStringList selectedPaths() const;
    const GitFileChange *currentChange() const;
    const GitCommit *currentCommit() const;
    QString currentCommitFile() const;
    QString currentBranchName(bool *remote = nullptr) const;
    QString absolutePath(const QString &repoPath) const;

    /// Runs the steps, then refreshes. With `treeChanged`, the project is
    /// re-read from disk as well, since git rewrote files under it.
    void runSteps(const QVector<CommandRunner::Step> &steps, const QString &done,
        bool treeChanged = false, std::function<void(bool ok)> after = {});
    void stageSelected();
    void unstageSelected();
    void discardSelected();
    void commitNow();
    void initRepository();
    void askIdentity();
    void pullNow();

    void resolveCurrent(GitRepo::ConflictSide side);
    void markCurrentResolved();
    void finishOperation();
    void abortOperation();

    void revertCurrent();
    void undoLastCommit();
    void restoreCommitFile();
    void newBranch(const QString &startPoint);
    void switchToSelectedBranch();
    void mergeSelectedBranch();
    void deleteSelectedBranch();

    void showChangesMenu(const QPoint &pos);
    void showHistoryMenu(const QPoint &pos);
    void showCommitFilesMenu(const QPoint &pos);

    AppContext m_ctx;
    GitStatus m_status;
    QVector<GitCommit> m_commits;
    QVector<GitBranch> m_branchList;
    QString m_headHash;
    bool m_headUndoable = false;   // a non-merge commit with a parent, not pushed
    QString m_historyPath;     // repo-relative; empty shows every commit
    bool m_updating = false;
    QString m_pendingMessage;

    QStackedWidget *m_stack = nullptr;
    QTabWidget *m_tabs = nullptr;
    QWidget *m_changesTab = nullptr;
    QWidget *m_historyTab = nullptr;

    QLabel *m_branchLabel = nullptr;
    QLabel *m_remoteLabel = nullptr;
    QLabel *m_warning = nullptr;
    QPushButton *m_fetchButton = nullptr;
    QPushButton *m_pullButton = nullptr;
    QPushButton *m_pushButton = nullptr;

    QWidget *m_banner = nullptr;
    QLabel *m_bannerText = nullptr;
    QPushButton *m_finishButton = nullptr;
    QPushButton *m_abortButton = nullptr;

    QTreeWidget *m_changes = nullptr;
    QPlainTextEdit *m_diff = nullptr;
    QPushButton *m_stageButton = nullptr;
    QPushButton *m_unstageButton = nullptr;
    QPushButton *m_discardButton = nullptr;
    QWidget *m_conflictRow = nullptr;
    QPushButton *m_keepMineButton = nullptr;
    QPushButton *m_takeTheirsButton = nullptr;
    QPushButton *m_resolvedButton = nullptr;

    QPlainTextEdit *m_message = nullptr;
    QCheckBox *m_amend = nullptr;
    QCheckBox *m_stageAll = nullptr;
    QPushButton *m_commitButton = nullptr;
    QPushButton *m_undoButton = nullptr;

    QWidget *m_historyFilterBar = nullptr;
    QLabel *m_historyFilterLabel = nullptr;
    QTableWidget *m_history = nullptr;
    QPushButton *m_revertButton = nullptr;
    QPushButton *m_branchHereButton = nullptr;
    QLabel *m_commitHeader = nullptr;
    QRadioButton *m_compareWithHead = nullptr;
    QRadioButton *m_compareCommit = nullptr;
    QTreeWidget *m_commitFiles = nullptr;
    QPushButton *m_fileHistoryButton = nullptr;
    QPushButton *m_restoreButton = nullptr;
    QPlainTextEdit *m_commitDiff = nullptr;

    QTableWidget *m_branches = nullptr;
    QPushButton *m_switchButton = nullptr;
    QPushButton *m_newBranchButton = nullptr;
    QPushButton *m_mergeButton = nullptr;
    QPushButton *m_deleteBranchButton = nullptr;

    QLabel *m_setupText = nullptr;
    QPushButton *m_initButton = nullptr;
};

} // namespace nixm
