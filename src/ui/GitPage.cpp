#include "GitPage.h"

#include "Theme.h"
#include "core/CommandRunner.h"
#include "core/ConfigProject.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace nixm {
namespace {

constexpr int kRolePath = Qt::UserRole + 1;
constexpr int kRoleStaged = Qt::UserRole + 2;
constexpr int kRoleIndex = Qt::UserRole + 3;
constexpr int kRoleStatus = Qt::UserRole + 4;

/// Fills a read-only view with a unified diff and colours the +/- lines. The
/// panes are small, so doing it by hand beats pulling in a highlighter.
void showDiffText(QPlainTextEdit *view, const QString &text)
{
    view->setPlainText(text);

    const ThemeColors &c = Theme::colors();
    // A conflicted file shows as a combined diff with one marker column per
    // side (" +", "+ ", "++"); fold those to one so the colours still apply.
    const bool combined = text.startsWith(QLatin1String("diff --cc"));
    QTextCursor cursor(view->document());
    for (QTextBlock block = view->document()->begin(); block.isValid(); block = block.next()) {
        QString line = block.text();
        if (combined && line.size() >= 2 && !line.startsWith(QLatin1String("@@"))
            && !line.startsWith(QLatin1String("+++")) && !line.startsWith(QLatin1String("---"))) {
            const QString markers = line.left(2);
            const QString rest = line.mid(2);
            if (rest.startsWith(QLatin1String("<<<<<<<")) || rest.startsWith(QLatin1String("======="))
                || rest.startsWith(QLatin1String(">>>>>>>")))
                line = rest;
            else if (markers.contains(QLatin1Char('-')))
                line = QLatin1Char('-') + rest;
            else if (markers.contains(QLatin1Char('+')))
                line = QLatin1Char('+') + rest;
        }
        QTextCharFormat format;
        if (line.startsWith(QLatin1String("+++")) || line.startsWith(QLatin1String("---"))
            || line.startsWith(QLatin1String("diff ")) || line.startsWith(QLatin1String("index "))
            || line.startsWith(QLatin1String("similarity "))
            || line.startsWith(QLatin1String("rename "))) {
            format.setForeground(c.textMuted);
        } else if (line.startsWith(QLatin1String("@@"))) {
            format.setForeground(c.accent);
        } else if (line.startsWith(QLatin1String("<<<<<<<"))
            || line.startsWith(QLatin1String("=======")) || line.startsWith(QLatin1String(">>>>>>>"))) {
            format.setForeground(c.amber);
            format.setFontWeight(QFont::Bold);
        } else if (line.startsWith(QLatin1Char('+'))) {
            format.setForeground(c.success);
        } else if (line.startsWith(QLatin1Char('-'))) {
            format.setForeground(c.danger);
        } else {
            continue;
        }
        cursor.setPosition(block.position());
        cursor.setPosition(block.position() + block.length() - 1, QTextCursor::KeepAnchor);
        cursor.setCharFormat(format);
    }
    view->moveCursor(QTextCursor::Start);
}

QPlainTextEdit *makeDiffView(QWidget *parent, const QString &placeholder)
{
    auto *view = new QPlainTextEdit(parent);
    view->setReadOnly(true);
    view->setProperty("mono", true);
    view->setLineWrapMode(QPlainTextEdit::NoWrap);
    view->setPlaceholderText(placeholder);
    return view;
}

QString statusWord(QChar status)
{
    switch (status.toLatin1()) {
    case 'A':
        return QObject::tr("added");
    case 'D':
        return QObject::tr("deleted");
    case 'R':
        return QObject::tr("renamed");
    case 'C':
        return QObject::tr("copied");
    case 'T':
        return QObject::tr("type changed");
    default:
        return QObject::tr("modified");
    }
}

QColor statusColour(QChar status)
{
    const ThemeColors &c = Theme::colors();
    switch (status.toLatin1()) {
    case 'A':
        return c.success;
    case 'D':
        return c.danger;
    case 'R':
    case 'C':
        return c.accent;
    default:
        return c.amber;
    }
}

/// What the user calls the operation in a sentence: "merge", "revert", …
QString operationNoun(const QString &op)
{
    if (op == QLatin1String("merge"))
        return QObject::tr("merge");
    if (op == QLatin1String("revert"))
        return QObject::tr("revert");
    if (op == QLatin1String("cherry-pick"))
        return QObject::tr("cherry-pick");
    if (op == QLatin1String("rebase"))
        return QObject::tr("rebase");
    return op;
}

} // namespace

GitPage::GitPage(const AppContext &ctx, QWidget *parent)
    : QWidget(parent)
    , m_ctx(ctx)
{
    buildUi();
    connect(m_ctx.runner, &CommandRunner::runningChanged, this, [this] { updateActions(); });
}

// ── Layout ───────────────────────────────────────────────────────────────────

void GitPage::buildUi()
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);

    m_stack = new QStackedWidget(this);
    root->addWidget(m_stack);

    // ── Page 0: a working repository ─────────────────────────────────────────
    auto *repoPage = new QWidget(m_stack);
    auto *repoLayout = new QVBoxLayout(repoPage);
    repoLayout->setContentsMargins(8, 8, 8, 8);
    repoLayout->addWidget(buildSummary());
    repoLayout->addWidget(buildOperationBanner());

    m_tabs = new QTabWidget(repoPage);
    m_tabs->setDocumentMode(true);
    m_changesTab = buildChangesTab();
    m_historyTab = buildHistoryTab();
    m_tabs->addTab(m_changesTab, Theme::icon(QStringLiteral("editor")), tr("Changes"));
    m_tabs->addTab(m_historyTab, Theme::icon(QStringLiteral("history")), tr("History"));
    m_tabs->addTab(buildBranchesTab(), Theme::icon(QStringLiteral("branch")), tr("Branches"));
    repoLayout->addWidget(m_tabs, 1);

    m_stack->addWidget(repoPage);

    // ── Page 1: no repository yet ────────────────────────────────────────────
    m_stack->addWidget(buildSetupPage());
}

