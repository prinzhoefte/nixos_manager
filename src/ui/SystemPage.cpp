#include "SystemPage.h"

#include "Theme.h"
#include "core/CommandRunner.h"
#include "core/ConfigProject.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QFormLayout>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace nixm {

SystemPage::SystemPage(const AppContext &ctx, QWidget *parent)
    : QWidget(parent)
    , m_ctx(ctx)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 8, 8, 8);

    layout->addWidget(buildRebuildGroup());
    layout->addWidget(buildCheckGroup());
    layout->addWidget(buildGenerationsGroup());
    layout->addWidget(buildFlakeGroup());
    layout->addWidget(buildCleanupGroup());
    layout->addStretch(1);

    scroll->setWidget(content);
    root->addWidget(scroll);

    connect(m_ctx.runner, &CommandRunner::runningChanged, this,
        [this](bool running) { setControlsEnabled(!running); });
    connect(m_ctx.runner, &CommandRunner::output, this, [this](const QString &chunk) {
        if (m_rebuildRunning && m_progress.feed(chunk))
            showRebuildProgress();
        if (m_checkRunning)
            m_checkOutput += chunk;
    });
    connect(m_ctx.runner, &CommandRunner::stepStarted, this, [this](const QString &label) {
        if (!m_checkRunning)
            return;
        m_checkTool = label.section(QLatin1Char(' '), 0, 0);
        m_checkOutput.clear();
    });
    connect(m_ctx.runner, &CommandRunner::stepFinished, this, [this](const QString &, int code) {
        if (m_checkRunning)
            finishCheckStep(code);
    });
    connect(m_ctx.runner, &CommandRunner::batchFinished, this, [this](bool ok) {
        if (m_rebuildRunning) {
            m_rebuildRunning = false;
            m_rebuildBar->setRange(0, 100);
            m_rebuildBar->setValue(ok ? 100 : m_rebuildBar->value());
            m_rebuildStatus->setText(ok ? tr("Rebuild finished.")
                                        : tr("Rebuild did not finish — see the command output."));
            emit rebuildProgress(ok ? 100 : -1, m_rebuildStatus->text());
        }
        if (m_checkRunning) {
            m_checkRunning = false;
            m_checkSummary->setText(m_checkIssueCount == 0
                    ? tr("No problems found.")
                    : tr("%n problem(s) found — double-click one to open it in the editor.",
                          nullptr, m_checkIssueCount));
        }
        if (ok)
            refreshGenerations();
    });
}

