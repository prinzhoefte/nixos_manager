#include "ServicesPage.h"

#include "Theme.h"
#include "core/CommandRunner.h"
#include "core/ConfigProject.h"
#include "core/NixFile.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace nixm {

using SystemMonitor::ServiceDetails;

namespace {

constexpr int kRefreshMs = 5000;

bool isRunning(const ServiceDetails &s)
{
    return s.active == QLatin1String("active") || s.active == QLatin1String("reloading");
}

bool isFailed(const ServiceDetails &s)
{
    return s.active == QLatin1String("failed");
}

QColor stateColour(const ServiceDetails &s)
{
    const ThemeColors &c = Theme::colors();
    if (isFailed(s))
        return c.danger;
    if (s.sub == QLatin1String("running"))
        return c.success;
    if (s.active.endsWith(QLatin1String("ing")))   // activating, deactivating, reloading
        return c.amber;
    return c.textMuted;
}

QString stateText(const ServiceDetails &s)
{
    return s.active == s.sub ? s.active : QStringLiteral("%1 (%2)").arg(s.active, s.sub);
}

/// "up 3 h 12 min", "failed 5 min ago", "stopped 2 d 1 h ago", or "—".
QString sinceText(const ServiceDetails &s, qint64 nowUs)
{
    if (isRunning(s) && s.activeSinceUs > 0)
        return ServicesPage::tr("up %1").arg(
            SystemMonitor::formatDuration((nowUs - s.activeSinceUs) / 1e6));
    if (s.inactiveSinceUs > 0) {
        const QString ago = SystemMonitor::formatDuration((nowUs - s.inactiveSinceUs) / 1e6);
        return isFailed(s) ? ServicesPage::tr("failed %1 ago").arg(ago)
                           : ServicesPage::tr("stopped %1 ago").arg(ago);
    }
    return QStringLiteral("—");
}

QString bytes(qint64 n)
{
    return n < 0 ? QStringLiteral("—") : QLocale().formattedDataSize(n, 1);
}

} // namespace

