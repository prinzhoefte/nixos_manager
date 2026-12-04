#pragma once

#include "AppContext.h"
#include "core/RebuildProgress.h"
#include "core/SystemOps.h"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QTableWidget;
class QTreeWidget;

namespace nixm {

/// Everything that touches the running system: rebuilds, generations, flake
/// inputs and cleanup. Each button assembles a list of commands and hands it to
/// the shared CommandRunner, so the log pane always shows what actually ran.
class SystemPage : public QWidget
{
    Q_OBJECT

public:
    explicit SystemPage(const AppContext &ctx, QWidget *parent = nullptr);

    void startRebuildFor(const QString &host);

public slots:
    void refresh();
    void applyTheme();
    void refreshGenerations();
    void refreshFlakeInputs();

signals:
    /// Asks MainWindow to flush dirty buffers before a rebuild.
    void saveRequested();
    void statusMessage(const QString &text);
    /// While a rebuild runs: 0–100, or -1 when there is nothing to measure yet.
    void rebuildProgress(int percent, const QString &text);
    /// A check finding was double-clicked.
    void openFileRequested(const QString &absPath, int line);

private:
    QWidget *buildRebuildGroup();
    QWidget *buildCheckGroup();
    QWidget *buildGenerationsGroup();
    QWidget *buildFlakeGroup();
    QWidget *buildCleanupGroup();

    void runRebuild();
    void runCheck();
    void runPreview();
    void runCompareGenerations();
    /// Parses what the check step that just ended printed.
    void finishCheckStep(int exitCode);
    SystemOps::RemoteTarget remoteTarget() const;
    void loadRemoteTarget();
    void saveRemoteTarget();
    void runRollback();
    void runDeleteGenerations();
    void runFlakeUpdate(bool selectedOnly);
    void runCleanup();
    void setControlsEnabled(bool enabled);
    void showRebuildProgress();
    QVector<int> selectedGenerations() const;

    AppContext m_ctx;

    QComboBox *m_hostBox = nullptr;
    QComboBox *m_actionBox = nullptr;
    QLineEdit *m_extraArgs = nullptr;
    QCheckBox *m_saveFirst = nullptr;
    QLineEdit *m_targetHost = nullptr;
    QLineEdit *m_buildHost = nullptr;
    QCheckBox *m_remoteSudo = nullptr;
    QLabel *m_remoteHint = nullptr;
    QPushButton *m_rebuildButton = nullptr;
    QProgressBar *m_rebuildBar = nullptr;
    QLabel *m_rebuildStatus = nullptr;
    RebuildProgress m_progress;
    bool m_rebuildRunning = false;

    QPushButton *m_checkButton = nullptr;
    QPushButton *m_previewButton = nullptr;
    QTreeWidget *m_problems = nullptr;
    QLabel *m_checkSummary = nullptr;
    bool m_checkRunning = false;
    QString m_checkTool;
    QString m_checkOutput;
    int m_checkIssueCount = 0;

    QTableWidget *m_generations = nullptr;
    QPushButton *m_compareButton = nullptr;
    QPushButton *m_rollbackButton = nullptr;
    QPushButton *m_deleteGenButton = nullptr;

    QTableWidget *m_inputs = nullptr;
    QCheckBox *m_flakeAsRoot = nullptr;
    QPushButton *m_updateAll = nullptr;
    QPushButton *m_updateSelected = nullptr;

    QCheckBox *m_cleanSystemGenerations = nullptr;
    QCheckBox *m_cleanUserProfiles = nullptr;
    QCheckBox *m_cleanCollectGarbage = nullptr;
    QCheckBox *m_cleanOptimise = nullptr;
    QCheckBox *m_cleanDryRun = nullptr;
    QSpinBox *m_cleanDays = nullptr;
    QPushButton *m_cleanupButton = nullptr;
    QLabel *m_storeSize = nullptr;
};

} // namespace nixm