QWidget *SystemPage::buildRebuildGroup()
{
    auto *group = new QGroupBox(tr("Rebuild"), this);
    auto *layout = new QVBoxLayout(group);
    auto *form = new QFormLayout;

    m_hostBox = new QComboBox(group);
    form->addRow(tr("Host:"), m_hostBox);

    m_actionBox = new QComboBox(group);
    for (auto action : SystemOps::allRebuildActions()) {
        m_actionBox->addItem(SystemOps::rebuildActionName(action), int(action));
    }
    m_actionBox->setCurrentIndex(m_actionBox->findText(QStringLiteral("boot")));
    form->addRow(tr("Action:"), m_actionBox);

    m_extraArgs = new QLineEdit(group);
    m_extraArgs->setPlaceholderText(QStringLiteral("--show-trace  --option substituters …"));
    form->addRow(tr("Extra arguments:"), m_extraArgs);

    // Deploying to another machine: remembered per host.
    m_targetHost = new QLineEdit(group);
    m_targetHost->setPlaceholderText(tr("this machine — or user@host to deploy over SSH"));
    m_targetHost->setClearButtonEnabled(true);
    form->addRow(tr("Deploy to:"), m_targetHost);
    m_buildHost = new QLineEdit(group);
    m_buildHost->setPlaceholderText(tr("this machine — or user@host to build there"));
    m_buildHost->setClearButtonEnabled(true);
    form->addRow(tr("Build on:"), m_buildHost);
    m_remoteSudo = new QCheckBox(tr("Use sudo on the target (--use-remote-sudo)"), group);
    m_remoteSudo->setToolTip(tr("For a target user other than root. It needs passwordless sudo "
                                "there, since there is no terminal to type a password into."));
    form->addRow(QString(), m_remoteSudo);

    for (QWidget *w : { static_cast<QWidget *>(m_hostBox), static_cast<QWidget *>(m_actionBox),
             static_cast<QWidget *>(m_extraArgs), static_cast<QWidget *>(m_targetHost),
             static_cast<QWidget *>(m_buildHost) })
        w->setMaximumWidth(480);
    layout->addLayout(form);

    m_remoteHint = new QLabel(group);
    m_remoteHint->setWordWrap(true);
    m_remoteHint->setEnabled(false);
    layout->addWidget(m_remoteHint);
    auto updateRemote = [this] {
        const QString target = m_targetHost->text().trimmed();
        m_remoteSudo->setEnabled(!target.isEmpty());
        m_remoteHint->setVisible(!target.isEmpty());
        m_remoteHint->setText(tr("Activates on %1 over SSH, so nothing runs as root here. SSH "
                                 "must log in without a password prompt (a key or an agent).")
                                  .arg(target.toHtmlEscaped()));
    };
    connect(m_targetHost, &QLineEdit::textChanged, this, updateRemote);
    connect(m_hostBox, &QComboBox::currentTextChanged, this, [this] { loadRemoteTarget(); });
    updateRemote();

    m_saveFirst = new QCheckBox(tr("Save modified files before rebuilding"), group);
    m_saveFirst->setChecked(true);
    layout->addWidget(m_saveFirst);

    // Explains the action that is picked, rather than all six at once.
    auto *hint = new QLabel(group);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    layout->addWidget(hint);
    auto describe = [this, hint] {
        switch (SystemOps::RebuildAction(m_actionBox->currentData().toInt())) {
        case SystemOps::RebuildAction::Switch:
            hint->setText(tr("Builds the system, activates it now and makes it the boot default."));
            break;
        case SystemOps::RebuildAction::Boot:
            hint->setText(tr("Builds the system and makes it the boot default; it takes effect "
                             "after the next reboot."));
            break;
        case SystemOps::RebuildAction::Test:
            hint->setText(tr("Builds and activates the system now without touching the "
                             "bootloader, so a reboot returns to the previous generation."));
            break;
        case SystemOps::RebuildAction::DryBuild:
            hint->setText(tr("Only evaluates and shows what would be built or downloaded."));
            break;
        case SystemOps::RebuildAction::DryActivate:
            hint->setText(tr("Builds the system and shows what activating it would change, "
                             "without changing anything."));
            break;
        case SystemOps::RebuildAction::Build:
            hint->setText(tr("Builds the system into ./result without activating it."));
            break;
        }
    };
    connect(m_actionBox, &QComboBox::currentIndexChanged, this, describe);
    describe();

    auto *row = new QHBoxLayout;
    m_rebuildButton = new QPushButton(tr("Run rebuild"), group);
    m_rebuildButton->setIcon(Theme::icon(QStringLiteral("run"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_rebuildButton);
    connect(m_rebuildButton, &QPushButton::clicked, this, &SystemPage::runRebuild);
    row->addWidget(m_rebuildButton, 0, Qt::AlignLeft);

    // Hidden until the first rebuild; afterwards it keeps showing how the
    // last one ended.
    m_rebuildBar = new QProgressBar(group);
    m_rebuildBar->setRange(0, 100);
    m_rebuildBar->setTextVisible(true);
    m_rebuildBar->setMinimumWidth(220);
    m_rebuildBar->setVisible(false);
    row->addWidget(m_rebuildBar, 1);
    layout->addLayout(row);

    m_rebuildStatus = new QLabel(group);
    m_rebuildStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_rebuildStatus->setVisible(false);
    layout->addWidget(m_rebuildStatus);

    return group;
}

void SystemPage::showRebuildProgress()
{
    const int percent = m_progress.percent();
    if (percent < 0) {
        m_rebuildBar->setRange(0, 0);   // busy indicator
    } else {
        m_rebuildBar->setRange(0, 100);
        m_rebuildBar->setValue(percent);
    }
    m_rebuildStatus->setText(m_progress.description());
    emit rebuildProgress(percent, m_progress.description());
}

QWidget *SystemPage::buildCheckGroup()
{
    auto *group = new QGroupBox(tr("Check and preview"), this);
    auto *layout = new QVBoxLayout(group);

    auto *hint = new QLabel(tr("<b>Check</b> evaluates every host without building it and runs "
                               "statix, deadnix and nixfmt over the tree. <b>Preview</b> builds "
                               "the host picked above and lists the packages that would change "
                               "against the running system — nothing is activated."),
        group);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    layout->addWidget(hint);

    auto *row = new QHBoxLayout;
    m_checkButton = new QPushButton(tr("Check configuration"), group);
    m_checkButton->setIcon(Theme::icon(QStringLiteral("check")));
    connect(m_checkButton, &QPushButton::clicked, this, &SystemPage::runCheck);
    row->addWidget(m_checkButton);
    m_previewButton = new QPushButton(tr("Preview changes"), group);
    m_previewButton->setIcon(Theme::icon(QStringLiteral("compare")));
    connect(m_previewButton, &QPushButton::clicked, this, &SystemPage::runPreview);
    row->addWidget(m_previewButton);
    m_checkSummary = new QLabel(group);
    row->addWidget(m_checkSummary, 1);
    layout->addLayout(row);

    m_problems = new QTreeWidget(group);
    m_problems->setHeaderLabels({ tr("Where"), tr("Problem"), tr("Tool") });
    m_problems->setRootIsDecorated(false);
    m_problems->setAlternatingRowColors(true);
    m_problems->header()->setStretchLastSection(false);
    m_problems->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_problems->header()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_problems->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_problems->setMinimumHeight(140);
    m_problems->setVisible(false);
    connect(m_problems, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *item) {
        const QString path = item->data(0, Qt::UserRole).toString();
        if (!path.isEmpty())
            emit openFileRequested(path, item->data(0, Qt::UserRole + 1).toInt());
    });
    layout->addWidget(m_problems);
    return group;
}

QWidget *SystemPage::buildGenerationsGroup()
{
    auto *group = new QGroupBox(tr("System generations"), this);
    auto *layout = new QVBoxLayout(group);

    m_generations = new QTableWidget(group);
    m_generations->setColumnCount(4);
    m_generations->setHorizontalHeaderLabels(
        { tr("Generation"), tr("Built"), tr("NixOS version"), tr("Kernel") });
    m_generations->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_generations->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_generations->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_generations->verticalHeader()->setVisible(false);
    m_generations->horizontalHeader()->setStretchLastSection(true);
    m_generations->setAlternatingRowColors(true);
    m_generations->setMinimumHeight(180);
    layout->addWidget(m_generations);

    auto *row = new QHBoxLayout;
    auto *refreshButton = new QPushButton(tr("Refresh"), group);
    refreshButton->setIcon(Theme::icon(QStringLiteral("reload")));
    connect(refreshButton, &QPushButton::clicked, this, &SystemPage::refreshGenerations);
    row->addWidget(refreshButton);

    m_compareButton = new QPushButton(tr("Compare"), group);
    m_compareButton->setIcon(Theme::icon(QStringLiteral("compare")));
    m_compareButton->setToolTip(tr("One generation selected: what changed between it and the "
                                   "running system. Two selected: what changed between them."));
    connect(m_compareButton, &QPushButton::clicked, this, &SystemPage::runCompareGenerations);
    row->addWidget(m_compareButton);

    m_rollbackButton = new QPushButton(tr("Roll back to selected"), group);
    connect(m_rollbackButton, &QPushButton::clicked, this, &SystemPage::runRollback);
    row->addWidget(m_rollbackButton);

    m_deleteGenButton = new QPushButton(tr("Delete selected"), group);
    m_deleteGenButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_deleteGenButton->setProperty("danger", true);
    connect(m_deleteGenButton, &QPushButton::clicked, this, &SystemPage::runDeleteGenerations);
    row->addWidget(m_deleteGenButton);
    row->addStretch(1);
    layout->addLayout(row);

    return group;
}

QWidget *SystemPage::buildFlakeGroup()
{
    auto *group = new QGroupBox(tr("Flake inputs"), this);
    auto *layout = new QVBoxLayout(group);

    m_inputs = new QTableWidget(group);
    m_inputs->setColumnCount(4);
    m_inputs->setHorizontalHeaderLabels(
        { tr("Input"), tr("URL"), tr("Locked revision"), tr("Last modified") });
    m_inputs->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_inputs->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_inputs->verticalHeader()->setVisible(false);
    m_inputs->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_inputs->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_inputs->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_inputs->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_inputs->setAlternatingRowColors(true);
    m_inputs->setMaximumHeight(160);
    layout->addWidget(m_inputs);

    auto *row = new QHBoxLayout;
    m_updateAll = new QPushButton(tr("Update all inputs"), group);
    connect(m_updateAll, &QPushButton::clicked, this, [this] { runFlakeUpdate(false); });
    row->addWidget(m_updateAll);

    m_updateSelected = new QPushButton(tr("Update selected input"), group);
    connect(m_updateSelected, &QPushButton::clicked, this, [this] { runFlakeUpdate(true); });
    row->addWidget(m_updateSelected);

    m_flakeAsRoot = new QCheckBox(tr("Run as root"), group);
    m_flakeAsRoot->setToolTip(
        tr("Needed when the configuration lives somewhere only root can write, such as "
           "/etc/nixos."));
    row->addWidget(m_flakeAsRoot);
    row->addStretch(1);
    layout->addLayout(row);

    return group;
}

QWidget *SystemPage::buildCleanupGroup()
{
    auto *group = new QGroupBox(tr("Cleanup"), this);
    auto *layout = new QVBoxLayout(group);

    auto *hint = new QLabel(
        tr("Frees disk space by dropping old generations and collecting store garbage — the same "
           "thing as running <code>nix-env --delete-generations old &amp;&amp; "
           "nix-collect-garbage -d</code> by hand."),
        group);
    hint->setWordWrap(true);
    hint->setEnabled(false);
    layout->addWidget(hint);

    m_cleanSystemGenerations
        = new QCheckBox(tr("Delete old system generations"), group);
    m_cleanSystemGenerations->setChecked(true);
    layout->addWidget(m_cleanSystemGenerations);

    m_cleanUserProfiles = new QCheckBox(tr("Delete old user profile generations"), group);
    m_cleanUserProfiles->setChecked(true);
    layout->addWidget(m_cleanUserProfiles);

    m_cleanCollectGarbage
        = new QCheckBox(tr("Collect garbage (delete unreachable store paths)"), group);
    m_cleanCollectGarbage->setChecked(true);
    layout->addWidget(m_cleanCollectGarbage);

    m_cleanOptimise = new QCheckBox(tr("Optimise the store (hard-link identical files)"), group);
    layout->addWidget(m_cleanOptimise);

    auto *daysRow = new QHBoxLayout;
    daysRow->addWidget(new QLabel(tr("Keep generations newer than:"), group));
    m_cleanDays = new QSpinBox(group);
    m_cleanDays->setRange(0, 365);
    m_cleanDays->setValue(7);
    m_cleanDays->setSuffix(tr(" days"));
    m_cleanDays->setSpecialValueText(tr("keep only the current one"));
    daysRow->addWidget(m_cleanDays);
    daysRow->addStretch(1);
    layout->addLayout(daysRow);

    m_cleanDryRun = new QCheckBox(tr("Dry run — show what would be deleted"), group);
    m_cleanDryRun->setChecked(true);
    layout->addWidget(m_cleanDryRun);

    auto *row = new QHBoxLayout;
    m_cleanupButton = new QPushButton(tr("Run cleanup"), group);
    m_cleanupButton->setIcon(Theme::icon(QStringLiteral("broom"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_cleanupButton);
    connect(m_cleanupButton, &QPushButton::clicked, this, &SystemPage::runCleanup);
    row->addWidget(m_cleanupButton);

    m_storeSize = new QLabel(group);
    row->addWidget(m_storeSize);

    auto *measure = new QPushButton(tr("Measure /nix/store"), group);
    connect(measure, &QPushButton::clicked, this, [this] {
        QGuiApplication::setOverrideCursor(Qt::WaitCursor);
        const QString size = SystemOps::storeSize();
        QGuiApplication::restoreOverrideCursor();
        m_storeSize->setText(size.isEmpty() ? tr("(unavailable)")
                                            : tr("/nix/store is %1").arg(size));
    });
    row->addWidget(measure);
    row->addStretch(1);
    layout->addLayout(row);

    return group;
}

void SystemPage::refresh()
{
    const QString previous = m_hostBox->currentText();
    m_hostBox->clear();
    if (m_ctx.project && m_ctx.project->isOpen()) {
        for (const HostInfo &h : m_ctx.project->hosts())
            m_hostBox->addItem(h.name);
        const int index = m_hostBox->findText(previous);
        if (index >= 0)
            m_hostBox->setCurrentIndex(index);
        m_flakeAsRoot->setChecked(!m_ctx.project->isWritable());

        const bool isFlake = m_ctx.project->kind() == ConfigProject::Flake;
        m_updateAll->setEnabled(isFlake);
        m_updateSelected->setEnabled(isFlake);
        m_inputs->setEnabled(isFlake);
        m_hostBox->setEnabled(isFlake);
    }
    refreshFlakeInputs();
    refreshGenerations();
}

void SystemPage::refreshGenerations()
{
    QString diagnostic;
    const auto generations = SystemOps::listGenerations(&diagnostic);
    m_generations->clearSpans();
    m_generations->setRowCount(generations.size());
    for (int row = 0; row < generations.size(); ++row) {
        const Generation &g = generations.at(row);
        auto *number = new QTableWidgetItem(
            g.current ? tr("%1  (current)").arg(g.number) : QString::number(g.number));
        number->setData(Qt::UserRole, g.number);
        if (g.current) {
            QFont f = number->font();
            f.setBold(true);
            number->setFont(f);
            number->setIcon(Theme::dot(Theme::colors().amber));
        }
        m_generations->setItem(row, 0, number);
        m_generations->setItem(row, 1, new QTableWidgetItem(g.date));
        m_generations->setItem(row, 2, new QTableWidgetItem(g.nixosVersion));
        m_generations->setItem(row, 3, new QTableWidgetItem(g.kernel));
    }
    const bool any = !generations.isEmpty();
    if (any)
        m_generations->resizeColumnsToContents();
    m_rollbackButton->setEnabled(any);
    m_deleteGenButton->setEnabled(any);
    if (!any) {
        m_generations->setRowCount(1);
        auto *item = new QTableWidgetItem(diagnostic.isEmpty()
                ? tr("No system generations found.")
                : tr("No system generations found — %1").arg(diagnostic));
        item->setFlags(Qt::NoItemFlags);
        item->setToolTip(item->text());
        m_generations->setItem(0, 0, item);
        m_generations->setSpan(0, 0, 1, 4);
    }
}

void SystemPage::refreshFlakeInputs()
{
    m_inputs->setRowCount(0);
    if (!m_ctx.project || m_ctx.project->kind() != ConfigProject::Flake)
        return;

    const auto locked = SystemOps::lockedInputs(m_ctx.project->root());
    const auto inputs = m_ctx.project->flakeInputs();
    m_inputs->setRowCount(inputs.size());
    for (int row = 0; row < inputs.size(); ++row) {
        const FlakeInput &in = inputs.at(row);
        m_inputs->setItem(row, 0, new QTableWidgetItem(in.name));
        m_inputs->setItem(row, 1, new QTableWidgetItem(in.url));
        const auto lock = locked.value(in.name);
        m_inputs->setItem(row, 2, new QTableWidgetItem(lock.first));
        m_inputs->setItem(row, 3, new QTableWidgetItem(lock.second));
    }

}

void SystemPage::startRebuildFor(const QString &host)
{
    const int index = m_hostBox->findText(host);
    if (index >= 0)
        m_hostBox->setCurrentIndex(index);
}

void SystemPage::setControlsEnabled(bool enabled)
{
    m_rebuildButton->setEnabled(enabled);
    m_checkButton->setEnabled(enabled);
    m_previewButton->setEnabled(enabled);
    m_compareButton->setEnabled(enabled);
    m_rollbackButton->setEnabled(enabled);
    m_deleteGenButton->setEnabled(enabled);
    m_updateAll->setEnabled(enabled && m_ctx.project
        && m_ctx.project->kind() == ConfigProject::Flake);
    m_updateSelected->setEnabled(enabled && m_ctx.project
        && m_ctx.project->kind() == ConfigProject::Flake);
    m_cleanupButton->setEnabled(enabled);
}

void SystemPage::runRebuild()
{
    if (!m_ctx.project || !m_ctx.project->isOpen())
        return;

    if (m_saveFirst->isChecked() && m_ctx.project->hasUnsavedChanges())
        emit saveRequested();

    const auto action
        = SystemOps::RebuildAction(m_actionBox->currentData().toInt());
    const QStringList extra = m_extraArgs->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const bool isFlake = m_ctx.project->kind() == ConfigProject::Flake;

    const SystemOps::RemoteTarget remote = remoteTarget();
    saveRemoteTarget();
    const auto step = SystemOps::rebuild(action, m_ctx.project->root(),
        isFlake ? m_hostBox->currentText() : QString(), isFlake, extra, remote);

    if (SystemOps::rebuildNeedsRoot(action) && !remote.targetHost.isEmpty()) {
        const auto answer = QMessageBox::question(this, tr("Deploy"),
            tr("Deploy to %1 now?\n\n%2")
                .arg(remote.targetHost, m_ctx.runner->commandLine(step)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return;
    } else if (SystemOps::rebuildNeedsRoot(action)) {
        const auto answer = QMessageBox::question(this, tr("Rebuild"),
            tr("Run this now?\n\n%1\n\nYou will be asked for your password.")
                .arg(m_ctx.runner->commandLine(step)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return;
    }

    if (!m_ctx.runner->run(step))
        return;

    m_progress.reset();
    m_rebuildRunning = true;
    m_rebuildBar->setVisible(true);
    m_rebuildStatus->setVisible(true);
    showRebuildProgress();
}

QVector<int> SystemPage::selectedGenerations() const
{
    QVector<int> out;
    const auto rows = m_generations->selectionModel()->selectedRows();
    for (const QModelIndex &index : rows) {
        auto *item = m_generations->item(index.row(), 0);
        if (!item)
            continue;
        const int number = item->data(Qt::UserRole).toInt();
        if (number > 0)
            out.push_back(number);
    }
    return out;
}

SystemOps::RemoteTarget SystemPage::remoteTarget() const
{
    SystemOps::RemoteTarget remote;
    remote.targetHost = m_targetHost->text().trimmed();
    remote.buildHost = m_buildHost->text().trimmed();
    remote.useRemoteSudo = m_remoteSudo->isChecked();
    return remote;
}

void SystemPage::loadRemoteTarget()
{
    const QString key = QStringLiteral("deploy/%1/").arg(m_hostBox->currentText());
    QSettings settings;
    m_targetHost->setText(settings.value(key + QStringLiteral("target")).toString());
    m_buildHost->setText(settings.value(key + QStringLiteral("buildHost")).toString());
    m_remoteSudo->setChecked(settings.value(key + QStringLiteral("remoteSudo"), false).toBool());
}

void SystemPage::saveRemoteTarget()
{
    const QString key = QStringLiteral("deploy/%1/").arg(m_hostBox->currentText());
    QSettings settings;
    settings.setValue(key + QStringLiteral("target"), m_targetHost->text().trimmed());
    settings.setValue(key + QStringLiteral("buildHost"), m_buildHost->text().trimmed());
    settings.setValue(key + QStringLiteral("remoteSudo"), m_remoteSudo->isChecked());
}

void SystemPage::runCheck()
{
    if (!m_ctx.project || !m_ctx.project->isOpen())
        return;
    if (m_ctx.project->hasUnsavedChanges())
        emit saveRequested();

    const QString root = m_ctx.project->root();
    QVector<QPair<QString, QString>> hosts;
    for (const HostInfo &h : m_ctx.project->hosts())
        hosts << qMakePair(h.name, h.entryFile);

    // Every .nix file in the tree, skipping hidden directories and build links.
    QStringList files;
    QDirIterator it(root, { QStringLiteral("*.nix") }, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString rel = QDir(root).relativeFilePath(path);
        if (rel.startsWith(QLatin1Char('.')) || rel.contains(QLatin1String("/."))
            || rel.startsWith(QLatin1String("result")))
            continue;
        files << rel;
    }

    const auto steps = SystemOps::checkConfiguration(root,
        m_ctx.project->kind() == ConfigProject::Flake, hosts, files);
    m_problems->clear();
    m_checkIssueCount = 0;
    m_checkRunning = true;
    if (!m_ctx.runner->run(steps)) {
        m_checkRunning = false;
        return;
    }
    m_problems->setVisible(true);
    m_checkSummary->setText(tr("Checking…"));
}

void SystemPage::finishCheckStep(int exitCode)
{
    const ThemeColors &c = Theme::colors();
    const QString root = m_ctx.project->root();
    auto issues = SystemOps::parseCheckOutput(m_checkTool, m_checkOutput, root);

    // A linter that failed without saying what it found could not run at all,
    // e.g. `nix run` without network access.
    if (issues.isEmpty() && exitCode != 0 && m_checkTool != QLatin1String("eval")) {
        SystemOps::CheckIssue i;
        i.tool = m_checkTool;
        i.severity = SystemOps::CheckIssue::Warning;
        i.message = tr("%1 could not run — see the command output.").arg(m_checkTool);
        issues << i;
    }

    for (const auto &issue : std::as_const(issues)) {
        auto *item = new QTreeWidgetItem(m_problems);
        QString where = issue.file.isEmpty() ? tr("(configuration)")
                                             : QDir(root).relativeFilePath(issue.file);
        if (issue.line > 0)
            where += QStringLiteral(":%1").arg(issue.line);
        item->setText(0, where);
        item->setText(1, issue.message);
        item->setToolTip(1, issue.message);
        item->setText(2, issue.tool);
        item->setData(0, Qt::UserRole, issue.file);
        item->setData(0, Qt::UserRole + 1, issue.line);
        const QColor colour = issue.severity == SystemOps::CheckIssue::Error ? c.danger
            : issue.severity == SystemOps::CheckIssue::Warning              ? c.amber
                                                                           : c.accent;
        item->setIcon(0, Theme::dot(colour));
        ++m_checkIssueCount;
    }
    m_checkOutput.clear();
}

void SystemPage::runPreview()
{
    if (!m_ctx.project || !m_ctx.project->isOpen())
        return;
    if (m_saveFirst->isChecked() && m_ctx.project->hasUnsavedChanges())
        emit saveRequested();

    // The result link lives in the cache rather than the configuration tree,
    // and is replaced by the next preview.
    const QString outDir
        = QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/preview");
    QDir().mkpath(outDir);

    const bool isFlake = m_ctx.project->kind() == ConfigProject::Flake;
    const QStringList extra = m_extraArgs->text().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (m_ctx.runner->run(SystemOps::previewRebuild(m_ctx.project->root(),
            isFlake ? m_hostBox->currentText() : QString(), isFlake, extra, outDir)))
        emit statusMessage(tr("Building to compare with the running system…"));
}

void SystemPage::runCompareGenerations()
{
    QVector<int> selected = selectedGenerations();
    std::sort(selected.begin(), selected.end());
    if (selected.isEmpty() || selected.size() > 2) {
        QMessageBox::information(this, tr("Compare generations"),
            tr("Select one generation to compare with the running system, or two to compare "
               "with each other."));
        return;
    }
    const QString from = SystemOps::generationPath(selected.first());
    const QString to = selected.size() == 2 ? SystemOps::generationPath(selected.last())
                                            : QString::fromLatin1(SystemOps::kCurrentSystem);
    m_ctx.runner->run(SystemOps::diffClosures(from, to));
}

void SystemPage::runRollback()
{
    const auto selected = selectedGenerations();
    if (selected.size() != 1) {
        QMessageBox::information(this, tr("Roll back"),
            tr("Select exactly one generation to roll back to."));
        return;
    }

    const int generation = selected.first();
    const auto answer = QMessageBox::question(this, tr("Roll back"),
        tr("Switch the running system to generation %1?\n\nThis activates the old configuration "
           "immediately and makes it the default at next boot.")
            .arg(generation),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    m_ctx.runner->run(SystemOps::rollbackTo(generation));
}

void SystemPage::runDeleteGenerations()
{
    const auto selected = selectedGenerations();
    if (selected.isEmpty())
        return;

    QStringList numbers;
    for (int g : selected)
        numbers << QString::number(g);

    const auto answer = QMessageBox::question(this, tr("Delete generations"),
        tr("Permanently delete generation(s) %1?\n\nThe store paths are only freed once you also "
           "collect garbage.")
            .arg(numbers.join(QStringLiteral(", "))),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    m_ctx.runner->run(SystemOps::deleteGenerations(selected));
}

void SystemPage::runFlakeUpdate(bool selectedOnly)
{
    if (!m_ctx.project || m_ctx.project->kind() != ConfigProject::Flake)
        return;

    const bool asRoot = m_flakeAsRoot->isChecked();
    if (!selectedOnly) {
        m_ctx.runner->run(SystemOps::flakeUpdateAll(m_ctx.project->root(), asRoot));
        return;
    }

    const auto rows = m_inputs->selectionModel()->selectedRows();
    if (rows.isEmpty()) {
        QMessageBox::information(this, tr("Update input"), tr("Select an input first."));
        return;
    }
    QVector<CommandRunner::Step> steps;
    for (const QModelIndex &index : rows) {
        auto *item = m_inputs->item(index.row(), 0);
        if (item)
            steps << SystemOps::flakeUpdateInput(m_ctx.project->root(), item->text(), asRoot);
    }
    m_ctx.runner->run(steps);
}

void SystemPage::runCleanup()
{
    SystemOps::CleanupOptions opts;
    opts.deleteSystemGenerations = m_cleanSystemGenerations->isChecked();
    opts.userProfiles = m_cleanUserProfiles->isChecked();
    opts.collectGarbage = m_cleanCollectGarbage->isChecked();
    opts.optimiseStore = m_cleanOptimise->isChecked();
    opts.olderThanDays = m_cleanDays->value();
    opts.dryRun = m_cleanDryRun->isChecked();

    const auto steps = SystemOps::cleanup(opts);
    if (steps.isEmpty()) {
        QMessageBox::information(this, tr("Cleanup"), tr("Nothing selected."));
        return;
    }

    if (!opts.dryRun) {
        QStringList lines;
        for (const auto &step : steps)
            lines << QStringLiteral("  ") + m_ctx.runner->commandLine(step);
        const auto answer = QMessageBox::question(this, tr("Cleanup"),
            tr("This will run:\n\n%1\n\nDeleted generations cannot be recovered. Continue?")
                .arg(lines.join(QLatin1Char('\n'))),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
    }

    m_ctx.runner->run(steps);
}

void SystemPage::applyTheme()
{
    const ThemeColors &c = Theme::colors();
    m_rebuildButton->setIcon(Theme::icon(QStringLiteral("run"), c.textOnBrand));
    m_cleanupButton->setIcon(Theme::icon(QStringLiteral("broom"), c.textOnBrand));
    m_deleteGenButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_checkButton->setIcon(Theme::icon(QStringLiteral("check")));
    m_previewButton->setIcon(Theme::icon(QStringLiteral("compare")));
    m_compareButton->setIcon(Theme::icon(QStringLiteral("compare")));
    Theme::makePrimary(m_rebuildButton);
    Theme::makePrimary(m_cleanupButton);
    refreshGenerations();
}

} // namespace nixm