ServicesPage::ServicesPage(const AppContext &ctx, QWidget *parent)
    : QWidget(parent)
    , m_ctx(ctx)
{
    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);

    // ── What to list ─────────────────────────────────────────────────────────
    auto *top = new QHBoxLayout;
    m_scope = new QComboBox(this);
    m_scope->addItems({ tr("System services"), tr("User services") });
    m_scope->setToolTip(tr("User services run in your own session and are managed without "
                           "a password."));
    top->addWidget(m_scope);
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter by name or description…"));
    m_filter->setClearButtonEnabled(true);
    top->addWidget(m_filter, 1);
    m_state = new QComboBox(this);
    m_state->addItems({ tr("All"), tr("Running"), tr("Failed"), tr("Not running") });
    top->addWidget(m_state);
    m_summary = new QLabel(this);
    m_summary->setTextFormat(Qt::RichText);
    top->addWidget(m_summary);
    auto *refreshButton = new QPushButton(tr("Refresh"), this);
    refreshButton->setIcon(Theme::icon(QStringLiteral("reload")));
    connect(refreshButton, &QPushButton::clicked, this, &ServicesPage::refresh);
    top->addWidget(refreshButton);
    root->addLayout(top);

    auto *splitter = new QSplitter(Qt::Vertical, this);
    root->addWidget(splitter, 1);

    // ── The list ─────────────────────────────────────────────────────────────
    m_table = new QTableWidget(0, 6, splitter);
    m_table->setHorizontalHeaderLabels(
        { tr("Service"), tr("State"), tr("Up for / since"), tr("Start-up"), tr("Memory"),
            tr("Description") });
    m_table->verticalHeader()->setVisible(false);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setAlternatingRowColors(true);
    // Interactive, fitted once per refresh in applyFilter(): ResizeToContents
    // re-measures every row on each cell change, quadratic in the row count.
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->horizontalHeader()->setStretchLastSection(true);
    splitter->addWidget(m_table);

    // ── The selected service ─────────────────────────────────────────────────
    auto *bottom = new QWidget(splitter);
    auto *bottomLayout = new QHBoxLayout(bottom);
    bottomLayout->setContentsMargins(0, 0, 0, 0);

    auto *detailsBox = new QGroupBox(tr("Service"), bottom);
    auto *detailsLayout = new QVBoxLayout(detailsBox);
    m_title = new QLabel(detailsBox);
    m_title->setTextFormat(Qt::RichText);
    m_title->setWordWrap(true);
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    detailsLayout->addWidget(m_title);
    auto *actions = new QHBoxLayout;
    m_start = new QPushButton(tr("Start"), detailsBox);
    m_stop = new QPushButton(tr("Stop"), detailsBox);
    m_stop->setProperty("danger", true);
    m_restart = new QPushButton(tr("Restart"), detailsBox);
    m_reload = new QPushButton(tr("Reload"), detailsBox);
    const QString lasting = tr("Lasts until the next boot or rebuild; whether a service runs "
                               "at all is set in the configuration.");
    for (QPushButton *b : { m_start, m_stop, m_restart })
        b->setToolTip(lasting);
    m_reload->setToolTip(tr("Re-read the configuration without restarting, for services "
                            "that support it."));
    for (QPushButton *b : { m_start, m_stop, m_restart, m_reload })
        actions->addWidget(b);
    detailsLayout->addLayout(actions);
    connect(m_start, &QPushButton::clicked, this, [this] { runAction(QStringLiteral("start")); });
    connect(m_stop, &QPushButton::clicked, this, [this] { runAction(QStringLiteral("stop")); });
    connect(m_restart, &QPushButton::clicked, this, [this] { runAction(QStringLiteral("restart")); });
    connect(m_reload, &QPushButton::clicked, this, [this] { runAction(QStringLiteral("reload")); });

    m_details = new QLabel(detailsBox);
    m_details->setTextFormat(Qt::RichText);
    m_details->setWordWrap(true);
    m_details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_details->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    detailsLayout->addWidget(m_details, 1);

    m_find = new QPushButton(tr("Find in configuration"), detailsBox);
    m_find->setToolTip(tr("Open the services.<name> or systemd.services.<name> setting for "
                          "this service in the Editor."));
    connect(m_find, &QPushButton::clicked, this, &ServicesPage::findInConfiguration);
    detailsLayout->addWidget(m_find, 0, Qt::AlignLeft);
    detailsBox->setMinimumWidth(400);
    detailsBox->setMaximumWidth(480);
    bottomLayout->addWidget(detailsBox);

    auto *logBox = new QGroupBox(tr("Journal"), bottom);
    auto *logLayout = new QVBoxLayout(logBox);
    auto *logControls = new QHBoxLayout;
    logControls->addWidget(new QLabel(tr("Last"), logBox));
    m_lines = new QComboBox(logBox);
    for (int n : { 100, 500, 2000, 10000 })
        m_lines->addItem(tr("%1 lines").arg(n), n);
    logControls->addWidget(m_lines);
    m_priority = new QComboBox(logBox);
    m_priority->addItem(tr("All messages"), QString());
    m_priority->addItem(tr("Warnings and worse"), QStringLiteral("warning"));
    m_priority->addItem(tr("Errors and worse"), QStringLiteral("err"));
    logControls->addWidget(m_priority);
    m_thisBoot = new QCheckBox(tr("This boot only"), logBox);
    m_thisBoot->setChecked(true);
    logControls->addWidget(m_thisBoot);
    m_follow = new QCheckBox(tr("Follow live"), logBox);
    m_follow->setToolTip(tr("Keep adding new journal lines as the service writes them."));
    logControls->addWidget(m_follow);
    logControls->addStretch(1);
    logLayout->addLayout(logControls);
    m_log = new QPlainTextEdit(logBox);
    m_log->setReadOnly(true);
    m_log->setProperty("mono", true);
    m_log->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_log->setMaximumBlockCount(20000);
    m_log->setPlaceholderText(tr("Select a service to read its journal."));
    logLayout->addWidget(m_log, 1);
    bottomLayout->addWidget(logBox, 1);

    splitter->addWidget(bottom);
    splitter->setSizes({ 340, 420 });

    // ── Wiring ───────────────────────────────────────────────────────────────
    m_timer = new QTimer(this);
    m_timer->setInterval(kRefreshMs);
    connect(m_timer, &QTimer::timeout, this, &ServicesPage::refresh);

    connect(m_scope, &QComboBox::currentIndexChanged, this, [this] {
        m_services.clear();
        m_table->setRowCount(0);
        refresh();
    });
    connect(m_filter, &QLineEdit::textChanged, this, &ServicesPage::applyFilter);
    connect(m_state, &QComboBox::currentIndexChanged, this, &ServicesPage::applyFilter);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, &ServicesPage::showDetails);
    for (QComboBox *box : { m_lines, m_priority })
        connect(box, &QComboBox::currentIndexChanged, this, &ServicesPage::reloadLog);
    for (QCheckBox *box : { m_thisBoot, m_follow })
        connect(box, &QCheckBox::toggled, this, &ServicesPage::reloadLog);

    // A start or stop shows up straight away rather than at the next tick.
    connect(m_ctx.runner, &CommandRunner::batchFinished, this, [this] {
        if (isVisible())
            refresh();
    });

    applyTheme();
    showDetails();
}