QWidget *GitPage::buildSummary()
{
    auto *group = new QGroupBox(tr("Repository"), this);
    auto *layout = new QVBoxLayout(group);

    auto *row = new QHBoxLayout;
    m_branchLabel = new QLabel(group);
    m_branchLabel->setTextFormat(Qt::RichText);
    row->addWidget(m_branchLabel);
    row->addStretch(1);

    m_fetchButton = new QPushButton(tr("Fetch"), group);
    m_fetchButton->setIcon(Theme::icon(QStringLiteral("reload")));
    connect(m_fetchButton, &QPushButton::clicked, this, [this] {
        runSteps({ GitRepo::fetch(m_status.root) }, tr("Fetched from the remote."));
    });
    row->addWidget(m_fetchButton);

    m_pullButton = new QPushButton(tr("Pull"), group);
    m_pullButton->setIcon(Theme::icon(QStringLiteral("pull")));
    m_pullButton->setToolTip(tr("Fast-forwards when it can. If your branch and the remote have "
                                "both moved on, offers to merge them."));
    connect(m_pullButton, &QPushButton::clicked, this, &GitPage::pullNow);
    row->addWidget(m_pullButton);

    m_pushButton = new QPushButton(tr("Push"), group);
    m_pushButton->setIcon(Theme::icon(QStringLiteral("push"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_pushButton);
    connect(m_pushButton, &QPushButton::clicked, this, [this] {
        const bool needsUpstream = m_status.upstream.isEmpty();
        runSteps({ GitRepo::push(m_status.root, m_status.branch, needsUpstream) },
            tr("Pushed."));
    });
    row->addWidget(m_pushButton);
    layout->addLayout(row);

    m_remoteLabel = new QLabel(group);
    m_remoteLabel->setEnabled(false);
    m_remoteLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_remoteLabel);

    m_warning = new QLabel(group);
    m_warning->setWordWrap(true);
    m_warning->setTextFormat(Qt::RichText);
    m_warning->setVisible(false);
    m_warning->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(m_warning, &QLabel::linkActivated, this, &GitPage::askIdentity);
    layout->addWidget(m_warning);

    return group;
}

QWidget *GitPage::buildOperationBanner()
{
    m_banner = new QWidget(this);
    m_banner->setObjectName(QStringLiteral("gitOperationBanner"));
    m_banner->setAttribute(Qt::WA_StyledBackground, true);
    auto *layout = new QHBoxLayout(m_banner);
    layout->setContentsMargins(10, 6, 10, 6);

    m_bannerText = new QLabel(m_banner);
    m_bannerText->setTextFormat(Qt::RichText);
    m_bannerText->setWordWrap(true);
    layout->addWidget(m_bannerText, 1);

    m_finishButton = new QPushButton(m_banner);
    m_finishButton->setIcon(Theme::icon(QStringLiteral("commit"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_finishButton);
    connect(m_finishButton, &QPushButton::clicked, this, &GitPage::finishOperation);
    layout->addWidget(m_finishButton);

    m_abortButton = new QPushButton(m_banner);
    m_abortButton->setIcon(Theme::icon(QStringLiteral("cancel")));
    m_abortButton->setProperty("danger", true);
    connect(m_abortButton, &QPushButton::clicked, this, &GitPage::abortOperation);
    layout->addWidget(m_abortButton);

    m_banner->setVisible(false);
    return m_banner;
}

QWidget *GitPage::buildChangesTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 6, 0, 0);

    auto *splitter = new QSplitter(Qt::Horizontal, page);
    splitter->addWidget(buildChanges());

    auto *rightSide = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(rightSide);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(buildCommitBox());
    rightLayout->addStretch(1);
    splitter->addWidget(rightSide);
    splitter->setSizes({ 680, 400 });
    layout->addWidget(splitter, 1);
    return page;
}

QWidget *GitPage::buildChanges()
{
    auto *group = new QGroupBox(tr("Changes"), this);
    auto *layout = new QVBoxLayout(group);

    m_changes = new QTreeWidget(group);
    m_changes->setColumnCount(2);
    m_changes->setHeaderLabels({ tr("File"), tr("Status") });
    m_changes->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_changes->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    m_changes->header()->resizeSection(1, 190);
    m_changes->header()->setStretchLastSection(false);
    m_changes->setRootIsDecorated(false);
    m_changes->setAlternatingRowColors(true);
    m_changes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_changes->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_changes, &QTreeWidget::customContextMenuRequested, this, &GitPage::showChangesMenu);
    connect(m_changes, &QTreeWidget::currentItemChanged, this,
        [this](QTreeWidgetItem *item, QTreeWidgetItem *) {
            showDiffFor(item);
            updateActions();
        });
    connect(m_changes, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item, int) {
        const QString path = item->data(0, kRolePath).toString();
        if (path.isEmpty())
            return;
        const QString abs = absolutePath(path);
        if (QFileInfo(abs).isFile())
            emit openFileRequested(abs);
    });
    layout->addWidget(m_changes, 1);

    auto *buttons = new QHBoxLayout;
    m_stageButton = new QPushButton(tr("Stage"), group);
    m_stageButton->setIcon(Theme::icon(QStringLiteral("add")));
    connect(m_stageButton, &QPushButton::clicked, this, &GitPage::stageSelected);
    buttons->addWidget(m_stageButton);

    m_unstageButton = new QPushButton(tr("Unstage"), group);
    m_unstageButton->setIcon(Theme::icon(QStringLiteral("remove")));
    connect(m_unstageButton, &QPushButton::clicked, this, &GitPage::unstageSelected);
    buttons->addWidget(m_unstageButton);

    m_discardButton = new QPushButton(tr("Discard…"), group);
    m_discardButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_discardButton->setProperty("danger", true);
    m_discardButton->setToolTip(tr("Throw away the working-tree changes in the selected files."));
    connect(m_discardButton, &QPushButton::clicked, this, &GitPage::discardSelected);
    buttons->addWidget(m_discardButton);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    // Shown instead of nothing when the current file is in conflict.
    m_conflictRow = new QWidget(group);
    auto *conflict = new QHBoxLayout(m_conflictRow);
    conflict->setContentsMargins(0, 0, 0, 0);
    auto *conflictLabel = new QLabel(tr("Resolve:"), m_conflictRow);
    conflict->addWidget(conflictLabel);

    m_keepMineButton = new QPushButton(tr("Keep mine"), m_conflictRow);
    m_keepMineButton->setToolTip(
        tr("Use the version from your branch for the whole file and drop the incoming one."));
    connect(m_keepMineButton, &QPushButton::clicked, this,
        [this] { resolveCurrent(GitRepo::ConflictSide::Mine); });
    conflict->addWidget(m_keepMineButton);

    m_takeTheirsButton = new QPushButton(tr("Take theirs"), m_conflictRow);
    m_takeTheirsButton->setToolTip(
        tr("Use the incoming version for the whole file and drop yours."));
    connect(m_takeTheirsButton, &QPushButton::clicked, this,
        [this] { resolveCurrent(GitRepo::ConflictSide::Theirs); });
    conflict->addWidget(m_takeTheirsButton);

    auto *editButton = new QPushButton(tr("Edit by hand"), m_conflictRow);
    editButton->setIcon(Theme::icon(QStringLiteral("editor")));
    editButton->setToolTip(tr("Open the file, keep what you want between the <<<<<<< and "
                              ">>>>>>> markers, delete the markers, then mark it resolved."));
    connect(editButton, &QPushButton::clicked, this, [this] {
        if (const GitFileChange *c = currentChange())
            emit openFileRequested(absolutePath(c->path));
    });
    conflict->addWidget(editButton);

    m_resolvedButton = new QPushButton(tr("Mark resolved"), m_conflictRow);
    m_resolvedButton->setIcon(Theme::icon(QStringLiteral("add")));
    connect(m_resolvedButton, &QPushButton::clicked, this, &GitPage::markCurrentResolved);
    conflict->addWidget(m_resolvedButton);
    conflict->addStretch(1);
    m_conflictRow->setVisible(false);
    layout->addWidget(m_conflictRow);

    m_diff = makeDiffView(group, tr("Select a file to see what changed."));
    m_diff->setMinimumHeight(200);
    layout->addWidget(m_diff, 1);

    return group;
}