ServicesPage::~ServicesPage()
{
    stopFollowing();
}

bool ServicesPage::userScope() const
{
    return m_scope->currentIndex() == 1;
}

void ServicesPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    refresh();
    m_timer->start();
    if (m_follow->isChecked())
        reloadLog();
}

void ServicesPage::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_timer->stop();
    stopFollowing();
}

// ── Listing ──────────────────────────────────────────────────────────────────

void ServicesPage::refresh()
{
    if (m_busy)
        return;
    m_busy = true;
    QStringList args = SystemMonitor::systemctlListArgs();
    if (userScope())
        args.prepend(QStringLiteral("--user"));
    CommandRunner::captureAsync(this, QStringLiteral("systemctl"), args,
        [this](const QString &out) { onListed(out); });
}

void ServicesPage::onListed(const QString &listOutput)
{
    // list-units says which services exist; one `systemctl show` over all of
    // them then gives uptime, memory and the rest in a single call.
    QStringList units;
    for (const auto &u : SystemMonitor::parseSystemctlUnits(listOutput))
        if (u.load != QLatin1String("not-found"))   // referenced but not installed
            units << u.unit;
    if (units.isEmpty()) {
        m_busy = false;
        m_services.clear();
        m_summary->setText(tr("systemctl returned no services."));
        applyFilter();
        return;
    }
    QStringList args = SystemMonitor::systemctlShowArgs(units);
    if (userScope())
        args.prepend(QStringLiteral("--user"));
    CommandRunner::captureAsync(this, QStringLiteral("systemctl"), args, [this](const QString &out) {
        m_busy = false;
        m_services = SystemMonitor::parseSystemctlShow(out);

        const ThemeColors &c = Theme::colors();
        int running = 0, failed = 0;
        for (const auto &s : std::as_const(m_services)) {
            running += s.sub == QLatin1String("running");
            failed += isFailed(s);
        }
        m_summary->setText(tr("%1 running · %2")
                               .arg(running)
                               .arg(failed > 0 ? QStringLiteral("<span style='color:%1;"
                                                                "font-weight:700;'>%2</span>")
                                                     .arg(c.danger.name(),
                                                         tr("%n failed", nullptr, failed))
                                               : tr("none failed")));
        applyFilter();
    });
}

void ServicesPage::applyFilter()
{
    const auto *current = selected();
    const QString keep = current ? current->unit : m_shownUnit;
    const QString needle = m_filter->text().trimmed();
    const int state = m_state->currentIndex();
    const qint64 now = SystemMonitor::monotonicNowUs();

    QVector<const ServiceDetails *> shown;
    for (const auto &s : std::as_const(m_services)) {
        if ((state == 1 && !isRunning(s)) || (state == 2 && !isFailed(s))
            || (state == 3 && (isRunning(s) || isFailed(s))))
            continue;
        if (!needle.isEmpty() && !s.unit.contains(needle, Qt::CaseInsensitive)
            && !s.description.contains(needle, Qt::CaseInsensitive))
            continue;
        shown << &s;
    }
    // Failed first, then running, then the rest; alphabetical within each.
    auto rank = [](const ServiceDetails *s) { return isFailed(*s) ? 0 : isRunning(*s) ? 1 : 2; };
    std::stable_sort(shown.begin(), shown.end(), [&](auto *a, auto *b) {
        return rank(a) != rank(b) ? rank(a) < rank(b) : a->unit < b->unit;
    });

    // Rebuilt every few seconds; keep the selection without re-triggering the
    // details and journal.
    m_table->blockSignals(true);
    m_table->setRowCount(int(shown.size()));
    int reselect = -1;
    for (int row = 0; row < shown.size(); ++row) {
        const ServiceDetails &s = *shown.at(row);
        auto *name = new QTableWidgetItem(s.unit);
        name->setData(Qt::UserRole, s.unit);
        auto *stateItem = new QTableWidgetItem(Theme::dot(stateColour(s)), stateText(s));
        if (isFailed(s))
            stateItem->setForeground(Theme::colors().danger);
        auto *memory = new QTableWidgetItem(isRunning(s) ? bytes(s.memoryBytes) : QStringLiteral("—"));
        memory->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, 0, name);
        m_table->setItem(row, 1, stateItem);
        m_table->setItem(row, 2, new QTableWidgetItem(sinceText(s, now)));
        m_table->setItem(row, 3, new QTableWidgetItem(s.unitFileState));
        m_table->setItem(row, 4, memory);
        m_table->setItem(row, 5, new QTableWidgetItem(s.description));
        if (s.unit == keep)
            reselect = row;
    }
    for (int col = 0; col < 5; ++col)
        m_table->resizeColumnToContents(col);
    if (reselect >= 0)
        m_table->selectRow(reselect);
    else
        m_table->clearSelection();
    m_table->blockSignals(false);
    showDetails();
}

const ServiceDetails *ServicesPage::selected() const
{
    const auto rows = m_table->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return nullptr;
    auto *item = m_table->item(rows.first().row(), 0);
    if (!item)
        return nullptr;
    const QString unit = item->data(Qt::UserRole).toString();
    for (const auto &s : m_services)
        if (s.unit == unit)
            return &s;
    return nullptr;
}

// ── The selected service ─────────────────────────────────────────────────────

void ServicesPage::showDetails()
{
    const ThemeColors &c = Theme::colors();
    const ServiceDetails *s = selected();

    for (QPushButton *b : { m_start, m_stop, m_restart, m_reload, m_find })
        b->setEnabled(s != nullptr);
    if (!s) {
        m_title->setText(QStringLiteral("<span style='color:%1;'>%2</span>")
                             .arg(c.textMuted.name(), tr("No service selected")));
        m_details->clear();
        if (!m_shownUnit.isEmpty()) {
            m_shownUnit.clear();
            reloadLog();
        }
        return;
    }

    m_start->setEnabled(!isRunning(*s));
    m_stop->setEnabled(isRunning(*s));
    m_reload->setEnabled(isRunning(*s) && s->canReload);

    m_title->setText(QStringLiteral("<span style='font-size:12pt;font-weight:700;'>%1</span>"
                                    "<br><span style='color:%2;'>%3</span>")
                         .arg(s->unit.toHtmlEscaped(), c.textMuted.name(),
                             s->description.toHtmlEscaped()));

    QString rows;
    auto row = [&](const QString &label, const QString &valueHtml) {
        rows += QStringLiteral("<tr><td style='color:%1;padding:2px 14px 2px 0;'>%2</td>"
                               "<td style='padding:2px 0;'>%3</td></tr>")
                    .arg(c.textMuted.name(), label.toHtmlEscaped(), valueHtml);
    };
    QString state = QStringLiteral("<span style='color:%1;'>&#9679;</span> %2")
                        .arg(stateColour(*s).name(), stateText(*s).toHtmlEscaped());
    if (isFailed(*s) && !s->result.isEmpty() && s->result != QLatin1String("success"))
        state += tr(" — %1").arg(s->result.toHtmlEscaped());
    row(tr("State"), state);
    row(tr("Up for / since"), sinceText(*s, SystemMonitor::monotonicNowUs()).toHtmlEscaped());
    row(tr("Start-up"), s->unitFileState.isEmpty() ? QStringLiteral("—")
                                                   : s->unitFileState.toHtmlEscaped());
    if (s->mainPid > 0)
        row(tr("Main PID"), QString::number(s->mainPid));
    if (isRunning(*s)) {
        row(tr("Memory"), bytes(s->memoryBytes));
        if (s->cpuNs >= 0)
            row(tr("CPU time"), SystemMonitor::formatDuration(s->cpuNs / 1e9));
        if (s->tasks >= 0)
            row(tr("Tasks"), QString::number(s->tasks));
    }
    if (s->restarts > 0)
        row(tr("Restarts"), QString::number(s->restarts));
    if (!s->fragmentPath.isEmpty())
        row(tr("Unit file"), QStringLiteral("<code>%1</code>").arg(s->fragmentPath.toHtmlEscaped()));
    m_details->setText(QStringLiteral("<table>%1</table>").arg(rows));

    if (s->unit != m_shownUnit) {
        m_shownUnit = s->unit;
        reloadLog();
    }
}

void ServicesPage::stopFollowing()
{
    if (!m_journal)
        return;
    m_journal->disconnect(this);
    m_journal->kill();
    m_journal->waitForFinished(1000);
    m_journal->deleteLater();
    m_journal = nullptr;
}