QWidget *GitPage::buildCommitBox()
{
    auto *group = new QGroupBox(tr("Commit"), this);
    auto *layout = new QVBoxLayout(group);

    m_message = new QPlainTextEdit(group);
    m_message->setPlaceholderText(
        tr("Describe the change — “Enable openssh on bedroom-pc”, “Bump nixpkgs”, …"));
    m_message->setMaximumHeight(90);
    layout->addWidget(m_message);

    m_stageAll = new QCheckBox(tr("Stage every change first"), group);
    m_stageAll->setChecked(true);
    m_stageAll->setToolTip(tr("Equivalent to git add -A before committing."));
    layout->addWidget(m_stageAll);

    m_amend = new QCheckBox(tr("Amend the previous commit"), group);
    layout->addWidget(m_amend);

    auto *row = new QHBoxLayout;
    m_commitButton = new QPushButton(tr("Commit"), group);
    m_commitButton->setIcon(Theme::icon(QStringLiteral("commit"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_commitButton);
    connect(m_commitButton, &QPushButton::clicked, this, &GitPage::commitNow);
    row->addWidget(m_commitButton);
    row->addStretch(1);

    m_undoButton = new QPushButton(tr("Undo last commit…"), group);
    m_undoButton->setIcon(Theme::icon(QStringLiteral("undo")));
    connect(m_undoButton, &QPushButton::clicked, this, &GitPage::undoLastCommit);
    row->addWidget(m_undoButton);
    layout->addLayout(row);

    return group;
}

QWidget *GitPage::buildHistoryTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 6, 0, 0);

    // "Showing the history of hosts/pc/default.nix  [Show every commit]"
    m_historyFilterBar = new QWidget(page);
    auto *filter = new QHBoxLayout(m_historyFilterBar);
    filter->setContentsMargins(0, 0, 0, 0);
    m_historyFilterLabel = new QLabel(m_historyFilterBar);
    m_historyFilterLabel->setTextFormat(Qt::RichText);
    filter->addWidget(m_historyFilterLabel, 1);
    auto *clearFilter = new QPushButton(tr("Show every commit"), m_historyFilterBar);
    clearFilter->setIcon(Theme::icon(QStringLiteral("cancel")));
    connect(clearFilter, &QPushButton::clicked, this, [this] {
        m_historyPath.clear();
        reloadHistory();
    });
    filter->addWidget(clearFilter);
    m_historyFilterBar->setVisible(false);
    layout->addWidget(m_historyFilterBar);

    auto *splitter = new QSplitter(Qt::Horizontal, page);

    // ── Left: the commits ────────────────────────────────────────────────────
    auto *left = new QWidget(splitter);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);

    m_history = new QTableWidget(left);
    m_history->setColumnCount(4);
    m_history->setHorizontalHeaderLabels({ tr("Commit"), tr("Date"), tr("Author"), tr("Subject") });
    m_history->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_history->setSelectionMode(QAbstractItemView::SingleSelection);
    m_history->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_history->verticalHeader()->setVisible(false);
    m_history->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_history->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_history->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_history->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    m_history->setAlternatingRowColors(true);
    m_history->setTextElideMode(Qt::ElideRight);
    m_history->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_history, &QTableWidget::customContextMenuRequested, this,
        &GitPage::showHistoryMenu);
    connect(m_history, &QTableWidget::currentCellChanged, this,
        [this](int row, int, int, int) {
            showCommit(row);
            updateActions();
        });
    leftLayout->addWidget(m_history, 1);

    auto *historyButtons = new QHBoxLayout;
    m_revertButton = new QPushButton(tr("Revert…"), left);
    m_revertButton->setIcon(Theme::icon(QStringLiteral("undo")));
    m_revertButton->setToolTip(tr("Add a new commit that cancels the selected one. Safe even "
                                  "after pushing: nothing in the history is rewritten."));
    connect(m_revertButton, &QPushButton::clicked, this, &GitPage::revertCurrent);
    historyButtons->addWidget(m_revertButton);

    m_branchHereButton = new QPushButton(tr("New branch here…"), left);
    m_branchHereButton->setIcon(Theme::icon(QStringLiteral("branch")));
    connect(m_branchHereButton, &QPushButton::clicked, this, [this] {
        if (const GitCommit *c = currentCommit())
            newBranch(c->hash);
    });
    historyButtons->addWidget(m_branchHereButton);
    historyButtons->addStretch(1);
    leftLayout->addLayout(historyButtons);
    splitter->addWidget(left);

    // ── Right: the selected commit ───────────────────────────────────────────
    auto *right = new QWidget(splitter);
    auto *rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);

    m_commitHeader = new QLabel(right);
    m_commitHeader->setTextFormat(Qt::RichText);
    m_commitHeader->setWordWrap(true);
    m_commitHeader->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_commitHeader->setText(tr("Select a commit to see what it changed."));
    rightLayout->addWidget(m_commitHeader);

    auto *compareRow = new QHBoxLayout;
    compareRow->addWidget(new QLabel(tr("Show:"), right));
    m_compareWithHead = new QRadioButton(right);
    m_compareWithHead->setChecked(true);
    m_compareWithHead->setToolTip(
        tr("How each file differs between this commit and the tip of your current branch — "
           "everything that has changed since."));
    m_compareCommit = new QRadioButton(tr("what this commit changed"), right);
    auto *group = new QButtonGroup(right);
    group->addButton(m_compareWithHead);
    group->addButton(m_compareCommit);
    connect(m_compareWithHead, &QRadioButton::toggled, this, [this] { showCommitFileDiff(); });
    compareRow->addWidget(m_compareWithHead);
    compareRow->addWidget(m_compareCommit);
    compareRow->addStretch(1);
    rightLayout->addLayout(compareRow);

    auto *detail = new QSplitter(Qt::Vertical, right);

    auto *filesBox = new QWidget(detail);
    auto *filesLayout = new QVBoxLayout(filesBox);
    filesLayout->setContentsMargins(0, 0, 0, 0);
    m_commitFiles = new QTreeWidget(filesBox);
    m_commitFiles->setColumnCount(2);
    m_commitFiles->setHeaderLabels({ tr("File"), tr("Change") });
    m_commitFiles->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_commitFiles->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_commitFiles->header()->setStretchLastSection(false);
    m_commitFiles->setRootIsDecorated(false);
    m_commitFiles->setAlternatingRowColors(true);
    m_commitFiles->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_commitFiles, &QTreeWidget::customContextMenuRequested, this,
        &GitPage::showCommitFilesMenu);
    connect(m_commitFiles, &QTreeWidget::currentItemChanged, this, [this] {
        showCommitFileDiff();
        updateActions();
    });
    connect(m_commitFiles, &QTreeWidget::itemDoubleClicked, this, [this] {
        const QString abs = absolutePath(currentCommitFile());
        if (QFileInfo(abs).isFile())
            emit openFileRequested(abs);
    });
    filesLayout->addWidget(m_commitFiles, 1);

    auto *fileButtons = new QHBoxLayout;
    m_fileHistoryButton = new QPushButton(tr("File history"), filesBox);
    m_fileHistoryButton->setIcon(Theme::icon(QStringLiteral("history")));
    connect(m_fileHistoryButton, &QPushButton::clicked, this, [this] {
        const QString path = currentCommitFile();
        if (!path.isEmpty())
            showFileHistory(path);
    });
    fileButtons->addWidget(m_fileHistoryButton);

    m_restoreButton = new QPushButton(tr("Restore this version…"), filesBox);
    m_restoreButton->setIcon(Theme::icon(QStringLiteral("undo")));
    m_restoreButton->setToolTip(tr("Put the file back the way it was in this commit, as an "
                                   "uncommitted change you can review before committing."));
    connect(m_restoreButton, &QPushButton::clicked, this, &GitPage::restoreCommitFile);
    fileButtons->addWidget(m_restoreButton);
    fileButtons->addStretch(1);
    filesLayout->addLayout(fileButtons);
    detail->addWidget(filesBox);

    m_commitDiff = makeDiffView(detail, tr("Select a file to see its diff."));
    detail->addWidget(m_commitDiff);
    detail->setSizes({ 160, 340 });
    rightLayout->addWidget(detail, 1);

    splitter->addWidget(right);
    splitter->setSizes({ 520, 560 });
    layout->addWidget(splitter, 1);
    return page;
}

QWidget *GitPage::buildBranchesTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 6, 0, 0);

    m_branches = new QTableWidget(page);
    m_branches->setColumnCount(4);
    m_branches->setHorizontalHeaderLabels(
        { tr("Branch"), tr("Tracks"), tr("Last commit"), tr("Date") });
    m_branches->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_branches->setSelectionMode(QAbstractItemView::SingleSelection);
    m_branches->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_branches->verticalHeader()->setVisible(false);
    m_branches->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_branches->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_branches->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    m_branches->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_branches->setAlternatingRowColors(true);
    connect(m_branches, &QTableWidget::currentCellChanged, this, [this] { updateActions(); });
    connect(m_branches, &QTableWidget::cellDoubleClicked, this,
        [this] { switchToSelectedBranch(); });
    layout->addWidget(m_branches, 1);

    auto *buttons = new QHBoxLayout;
    m_switchButton = new QPushButton(tr("Switch to"), page);
    m_switchButton->setIcon(Theme::icon(QStringLiteral("branch"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_switchButton);
    m_switchButton->setToolTip(tr("Check the branch out. Uncommitted changes come along when "
                                  "they do not clash; otherwise git refuses and nothing moves."));
    connect(m_switchButton, &QPushButton::clicked, this, &GitPage::switchToSelectedBranch);
    buttons->addWidget(m_switchButton);

    m_newBranchButton = new QPushButton(tr("New branch…"), page);
    m_newBranchButton->setIcon(Theme::icon(QStringLiteral("add")));
    connect(m_newBranchButton, &QPushButton::clicked, this, [this] { newBranch(QString()); });
    buttons->addWidget(m_newBranchButton);

    m_mergeButton = new QPushButton(tr("Merge into current…"), page);
    m_mergeButton->setIcon(Theme::icon(QStringLiteral("merge")));
    connect(m_mergeButton, &QPushButton::clicked, this, &GitPage::mergeSelectedBranch);
    buttons->addWidget(m_mergeButton);

    m_deleteBranchButton = new QPushButton(tr("Delete…"), page);
    m_deleteBranchButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_deleteBranchButton->setProperty("danger", true);
    connect(m_deleteBranchButton, &QPushButton::clicked, this, &GitPage::deleteSelectedBranch);
    buttons->addWidget(m_deleteBranchButton);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    return page;
}

QWidget *GitPage::buildSetupPage()
{
    auto *page = new QWidget(m_stack);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);

    auto *group = new QGroupBox(tr("Version control"), page);
    auto *inner = new QVBoxLayout(group);

    m_setupText = new QLabel(group);
    m_setupText->setWordWrap(true);
    m_setupText->setTextFormat(Qt::RichText);
    m_setupText->setTextInteractionFlags(Qt::TextSelectableByMouse);
    inner->addWidget(m_setupText);

    auto *row = new QHBoxLayout;
    m_initButton = new QPushButton(tr("Initialise a repository here"), group);
    m_initButton->setIcon(Theme::icon(QStringLiteral("branch"), Theme::colors().textOnBrand));
    Theme::makePrimary(m_initButton);
    connect(m_initButton, &QPushButton::clicked, this, &GitPage::initRepository);
    row->addWidget(m_initButton);
    row->addStretch(1);
    inner->addLayout(row);

    layout->addWidget(group);
    layout->addStretch(1);
    return page;
}

// ── Refreshing ───────────────────────────────────────────────────────────────

void GitPage::refresh()
{
    if (!m_ctx.project || !m_ctx.project->isOpen()) {
        m_status = GitStatus();
        m_stack->setCurrentIndex(1);
        m_setupText->setText(tr("Open a configuration first."));
        m_initButton->setEnabled(false);
        emit repositoryStateChanged(m_status);
        return;
    }

    m_status = GitRepo::status(m_ctx.project->root());
    emit repositoryStateChanged(m_status);

    if (!m_status.isRepository) {
        m_stack->setCurrentIndex(1);
        const QString root = m_ctx.project->root().toHtmlEscaped();
        if (!GitRepo::available()) {
            m_setupText->setText(
                tr("<p>git is not installed, so this tab cannot do anything.</p>"
                   "<p>Add <code>git</code> to <code>environment.systemPackages</code> and "
                   "rebuild.</p>"));
            m_initButton->setEnabled(false);
        } else if (!m_status.error.isEmpty()) {
            m_setupText->setText(tr("<p><b>%1</b> is a repository, but git refused to read it:</p>"
                                    "<pre>%2</pre>"
                                    "<p>This normally means the tree belongs to another user — "
                                    "a root-owned <code>/etc/nixos</code>, for instance. Either "
                                    "run the app as that user, or tell git the directory is "
                                    "trusted.</p>")
                                     .arg(root, m_status.error.toHtmlEscaped()));
            m_initButton->setText(tr("Mark as a safe directory"));
            m_initButton->setEnabled(true);
        } else {
            m_setupText->setText(
                tr("<p><b>%1</b> is not under version control yet.</p>"
                   "<p>Putting your NixOS configuration in git gives you a readable history of "
                   "every change, and a way back when a rebuild goes wrong. The app writes "
                   "small, surgical diffs precisely so this stays useful.</p>"
                   "<p>Initialising creates a repository on branch <code>main</code>; nothing "
                   "is committed until you say so.</p>")
                    .arg(root));
            m_initButton->setText(tr("Initialise a repository here"));
            m_initButton->setEnabled(m_ctx.project->isWritable());
        }
        return;
    }

    m_stack->setCurrentIndex(0);

    // ── Summary line ─────────────────────────────────────────────────────────
    const ThemeColors &c = Theme::colors();
    QString branch = m_status.detached
        ? tr("detached HEAD")
        : (m_status.branch.isEmpty() ? tr("no branch") : m_status.branch);
    QString text = QStringLiteral("<span style='font-size:12pt;font-weight:800;color:%1;'>%2</span>")
                       .arg(c.dark ? c.lightBlue.name() : c.primary.name(), branch.toHtmlEscaped());
    if (!m_status.upstream.isEmpty()) {
        text += QStringLiteral("<span style='color:%1;'> → %2</span>")
                    .arg(c.textMuted.name(), m_status.upstream.toHtmlEscaped());
    }
    if (m_status.ahead > 0 || m_status.behind > 0) {
        text += QStringLiteral("<span style='color:%1;font-weight:700;'>  ↑%2 ↓%3</span>")
                    .arg(c.amber.name())
                    .arg(m_status.ahead)
                    .arg(m_status.behind);
    }
    const int dirty = m_status.changes.size();
    text += QStringLiteral("<span style='color:%1;'>  ·  %2</span>")
                .arg(dirty > 0 ? c.amber.name() : c.textMuted.name(),
                    dirty > 0 ? tr("%n change(s)", nullptr, dirty) : tr("clean"));
    m_branchLabel->setText(text);

    m_remoteLabel->setText(m_status.remoteUrl.isEmpty()
            ? tr("No remote configured — add one with: git remote add origin <url>")
            : m_status.remoteUrl);

    if (!m_status.hasIdentity) {
        m_warning->setText(
            tr("<span style='color:%1;'><b>No commit identity.</b> git needs a "
               "<code>user.name</code> and <code>user.email</code> before it will let you "
               "commit. <a href='#identity'>Set one for this repository</a>.</span>")
                .arg(c.amber.name()));
        m_warning->setVisible(true);
    } else {
        m_warning->setVisible(false);
    }

    // Whether "undo last commit" is safe: it rewrites HEAD, so only before the
    // commit has been pushed, and never for a merge (revert those instead).
    m_headHash.clear();
    m_headUndoable = false;
    if (m_status.hasCommits) {
        const auto head = GitRepo::log(m_status.root, 1);
        if (!head.isEmpty()) {
            m_headHash = head.first().hash;
            m_headUndoable = head.first().parentCount == 1
                && !GitRepo::isPushed(m_status.root, m_headHash);
        }
    }

    updateOperationBanner();
    reloadChanges();
    reloadHistory();
    reloadBranches();
    updateActions();
}

void GitPage::applyTheme()
{
    const ThemeColors &c = Theme::colors();
    m_fetchButton->setIcon(Theme::icon(QStringLiteral("reload")));
    m_pullButton->setIcon(Theme::icon(QStringLiteral("pull")));
    m_pushButton->setIcon(Theme::icon(QStringLiteral("push"), c.textOnBrand));
    m_commitButton->setIcon(Theme::icon(QStringLiteral("commit"), c.textOnBrand));
    m_finishButton->setIcon(Theme::icon(QStringLiteral("commit"), c.textOnBrand));
    m_abortButton->setIcon(Theme::icon(QStringLiteral("cancel")));
    m_undoButton->setIcon(Theme::icon(QStringLiteral("undo")));
    m_stageButton->setIcon(Theme::icon(QStringLiteral("add")));
    m_unstageButton->setIcon(Theme::icon(QStringLiteral("remove")));
    m_discardButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_resolvedButton->setIcon(Theme::icon(QStringLiteral("add")));
    m_revertButton->setIcon(Theme::icon(QStringLiteral("undo")));
    m_branchHereButton->setIcon(Theme::icon(QStringLiteral("branch")));
    m_fileHistoryButton->setIcon(Theme::icon(QStringLiteral("history")));
    m_restoreButton->setIcon(Theme::icon(QStringLiteral("undo")));
    m_switchButton->setIcon(Theme::icon(QStringLiteral("branch"), c.textOnBrand));
    m_newBranchButton->setIcon(Theme::icon(QStringLiteral("add")));
    m_mergeButton->setIcon(Theme::icon(QStringLiteral("merge")));
    m_deleteBranchButton->setIcon(Theme::icon(QStringLiteral("trash")));
    m_initButton->setIcon(Theme::icon(QStringLiteral("branch"), c.textOnBrand));
    m_tabs->setTabIcon(0, Theme::icon(QStringLiteral("editor")));
    m_tabs->setTabIcon(1, Theme::icon(QStringLiteral("history")));
    m_tabs->setTabIcon(2, Theme::icon(QStringLiteral("branch")));
    for (QPushButton *b : { m_pushButton, m_commitButton, m_finishButton, m_switchButton,
             m_initButton })
        Theme::makePrimary(b);
    refresh();
}

void GitPage::updateOperationBanner()
{
    const QString op = m_status.operation;
    m_banner->setVisible(!op.isEmpty());
    if (op.isEmpty())
        return;

    const ThemeColors &c = Theme::colors();
    m_banner->setStyleSheet(
        QStringLiteral("#gitOperationBanner { border: 1px solid %1; border-radius: 6px; }")
            .arg(c.amber.name()));

    const int conflicts = m_status.conflictCount();
    const QString noun = operationNoun(op);
    QString text;
    if (conflicts > 0) {
        text = tr("<b>The %1 stopped on conflicts.</b> %n file(s) still need a decision — "
                  "pick them in the list below, choose a side or edit them by hand, then "
                  "mark them resolved.",
            nullptr, conflicts)
                   .arg(noun.toHtmlEscaped());
    } else {
        text = tr("<b>Every conflict is resolved.</b> Finish the %1 to record it, or abort to "
                  "go back to how things were before it started.")
                   .arg(noun.toHtmlEscaped());
    }
    m_bannerText->setText(QStringLiteral("<span style='color:%1'>%2</span>")
                              .arg(c.text.name(), text));
    m_finishButton->setText(op == QLatin1String("rebase") ? tr("Continue rebase")
                                                          : tr("Finish %1").arg(noun));
    m_abortButton->setText(tr("Abort %1…").arg(noun));
}