void ServicesPage::reloadLog()
{
    stopFollowing();
    m_log->clear();
    if (m_shownUnit.isEmpty())
        return;

    QStringList args{ userScope() ? QStringLiteral("--user-unit") : QStringLiteral("--unit"),
        m_shownUnit, QStringLiteral("--lines"), m_lines->currentData().toString(),
        QStringLiteral("--no-pager"), QStringLiteral("--output=short-iso") };
    const QString priority = m_priority->currentData().toString();
    if (!priority.isEmpty())
        args << QStringLiteral("--priority=%1").arg(priority);
    if (m_thisBoot->isChecked())
        args << QStringLiteral("--boot");
    if (m_follow->isChecked() && isVisible())
        args << QStringLiteral("--follow");

    m_journal = new QProcess(this);
    m_journal->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_journal, &QProcess::readyReadStandardOutput, this, [this] {
        // Stay at the bottom if the reader is there; leave them be if they
        // scrolled up to read something.
        QScrollBar *bar = m_log->verticalScrollBar();
        const bool atBottom = bar->value() >= bar->maximum() - 2;
        m_log->moveCursor(QTextCursor::End);
        m_log->insertPlainText(QString::fromUtf8(m_journal->readAllStandardOutput()));
        if (atBottom)
            bar->setValue(bar->maximum());
    });
    connect(m_journal, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart)
            m_log->setPlainText(tr("journalctl could not be started."));
    });
    m_journal->start(QStringLiteral("journalctl"), args);
}

void ServicesPage::runAction(const QString &verb)
{
    const ServiceDetails *s = selected();
    if (!s)
        return;
    CommandRunner::Step step;
    step.label = QStringLiteral("%1 %2").arg(verb, s->unit);
    step.program = QStringLiteral("systemctl");
    if (userScope())
        step.args << QStringLiteral("--user");
    step.args << verb << s->unit;
    step.privilege = userScope() ? CommandRunner::AsUser : CommandRunner::AsRoot;

    // Starting is harmless; stopping or restarting something like the display
    // manager is not, so those ask first.
    if (verb == QLatin1String("stop") || verb == QLatin1String("restart")) {
        const auto answer = QMessageBox::question(this, tr("Service"),
            tr("Run this now?\n\n%1").arg(m_ctx.runner->commandLine(step)),
            QMessageBox::Yes | QMessageBox::No,
            verb == QLatin1String("stop") ? QMessageBox::No : QMessageBox::Yes);
        if (answer != QMessageBox::Yes)
            return;
    }
    if (!m_ctx.runner->run(step))
        emit statusMessage(tr("Another command is still running."));
}

void ServicesPage::findInConfiguration()
{
    const ServiceDetails *s = selected();
    if (!s || !m_ctx.project || !m_ctx.project->isOpen())
        return;

    // "getty@tty1.service" → "getty". The NixOS option is usually named after
    // the unit; where it is not (sshd ↔ services.openssh) nothing is found.
    // ponytail: name match only, add an alias table if the misses annoy.
    const QString stem = s->unit.section(QLatin1Char('.'), 0, 0).section(QLatin1Char('@'), 0, 0);
    const QRegularExpression re(QStringLiteral(R"(^(services|systemd\.services|systemd\.user\.services)\.("?)%1\2(\.|$))")
                                    .arg(QRegularExpression::escape(stem)));

    QStringList files;
    for (const HostInfo &h : m_ctx.project->hosts())
        files << h.entryFile;
    for (const ModuleInfo &m : m_ctx.project->modules())
        files << m.absPath;
    for (const QString &path : std::as_const(files)) {
        NixFile *f = m_ctx.project->file(path);
        if (!f)
            continue;
        for (const AttrEntry &a : f->attrs()) {
            if (re.match(a.path).hasMatch()) {
                emit openFileRequested(path, a.line + 1);
                return;
            }
        }
    }
    emit statusMessage(tr("Nothing in this configuration sets services.%1 or "
                          "systemd.services.%1.")
                           .arg(stem));
}

void ServicesPage::applyTheme()
{
    m_start->setIcon(Theme::icon(QStringLiteral("run")));
    m_stop->setIcon(Theme::icon(QStringLiteral("stop")));
    m_restart->setIcon(Theme::icon(QStringLiteral("reload")));
    m_reload->setIcon(Theme::icon(QStringLiteral("reload")));
    m_find->setIcon(Theme::icon(QStringLiteral("search")));
    applyFilter();
}

} // namespace nixm