void GitPage::updateActions()
{
    const bool idle = !m_ctx.runner->isRunning();
    const bool repo = m_status.isRepository;
    const bool anyChange = !m_status.changes.isEmpty();
    const bool hasRemote = !m_status.remoteUrl.isEmpty();
    const bool busyOp = !m_status.operation.isEmpty();

    m_fetchButton->setEnabled(idle && hasRemote);
    m_pullButton->setEnabled(idle && !m_status.upstream.isEmpty() && !busyOp);
    m_pushButton->setEnabled(idle && hasRemote && !busyOp);

    m_finishButton->setEnabled(idle && busyOp && m_status.conflictCount() == 0);
    m_abortButton->setEnabled(idle && busyOp);

    m_stageButton->setEnabled(idle && anyChange);
    m_unstageButton->setEnabled(idle && anyChange);
    m_discardButton->setEnabled(idle && anyChange);
    const GitFileChange *change = currentChange();
    const bool conflicted = change && change->conflicted;
    m_conflictRow->setVisible(conflicted);
    m_keepMineButton->setEnabled(idle && conflicted);
    m_takeTheirsButton->setEnabled(idle && conflicted);
    m_resolvedButton->setEnabled(idle && conflicted);

    m_commitButton->setEnabled(idle && repo);
    m_undoButton->setEnabled(idle && m_headUndoable && !busyOp);
    m_undoButton->setToolTip(m_headUndoable
            ? tr("Remove the last commit but keep its changes, staged, so you can fix them "
                 "and commit again.")
            : tr("Only possible for the latest commit before it is pushed, and not for "
                 "merges. Use Revert in the History tab instead."));

    const GitCommit *commit = currentCommit();
    m_revertButton->setEnabled(idle && commit && !busyOp);
    m_branchHereButton->setEnabled(idle && commit);
    const QString file = currentCommitFile();
    const QTreeWidgetItem *fileItem = m_commitFiles->currentItem();
    const bool fileDeleted
        = fileItem && fileItem->data(0, kRoleStatus).toString() == QLatin1String("D");
    m_fileHistoryButton->setEnabled(!file.isEmpty());
    m_restoreButton->setEnabled(idle && commit && !file.isEmpty() && !fileDeleted);

    bool remote = false;
    const QString branch = currentBranchName(&remote);
    bool isCurrent = false;
    for (const GitBranch &b : m_branchList)
        if (b.name == branch && b.remote == remote)
            isCurrent = b.current;
    m_switchButton->setEnabled(idle && !branch.isEmpty() && !isCurrent && !busyOp);
    m_newBranchButton->setEnabled(idle && m_status.hasCommits);
    m_mergeButton->setEnabled(idle && !branch.isEmpty() && !isCurrent && !busyOp
        && !m_status.detached);
    m_deleteBranchButton->setEnabled(idle && !branch.isEmpty() && !isCurrent && !remote);
}

void GitPage::reloadChanges()
{
    const QString previous
        = m_changes->currentItem() ? m_changes->currentItem()->data(0, kRolePath).toString()
                                   : QString();

    m_updating = true;
    m_changes->clear();

    const ThemeColors &c = Theme::colors();
    QTreeWidgetItem *toSelect = nullptr;

    for (int i = 0; i < m_status.changes.size(); ++i) {
        const GitFileChange &change = m_status.changes.at(i);
        auto *item = new QTreeWidgetItem(m_changes);
        item->setText(0, change.originalPath.isEmpty()
                ? change.path
                : QStringLiteral("%1 ← %2").arg(change.path, change.originalPath));
        item->setText(1, change.describe());
        item->setData(0, kRolePath, change.path);
        item->setData(0, kRoleStaged, change.isStaged());
        item->setData(0, kRoleIndex, i);

        // Green for staged, amber for pending, red for a conflict.
        QColor dot = c.amber;
        if (change.conflicted)
            dot = c.danger;
        else if (change.isStaged() && !change.isUnstaged())
            dot = c.success;
        item->setIcon(0, Theme::dot(dot));

        if (change.path == previous)
            toSelect = item;
        // A conflict is the thing to look at first.
        if (!toSelect && change.conflicted && previous.isEmpty())
            toSelect = item;
    }

    if (m_status.changes.isEmpty()) {
        auto *item = new QTreeWidgetItem(m_changes);
        item->setText(0, tr("Nothing has changed since the last commit."));
        item->setFlags(Qt::NoItemFlags);
        m_diff->clear();
    }

    m_updating = false;
    if (toSelect)
        m_changes->setCurrentItem(toSelect);
    else if (m_changes->topLevelItemCount() > 0 && !m_status.changes.isEmpty())
        m_changes->setCurrentItem(m_changes->topLevelItem(0));
}

void GitPage::reloadHistory()
{
    const QString previous = currentCommit() ? currentCommit()->hash : QString();

    m_historyFilterBar->setVisible(!m_historyPath.isEmpty());
    if (!m_historyPath.isEmpty()) {
        m_historyFilterLabel->setText(tr("Showing the history of <b>%1</b>")
                                          .arg(m_historyPath.toHtmlEscaped()));
    }

    m_commits = m_status.hasCommits ? GitRepo::log(m_status.root, 300, m_historyPath)
                                    : QVector<GitCommit>();

    m_updating = true;
    m_history->clearContents();
    m_history->setRowCount(m_commits.size());
    const QFont mono(Theme::monoFontFamily());
    int selectRow = m_commits.isEmpty() ? -1 : 0;
    for (int row = 0; row < m_commits.size(); ++row) {
        const GitCommit &commit = m_commits.at(row);
        auto *hash = new QTableWidgetItem(commit.shortHash);
        hash->setFont(mono);
        m_history->setItem(row, 0, hash);
        m_history->setItem(row, 1, new QTableWidgetItem(commit.date));
        m_history->setItem(row, 2, new QTableWidgetItem(commit.author));

        // Branch names next to the commit they point at, the way `git log`
        // decorates them.
        QString refs = commit.refs;
        refs.replace(QLatin1String("HEAD -> "), QString());
        auto *subject = new QTableWidgetItem(refs.isEmpty()
                ? commit.subject
                : QStringLiteral("[%1]  %2").arg(refs, commit.subject));
        subject->setToolTip(commit.body.isEmpty()
                ? commit.subject
                : commit.subject + QStringLiteral("\n\n") + commit.body);
        if (!refs.isEmpty()) {
            QFont bold = subject->font();
            bold.setBold(true);
            subject->setFont(bold);
        }
        m_history->setItem(row, 3, subject);
        if (commit.hash == previous)
            selectRow = row;
    }
    if (m_commits.isEmpty()) {
        m_history->setRowCount(1);
        auto *item = new QTableWidgetItem(
            m_historyPath.isEmpty() ? tr("No commits yet.") : tr("This file has no commits."));
        item->setFlags(Qt::NoItemFlags);
        m_history->setItem(0, 0, item);
    }
    if (selectRow >= 0)
        m_history->setCurrentCell(selectRow, 0);
    m_updating = false;
    showCommit(selectRow);
}

void GitPage::reloadBranches()
{
    const QString previous = currentBranchName();
    m_branchList = GitRepo::branches(m_status.root);

    m_updating = true;
    m_branches->clearContents();
    m_branches->setRowCount(m_branchList.size());
    const ThemeColors &c = Theme::colors();
    int selectRow = -1;
    for (int row = 0; row < m_branchList.size(); ++row) {
        const GitBranch &b = m_branchList.at(row);
        auto *name = new QTableWidgetItem(b.name);
        name->setData(kRoleIndex, row);
        if (b.current) {
            QFont bold = name->font();
            bold.setBold(true);
            name->setFont(bold);
            name->setIcon(Theme::dot(c.success));
            name->setToolTip(tr("The branch you are on"));
        } else if (b.remote) {
            name->setForeground(c.textMuted);
            name->setIcon(Theme::dot(c.line));
            name->setToolTip(tr("On the remote. Switching to it creates a local branch that "
                                "tracks it."));
        } else {
            name->setIcon(Theme::dot(c.accent));
        }
        m_branches->setItem(row, 0, name);
        m_branches->setItem(row, 1, new QTableWidgetItem(b.upstream));
        m_branches->setItem(row, 2, new QTableWidgetItem(b.subject));
        m_branches->setItem(row, 3, new QTableWidgetItem(b.date));
        if (b.name == previous)
            selectRow = row;
    }
    m_updating = false;
    if (selectRow >= 0)
        m_branches->setCurrentCell(selectRow, 0);
}

// ── Showing things ───────────────────────────────────────────────────────────

void GitPage::showDiffFor(QTreeWidgetItem *item)
{
    if (m_updating || !item)
        return;
    const QString path = item->data(0, kRolePath).toString();
    if (path.isEmpty()) {
        m_diff->clear();
        return;
    }

    QString text = GitRepo::diff(m_status.root, path, false);
    if (text.trimmed().isEmpty())
        text = GitRepo::diff(m_status.root, path, true);
    showDiffText(m_diff, text);
}

void GitPage::showCommit(int row)
{
    if (m_updating)
        return;

    m_commitFiles->clear();
    m_commitDiff->clear();

    const QString branch = m_status.detached || m_status.branch.isEmpty()
        ? tr("HEAD")
        : m_status.branch;
    m_compareWithHead->setText(tr("compared with %1").arg(branch));

    if (row < 0 || row >= m_commits.size()) {
        m_commitHeader->setText(tr("Select a commit to see what it changed."));
        return;
    }

    const GitCommit &commit = m_commits.at(row);
    const ThemeColors &c = Theme::colors();
    QString header = QStringLiteral("<div style='font-size:11pt;font-weight:700;'>%1</div>")
                         .arg(commit.subject.toHtmlEscaped());
    QString meta = QStringLiteral("<span style='font-family:\"%1\";'>%2</span> · %3 · %4")
                       .arg(Theme::monoFontFamily(), commit.hash.left(12).toHtmlEscaped(),
                           commit.author.toHtmlEscaped(), commit.date.toHtmlEscaped());
    if (commit.isMerge())
        meta += tr(" · merge");
    if (!commit.refs.isEmpty())
        meta += QStringLiteral(" · <b>%1</b>").arg(commit.refs.toHtmlEscaped());
    header += QStringLiteral("<div style='color:%1;'>%2</div>").arg(c.textMuted.name(), meta);
    if (!commit.body.isEmpty()) {
        header += QStringLiteral("<div style='margin-top:4px;white-space:pre-wrap;'>%1</div>")
                      .arg(commit.body.toHtmlEscaped());
    }
    m_commitHeader->setText(header);

    const auto files = GitRepo::commitFiles(m_status.root, commit.hash);
    QTreeWidgetItem *toSelect = nullptr;
    for (const GitCommitFile &f : files) {
        auto *item = new QTreeWidgetItem(m_commitFiles);
        item->setText(0, f.oldPath.isEmpty() ? f.path
                                             : QStringLiteral("%1 ← %2").arg(f.path, f.oldPath));
        item->setText(1, statusWord(f.status));
        item->setIcon(0, Theme::dot(statusColour(f.status)));
        item->setData(0, kRolePath, f.path);
        item->setData(0, kRoleStatus, QString(f.status));
        // In a file's history, land on that file (whatever it was called then).
        if (!m_historyPath.isEmpty() && !toSelect
            && (f.path == m_historyPath || files.size() == 1))
            toSelect = item;
    }
    if (files.isEmpty()) {
        auto *item = new QTreeWidgetItem(m_commitFiles);
        item->setText(0, tr("This commit changed no files."));
        item->setFlags(Qt::NoItemFlags);
    }
    if (!toSelect && m_commitFiles->topLevelItemCount() > 0 && !files.isEmpty())
        toSelect = m_commitFiles->topLevelItem(0);
    if (toSelect)
        m_commitFiles->setCurrentItem(toSelect);
}

void GitPage::showCommitFileDiff()
{
    const GitCommit *commit = currentCommit();
    const QString path = currentCommitFile();
    if (!commit || path.isEmpty()) {
        m_commitDiff->clear();
        return;
    }

    if (m_compareCommit->isChecked()) {
        showDiffText(m_commitDiff, GitRepo::commitDiff(m_status.root, commit->hash, path));
        return;
    }

    const QString text = GitRepo::compareDiff(m_status.root, commit->hash, path);
    if (text.trimmed().isEmpty()) {
        m_commitDiff->clear();
        m_commitDiff->setPlaceholderText(
            tr("No difference: %1 is the same on %2 as it was in %3.")
                .arg(path, m_status.branch.isEmpty() ? tr("HEAD") : m_status.branch,
                    commit->shortHash));
        return;
    }
    showDiffText(m_commitDiff, text);
}

void GitPage::showFileHistory(const QString &path)
{
    QString rel = path;
    if (QFileInfo(path).isAbsolute() && !m_status.root.isEmpty())
        rel = QDir(m_status.root).relativeFilePath(path);
    if (rel.startsWith(QLatin1String("..")))
        return;   // outside the repository
    m_historyPath = rel;
    m_tabs->setCurrentWidget(m_historyTab);
    reloadHistory();
    updateActions();
}

QStringList GitPage::selectedPaths() const
{
    QStringList paths;
    const auto items = m_changes->selectedItems();
    for (QTreeWidgetItem *item : items) {
        const QString path = item->data(0, kRolePath).toString();
        if (!path.isEmpty() && !paths.contains(path))
            paths << path;
    }
    return paths;
}

const GitFileChange *GitPage::currentChange() const
{
    const QTreeWidgetItem *item = m_changes->currentItem();
    if (!item || item->data(0, kRolePath).toString().isEmpty())
        return nullptr;
    const int index = item->data(0, kRoleIndex).toInt();
    if (index < 0 || index >= m_status.changes.size())
        return nullptr;
    return &m_status.changes.at(index);
}

const GitCommit *GitPage::currentCommit() const
{
    const int row = m_history->currentRow();
    if (row < 0 || row >= m_commits.size())
        return nullptr;
    return &m_commits.at(row);
}

QString GitPage::currentCommitFile() const
{
    const QTreeWidgetItem *item = m_commitFiles->currentItem();
    return item ? item->data(0, kRolePath).toString() : QString();
}

QString GitPage::currentBranchName(bool *remote) const
{
    const int row = m_branches->currentRow();
    if (row < 0 || row >= m_branchList.size())
        return QString();
    if (remote)
        *remote = m_branchList.at(row).remote;
    return m_branchList.at(row).name;
}

QString GitPage::absolutePath(const QString &repoPath) const
{
    return QDir(m_status.root).absoluteFilePath(repoPath);
}

// ── Running commands ─────────────────────────────────────────────────────────

void GitPage::runSteps(const QVector<CommandRunner::Step> &steps, const QString &done,
    bool treeChanged, std::function<void(bool)> after)
{
    if (steps.isEmpty())
        return;
    if (m_ctx.runner->isRunning()) {
        emit statusMessage(tr("Another command is still running."));
        return;
    }
    m_pendingMessage = done;

    // One-shot: refresh and report once this batch finishes.
    auto *connection = new QMetaObject::Connection;
    *connection = connect(m_ctx.runner, &CommandRunner::batchFinished, this,
        [this, connection, treeChanged, after](bool ok) {
            disconnect(*connection);
            delete connection;
            if (ok && !m_pendingMessage.isEmpty())
                emit statusMessage(m_pendingMessage);

            // A failed merge or revert still rewrote files (with conflict
            // markers), so the reload happens either way.
            if (treeChanged)
                emit workingTreeChanged();   // MainWindow reloads, which refreshes us
            else
                refresh();

            if (!m_status.operation.isEmpty() && m_status.conflictCount() > 0) {
                m_tabs->setCurrentWidget(m_changesTab);
                emit statusMessage(tr("Stopped on conflicts — resolve them in the Changes tab."));
            }
            if (after)
                after(ok);
        });

    m_ctx.runner->run(steps);
}

void GitPage::pullNow()
{
    auto mergeOffer = [this] {
        const auto answer = QMessageBox::question(this, tr("Pull"),
            tr("Your branch and %1 have both moved on (%2 commit(s) here, %3 there), so a "
               "fast-forward is not possible.\n\nMerge them? If the same lines changed on "
               "both sides, the merge stops and lets you resolve the conflicts.")
                .arg(m_status.upstream)
                .arg(m_status.ahead)
                .arg(m_status.behind),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer == QMessageBox::Yes) {
            emit saveRequested();
            runSteps({ GitRepo::pull(m_status.root, true) }, tr("Pulled and merged."), true);
        }
    };

    if (m_status.ahead > 0 && m_status.behind > 0) {
        mergeOffer();
        return;
    }

    emit saveRequested();
    // The counts are only as fresh as the last fetch; if the fast-forward is
    // refused, the pull itself has fetched, so look again and offer a merge.
    runSteps({ GitRepo::pull(m_status.root, false) }, tr("Pulled."), true,
        [this, mergeOffer](bool ok) {
            if (!ok && m_status.ahead > 0 && m_status.behind > 0)
                mergeOffer();
        });
}

void GitPage::stageSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty()) {
        emit statusMessage(tr("Select the files to stage."));
        return;
    }
    emit saveRequested();
    runSteps({ GitRepo::stage(m_status.root, paths) },
        tr("Staged %n file(s).", nullptr, int(paths.size())));
}

void GitPage::unstageSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;
    runSteps({ GitRepo::unstage(m_status.root, paths) },
        tr("Unstaged %n file(s).", nullptr, int(paths.size())));
}

void GitPage::discardSelected()
{
    const QStringList paths = selectedPaths();
    if (paths.isEmpty())
        return;

    const auto answer = QMessageBox::question(this, tr("Discard changes"),
        tr("Throw away your changes to:\n\n%1\n\nThis cannot be undone.")
            .arg(paths.join(QLatin1Char('\n'))),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    // The buffers still hold the old text, hence the reload once git is done.
    runSteps({ GitRepo::discard(m_status.root, paths) },
        tr("Discarded changes in %n file(s).", nullptr, int(paths.size())), true);
}

void GitPage::commitNow()
{
    const QString message = m_message->toPlainText().trimmed();
    if (message.isEmpty()) {
        QMessageBox::information(this, tr("Commit"), tr("Please write a commit message."));
        m_message->setFocus();
        return;
    }
    if (!m_status.hasIdentity) {
        askIdentity();
        return;
    }
    if (m_status.conflictCount() > 0) {
        QMessageBox::information(this, tr("Commit"),
            tr("Resolve the conflicted files first — git will not commit while any remain."));
        return;
    }

    // Uncommitted editor buffers would be silently left out otherwise.
    emit saveRequested();

    QVector<CommandRunner::Step> steps;
    if (m_stageAll->isChecked()) {
        CommandRunner::Step add;
        add.label = tr("stage every change");
        add.program = QStringLiteral("git");
        add.args = { QStringLiteral("add"), QStringLiteral("--all") };
        add.workDir = m_status.root;
        steps << add;
    }
    steps << GitRepo::commit(m_status.root, message, m_amend->isChecked());

    m_message->clear();
    m_amend->setChecked(false);
    runSteps(steps, tr("Committed."));
}

void GitPage::initRepository()
{
    if (!m_ctx.project || !m_ctx.project->isOpen())
        return;

    // The "safe directory" case reuses this button.
    if (!m_status.error.isEmpty()) {
        runSteps({ GitRepo::markSafeDirectory(m_ctx.project->root()) },
            tr("Marked as a safe directory."));
        return;
    }

    QVector<CommandRunner::Step> steps { GitRepo::init(m_ctx.project->root()) };

    // A NixOS tree almost always wants these ignored.
    const QString gitignorePath
        = QDir(m_ctx.project->root()).absoluteFilePath(QStringLiteral(".gitignore"));
    if (!QFileInfo::exists(gitignorePath)) {
        QFile f(gitignorePath);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text)) {
            f.write("# Build outputs\nresult\nresult-*\n\n"
                    "# Editor and tooling leftovers\n.direnv/\n*.swp\n");
            f.close();
        }
    }

    runSteps(steps, tr("Repository initialised."));
}

void GitPage::askIdentity()
{
    if (!m_status.isRepository)
        return;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Commit identity"));
    auto *layout = new QVBoxLayout(&dialog);

    auto *intro = new QLabel(
        tr("git records who made each change. These are written to this repository only, "
           "not to your global git configuration."),
        &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    auto *name = new QLineEdit(&dialog);
    name->setPlaceholderText(QStringLiteral("Justin Rauch"));
    form->addRow(tr("Name:"), name);
    auto *email = new QLineEdit(&dialog);
    email->setPlaceholderText(QStringLiteral("justin@example.com"));
    form->addRow(tr("Email:"), email);
    layout->addLayout(form);

    auto *buttons
        = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;
    if (name->text().trimmed().isEmpty() || email->text().trimmed().isEmpty())
        return;

    runSteps(GitRepo::setIdentity(m_status.root, name->text().trimmed(), email->text().trimmed()),
        tr("Commit identity set."));
}

// ── Conflicts ────────────────────────────────────────────────────────────────

void GitPage::resolveCurrent(GitRepo::ConflictSide side)
{
    const GitFileChange *change = currentChange();
    if (!change || !change->conflicted)
        return;
    const GitFileChange copy = *change;   // m_status is replaced by the refresh
    emit saveRequested();
    runSteps(GitRepo::resolveConflict(m_status.root, m_status, copy, side),
        tr("Resolved %1.").arg(copy.path), true);
}

void GitPage::markCurrentResolved()
{
    const GitFileChange *change = currentChange();
    if (!change || !change->conflicted)
        return;
    const QString path = change->path;
    emit saveRequested();

    // Marking a file resolved while it still has markers in it would commit
    // them; say so rather than let it slip through.
    QFile f(absolutePath(path));
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QString text = QString::fromUtf8(f.readAll());
        if (text.contains(QLatin1String("\n<<<<<<< ")) || text.startsWith(QLatin1String("<<<<<<< "))
            || text.contains(QLatin1String("\n>>>>>>> "))) {
            const auto answer = QMessageBox::warning(this, tr("Mark resolved"),
                tr("%1 still contains conflict markers (<<<<<<<, =======, >>>>>>>).\n\n"
                   "Mark it resolved anyway?")
                    .arg(path),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes)
                return;
        }
    }
    runSteps({ GitRepo::markResolved(m_status.root, { path }) },
        tr("Marked %1 resolved.").arg(path));
}

void GitPage::finishOperation()
{
    const QString op = m_status.operation;
    if (op.isEmpty())
        return;
    if (!m_status.hasIdentity) {
        askIdentity();
        return;
    }
    emit saveRequested();
    runSteps({ GitRepo::continueOperation(m_status.root, op) },
        tr("Finished the %1.").arg(operationNoun(op)), true);
}

void GitPage::abortOperation()
{
    const QString op = m_status.operation;
    if (op.isEmpty())
        return;
    const auto answer = QMessageBox::question(this, tr("Abort"),
        tr("Abort the %1 and put everything back the way it was before it started?\n\n"
           "Any conflicts you already resolved are thrown away.")
            .arg(operationNoun(op)),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    runSteps({ GitRepo::abortOperation(m_status.root, op) },
        tr("Aborted the %1.").arg(operationNoun(op)), true);
}

// ── Undo ─────────────────────────────────────────────────────────────────────

void GitPage::revertCurrent()
{
    const GitCommit *commit = currentCommit();
    if (!commit)
        return;
    if (!m_status.hasIdentity) {
        askIdentity();
        return;
    }
    const GitCommit copy = *commit;
    const auto answer = QMessageBox::question(this, tr("Revert commit"),
        tr("Create a new commit that undoes %1 “%2”?\n\n"
           "The original stays in the history, so this is safe even if it has been pushed. "
           "If later commits changed the same lines, git stops and asks you to resolve the "
           "conflicts.%3")
            .arg(copy.shortHash, copy.subject,
                copy.isMerge() ? tr("\n\nThis is a merge: its changes are undone relative to "
                                    "the branch it was merged into.")
                               : QString()),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;
    emit saveRequested();
    runSteps({ GitRepo::revert(m_status.root, copy) }, tr("Reverted %1.").arg(copy.shortHash),
        true);
}

void GitPage::undoLastCommit()
{
    if (!m_headUndoable)
        return;
    const auto head = GitRepo::log(m_status.root, 1);
    if (head.isEmpty())
        return;
    const auto answer = QMessageBox::question(this, tr("Undo last commit"),
        tr("Remove the commit “%1”?\n\nIts changes are kept and staged, so nothing is lost — "
           "you can edit them and commit again.")
            .arg(head.first().subject),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;

    // Put the old message back so recommitting is one click.
    m_message->setPlainText(head.first().body.isEmpty()
            ? head.first().subject
            : head.first().subject + QStringLiteral("\n\n") + head.first().body);
    m_stageAll->setChecked(false);
    m_tabs->setCurrentWidget(m_changesTab);
    runSteps({ GitRepo::undoLastCommit(m_status.root) }, tr("Undid the last commit."));
}

void GitPage::restoreCommitFile()
{
    const GitCommit *commit = currentCommit();
    const QString path = currentCommitFile();
    if (!commit || path.isEmpty())
        return;
    const auto answer = QMessageBox::question(this, tr("Restore file"),
        tr("Replace %1 with the version from %2 “%3”?\n\nThe result is an ordinary "
           "uncommitted change: review it in the Changes tab, then commit it or discard it. "
           "Uncommitted edits you have in that file now are overwritten.")
            .arg(path, commit->shortHash, commit->subject),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;
    emit saveRequested();
    runSteps({ GitRepo::restoreFile(m_status.root, commit->hash, path) },
        tr("Restored %1 from %2.").arg(path, commit->shortHash), true,
        [this](bool ok) {
            if (ok)
                m_tabs->setCurrentWidget(m_changesTab);
        });
}

// ── Branches ─────────────────────────────────────────────────────────────────

void GitPage::newBranch(const QString &startPoint)
{
    QDialog dialog(this);
    dialog.setWindowTitle(tr("New branch"));
    auto *layout = new QVBoxLayout(&dialog);

    auto *intro = new QLabel(startPoint.isEmpty()
            ? tr("Start a branch from where you are now (%1).")
                  .arg(m_status.branch.isEmpty() ? tr("HEAD") : m_status.branch)
            : tr("Start a branch from commit %1.").arg(startPoint.left(7)),
        &dialog);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout;
    auto *name = new QLineEdit(&dialog);
    name->setPlaceholderText(QStringLiteral("try-hyprland"));
    form->addRow(tr("Name:"), name);
    layout->addLayout(form);

    auto *switchTo = new QCheckBox(tr("Switch to it"), &dialog);
    switchTo->setChecked(true);
    layout->addWidget(switchTo);

    auto *buttons
        = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (!GitRepo::isValidBranchName(m_status.root, name->text().trimmed())) {
            QMessageBox::information(&dialog, tr("New branch"),
                tr("git does not accept “%1” as a branch name. Avoid spaces and characters "
                   "such as ~ ^ : ? * [ \\.")
                    .arg(name->text().trimmed()));
            return;
        }
        dialog.accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted)
        return;

    const QString branch = name->text().trimmed();
    if (switchTo->isChecked())
        emit saveRequested();
    runSteps({ GitRepo::createBranch(m_status.root, branch, startPoint, switchTo->isChecked()) },
        switchTo->isChecked() ? tr("Created and switched to %1.").arg(branch)
                              : tr("Created %1.").arg(branch),
        switchTo->isChecked());
}

void GitPage::switchToSelectedBranch()
{
    bool remote = false;
    const QString branch = currentBranchName(&remote);
    if (branch.isEmpty() || !m_switchButton->isEnabled())
        return;
    emit saveRequested();
    runSteps({ GitRepo::switchBranch(m_status.root, branch, remote) },
        tr("Switched to %1.").arg(branch), true);
}

void GitPage::mergeSelectedBranch()
{
    const QString branch = currentBranchName();
    if (branch.isEmpty())
        return;
    if (!m_status.hasIdentity) {
        askIdentity();
        return;
    }
    const auto answer = QMessageBox::question(this, tr("Merge"),
        tr("Merge %1 into %2?\n\nIf the same lines changed on both branches, the merge stops "
           "and lets you resolve the conflicts — or abort it.")
            .arg(branch, m_status.branch),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;
    emit saveRequested();
    runSteps({ GitRepo::merge(m_status.root, branch) },
        tr("Merged %1 into %2.").arg(branch, m_status.branch), true);
}

void GitPage::deleteSelectedBranch()
{
    bool remote = false;
    const QString branch = currentBranchName(&remote);
    if (branch.isEmpty() || remote)
        return;

    const bool merged = GitRepo::isMergedInto(m_status.root, branch);
    const auto answer = QMessageBox::question(this, tr("Delete branch"),
        merged ? tr("Delete the branch %1?\n\nEverything on it is already part of %2, so no "
                    "commits are lost.")
                     .arg(branch, m_status.branch)
               : tr("Delete the branch %1?\n\nIt has commits that are not on %2. They will "
                    "be lost unless another branch contains them.")
                     .arg(branch, m_status.branch),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    runSteps({ GitRepo::deleteBranch(m_status.root, branch, !merged) },
        tr("Deleted %1.").arg(branch));
}

// ── Context menus ────────────────────────────────────────────────────────────

void GitPage::showChangesMenu(const QPoint &pos)
{
    QTreeWidgetItem *item = m_changes->itemAt(pos);
    if (!item || item->data(0, kRolePath).toString().isEmpty())
        return;
    if (!item->isSelected())
        m_changes->setCurrentItem(item);

    const GitFileChange *change = currentChange();
    const QString path = item->data(0, kRolePath).toString();
    const bool idle = !m_ctx.runner->isRunning();

    QMenu menu(this);
    if (change && change->conflicted) {
        menu.addAction(tr("Keep mine"), this,
                [this] { resolveCurrent(GitRepo::ConflictSide::Mine); })
            ->setEnabled(idle);
        menu.addAction(tr("Take theirs"), this,
                [this] { resolveCurrent(GitRepo::ConflictSide::Theirs); })
            ->setEnabled(idle);
        menu.addAction(Theme::icon(QStringLiteral("add")), tr("Mark resolved"), this,
                &GitPage::markCurrentResolved)
            ->setEnabled(idle);
        menu.addSeparator();
    }
    menu.addAction(Theme::icon(QStringLiteral("add")), tr("Stage"), this, &GitPage::stageSelected)
        ->setEnabled(idle);
    menu.addAction(Theme::icon(QStringLiteral("remove")), tr("Unstage"), this,
            &GitPage::unstageSelected)
        ->setEnabled(idle);
    menu.addAction(Theme::icon(QStringLiteral("trash")), tr("Discard…"), this,
            &GitPage::discardSelected)
        ->setEnabled(idle);
    menu.addSeparator();
    const QString abs = absolutePath(path);
    menu.addAction(Theme::icon(QStringLiteral("editor")), tr("Open in editor"), this,
            [this, abs] { emit openFileRequested(abs); })
        ->setEnabled(QFileInfo(abs).isFile());
    menu.addAction(Theme::icon(QStringLiteral("history")), tr("File history"), this,
            [this, path] { showFileHistory(path); })
        ->setEnabled(change && !change->untracked);
    menu.exec(m_changes->viewport()->mapToGlobal(pos));
}

void GitPage::showHistoryMenu(const QPoint &pos)
{
    const int row = m_history->rowAt(pos.y());
    if (row < 0 || row >= m_commits.size())
        return;
    m_history->setCurrentCell(row, 0);
    const GitCommit commit = m_commits.at(row);
    const bool idle = !m_ctx.runner->isRunning();
    const bool busyOp = !m_status.operation.isEmpty();

    QMenu menu(this);
    menu.addAction(Theme::icon(QStringLiteral("undo")), tr("Revert this commit…"), this,
            &GitPage::revertCurrent)
        ->setEnabled(idle && !busyOp);
    if (commit.hash == m_headHash) {
        menu.addAction(tr("Undo this commit (keep its changes)…"), this,
                &GitPage::undoLastCommit)
            ->setEnabled(idle && m_headUndoable && !busyOp);
    }
    menu.addAction(Theme::icon(QStringLiteral("branch")), tr("New branch from here…"), this,
            [this, commit] { newBranch(commit.hash); })
        ->setEnabled(idle);
    menu.addSeparator();
    menu.addAction(tr("Copy commit hash"), this,
        [commit] { QApplication::clipboard()->setText(commit.hash); });
    menu.exec(m_history->viewport()->mapToGlobal(pos));
}

void GitPage::showCommitFilesMenu(const QPoint &pos)
{
    QTreeWidgetItem *item = m_commitFiles->itemAt(pos);
    if (!item || item->data(0, kRolePath).toString().isEmpty())
        return;
    m_commitFiles->setCurrentItem(item);
    const QString path = item->data(0, kRolePath).toString();
    const bool deleted = item->data(0, kRoleStatus).toString() == QLatin1String("D");
    const QString abs = absolutePath(path);

    QMenu menu(this);
    menu.addAction(Theme::icon(QStringLiteral("history")), tr("File history"), this,
        [this, path] { showFileHistory(path); });
    menu.addAction(Theme::icon(QStringLiteral("undo")), tr("Restore this version…"), this,
            &GitPage::restoreCommitFile)
        ->setEnabled(!m_ctx.runner->isRunning() && !deleted);
    menu.addAction(Theme::icon(QStringLiteral("editor")), tr("Open current file"), this,
            [this, abs] { emit openFileRequested(abs); })
        ->setEnabled(QFileInfo(abs).isFile());
    menu.exec(m_commitFiles->viewport()->mapToGlobal(pos));
}

} // namespace nixm
