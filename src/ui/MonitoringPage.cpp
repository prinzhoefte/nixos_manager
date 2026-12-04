#include "MonitoringPage.h"

#include "Theme.h"
#include "core/CommandRunner.h"

#include <QClipboard>
#include <QFutureWatcher>
#include <QtConcurrent>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDateTime>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <functional>

namespace nixm {

namespace {

constexpr int kHistory = 90;          // samples kept per trend
constexpr int kFastMs = 2000;         // CPU, memory, network, GPUs, sensors
constexpr int kSlowMs = 15000;        // drives and services

QString bytes(qint64 n)
{
    return QLocale().formattedDataSize(qMax<qint64>(n, 0), 1);
}

/// Meter fill by severity: brand blue, amber from 80 %, red from 92 %.
QColor severityColour(double fraction)
{
    const ThemeColors &c = Theme::colors();
    if (fraction >= 0.92)
        return c.danger;
    if (fraction >= 0.80)
        return c.amber;
    return c.brand;
}

/// Runs `work` on the thread pool and hands its result to `done` on the GUI
/// thread. `context` owns the watcher, so the result is dropped if it is gone.
template <typename T>
void runInBackground(QObject *context, std::function<T()> work,
    std::function<void(const T &)> done)
{
    auto *watcher = new QFutureWatcher<T>(context);
    QObject::connect(watcher, &QFutureWatcherBase::finished, context, [watcher, done] {
        done(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(std::move(work)));
}

QLabel *mutedLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setEnabled(false);
    return label;
}

} // namespace

// ── Sparkline ────────────────────────────────────────────────────────────────

/// One series, drawn as a 2px line over a faint area, newest sample on the
/// right. Hovering names the value under the pointer.
class Sparkline : public QWidget
{
public:
    explicit Sparkline(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setMinimumHeight(38);
        setMouseTracking(true);
    }

    /// `ceiling` > 0 fixes the top of the scale (100 for percentages);
    /// otherwise it follows the largest sample.
    void setCeiling(double ceiling) { m_ceiling = ceiling; }
    void setFormatter(std::function<QString(double)> f) { m_format = std::move(f); }

    void push(double value)
    {
        m_values << value;
        while (m_values.size() > kHistory)
            m_values.removeFirst();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const ThemeColors &c = Theme::colors();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QRectF area = QRectF(rect()).adjusted(1, 3, -4, -1);
        // A recessive baseline across the whole window, so a trend that has
        // only just started still reads as a chart filling from the right.
        p.setPen(QPen(c.line, 1));
        p.drawLine(QPointF(area.left(), area.bottom()), QPointF(area.right(), area.bottom()));
        if (m_values.size() < 2)
            return;
        const double top = scaleTop();

        QPainterPath line;
        for (int i = 0; i < m_values.size(); ++i) {
            const QPointF pt = pointFor(i, area, top);
            if (i == 0)
                line.moveTo(pt);
            else
                line.lineTo(pt);
        }
        QPainterPath fill = line;
        fill.lineTo(pointFor(m_values.size() - 1, area, top).x(), area.bottom());
        fill.lineTo(pointFor(0, area, top).x(), area.bottom());
        fill.closeSubpath();

        QColor wash = c.brand;
        wash.setAlphaF(0.14f);
        p.fillPath(fill, wash);
        p.setPen(QPen(c.brand, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(line);

        // The current value, ringed in the surface colour so it stands off the line.
        const QPointF last = pointFor(m_values.size() - 1, area, top);
        p.setPen(QPen(c.surface, 2));
        p.setBrush(c.brand);
        p.drawEllipse(last, 3.5, 3.5);

        if (m_hover >= 0) {
            const QPointF h = pointFor(m_hover, area, top);
            QColor guide = c.textMuted;
            guide.setAlphaF(0.5f);
            p.setPen(QPen(guide, 1));
            p.drawLine(QPointF(h.x(), area.top()), QPointF(h.x(), area.bottom()));
            p.setPen(QPen(c.surface, 2));
            p.drawEllipse(h, 3.5, 3.5);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_values.size() < 2)
            return;
        const QRectF area = QRectF(rect()).adjusted(1, 3, -4, -1);
        const double step = area.width() / (kHistory - 1);
        const int offset = kHistory - int(m_values.size());
        const int index = qBound(0, int(std::lround((event->position().x() - area.left()) / step))
                - offset, int(m_values.size()) - 1);
        m_hover = index;
        const int secondsAgo = (int(m_values.size()) - 1 - index) * kFastMs / 1000;
        const QString value = m_format ? m_format(m_values.at(index)) : QString::number(m_values.at(index));
        QToolTip::showText(event->globalPosition().toPoint(),
            secondsAgo == 0 ? tr("%1 now").arg(value) : tr("%1, %2 s ago").arg(value).arg(secondsAgo),
            this);
        update();
    }

    void leaveEvent(QEvent *) override
    {
        m_hover = -1;
        update();
    }

private:
    double scaleTop() const
    {
        if (m_ceiling > 0)
            return m_ceiling;
        const double max = *std::max_element(m_values.cbegin(), m_values.cend());
        return max > 0 ? max * 1.15 : 1;
    }

    /// Samples fill the width from the right, so a young trend grows leftwards.
    QPointF pointFor(int i, const QRectF &area, double top) const
    {
        const double step = area.width() / (kHistory - 1);
        const int offset = kHistory - int(m_values.size());
        const double y = area.bottom() - area.height() * qBound(0.0, m_values.at(i) / top, 1.0);
        return { area.left() + (i + offset) * step, y };
    }

    QVector<double> m_values;
    double m_ceiling = 0;
    int m_hover = -1;
    std::function<QString(double)> m_format;
};

// ── Meter list ───────────────────────────────────────────────────────────────

/// Rows of name · bar · figure, the bars aligned. Rows are reused while their
/// number stays the same, so updating does not flicker.
class MeterList : public QWidget
{
public:
    struct Row {
        QString name;
        QString detail;      ///< muted second line under the name, optional
        double fraction = 0; ///< 0–1
        QString figure;
    };

    explicit MeterList(int columns, QWidget *parent = nullptr)
        : QWidget(parent)
        , m_columns(columns)
    {
        m_grid = new QGridLayout(this);
        m_grid->setContentsMargins(0, 0, 0, 0);
        m_grid->setHorizontalSpacing(10);
        m_grid->setVerticalSpacing(7);
    }

    void setEmptyText(const QString &text) { m_emptyText = text; }

    void setRows(const QVector<Row> &rows)
    {
        if (rows.size() != m_rows.size() || rows.isEmpty())
            rebuild(int(rows.size()));
        for (int i = 0; i < rows.size(); ++i) {
            const Row &r = rows.at(i);
            Widgets &w = m_rows[i];
            w.name->setText(r.detail.isEmpty()
                    ? r.name.toHtmlEscaped()
                    : QStringLiteral("%1<br><span style='color:%2;font-size:8pt;'>%3</span>")
                          .arg(r.name.toHtmlEscaped(), Theme::colors().textMuted.name(),
                              r.detail.toHtmlEscaped()));
            w.bar->setFraction(r.fraction);
            w.bar->setToolTip(QStringLiteral("%1: %2").arg(r.name, r.figure));
            w.figure->setText(r.figure);
        }
    }

private:
    class Bar : public QWidget
    {
    public:
        using QWidget::QWidget;
        void setFraction(double f)
        {
            m_fraction = qBound(0.0, f, 1.0);
            update();
        }
        QSize sizeHint() const override { return { 120, 8 }; }

    protected:
        void paintEvent(QPaintEvent *) override
        {
            QPainter p(this);
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setPen(Qt::NoPen);
            const QRectF track(0, (height() - 8) / 2.0, width(), 8);
            // The track is a pale step of the same blue, so the whole bar reads
            // as one scale.
            QColor pale = Theme::colors().brand;
            pale.setAlphaF(0.16f);
            p.setBrush(pale);
            p.drawRoundedRect(track, 4, 4);
            if (m_fraction > 0) {
                p.setBrush(severityColour(m_fraction));
                p.drawRoundedRect(QRectF(track.left(), track.top(),
                                      qMax(8.0, track.width() * m_fraction), track.height()),
                    4, 4);
            }
        }

    private:
        double m_fraction = 0;
    };

    struct Widgets {
        QLabel *name = nullptr;
        Bar *bar = nullptr;
        QLabel *figure = nullptr;
    };

    void rebuild(int count)
    {
        while (QLayoutItem *item = m_grid->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        m_rows.clear();
        if (count == 0) {
            m_grid->addWidget(mutedLabel(m_emptyText, this), 0, 0);
            return;
        }
        const int perColumn = (count + m_columns - 1) / m_columns;
        for (int i = 0; i < count; ++i) {
            const int row = i % perColumn;
            const int col = (i / perColumn) * 3;
            Widgets w;
            w.name = new QLabel(this);
            w.name->setTextFormat(Qt::RichText);
            w.bar = new Bar(this);
            w.bar->setMinimumWidth(80);
            w.figure = new QLabel(this);
            w.figure->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            w.figure->setMinimumWidth(QFontMetrics(font()).horizontalAdvance(
                QStringLiteral("000.0 GiB of 000.0 GiB")) / 2);
            m_grid->addWidget(w.name, row, col);
            m_grid->addWidget(w.bar, row, col + 1);
            m_grid->addWidget(w.figure, row, col + 2);
            m_grid->setColumnStretch(col + 1, 1);
            m_rows << w;
        }
    }

    int m_columns = 1;
    QGridLayout *m_grid = nullptr;
    QVector<Widgets> m_rows;
    QString m_emptyText;
};

// ── Page ─────────────────────────────────────────────────────────────────────

MonitoringPage::MonitoringPage(const AppContext &ctx, QWidget *parent)
    : QWidget(parent)
    , m_ctx(ctx)
{
    m_nvidiaSmi = QStandardPaths::findExecutable(QStringLiteral("nvidia-smi"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    auto *content = new QWidget(scroll);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(10);

    // ── This machine ─────────────────────────────────────────────────────────
    m_machine = new QLabel(content);
    m_machine->setTextFormat(Qt::RichText);
    m_machine->setWordWrap(true);
    m_machine->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_machine);

    // ── Headline tiles ───────────────────────────────────────────────────────
    m_tileGrid = new QGridLayout;
    m_tileGrid->setSpacing(10);
    layout->addLayout(m_tileGrid);

    auto percent = [](double v) { return QStringLiteral("%1 %").arg(v, 0, 'f', 0); };
    auto rate = [](double v) { return bytes(qint64(v)) + QStringLiteral("/s"); };

    m_cpuTile = makeTile(tr("CPU"), true);
    m_cpuTile.trend->setCeiling(100);
    m_cpuTile.trend->setFormatter(percent);
    addTile(m_cpuTile);
    m_memTile = makeTile(tr("Memory"), true);
    m_memTile.trend->setCeiling(100);
    m_memTile.trend->setFormatter(percent);
    addTile(m_memTile);
    m_downTile = makeTile(tr("Network download"), true);
    m_downTile.trend->setFormatter(rate);
    addTile(m_downTile);
    m_upTile = makeTile(tr("Network upload"), true);
    m_upTile.trend->setFormatter(rate);
    addTile(m_upTile);
    m_servicesTile = makeTile(tr("Services"), false);
    m_servicesTile.detail->setTextFormat(Qt::RichText);
    m_servicesTile.detail->setEnabled(true);
    connect(m_servicesTile.detail, &QLabel::linkActivated, this,
        &MonitoringPage::servicesRequested);
    addTile(m_servicesTile);

    // ── Cores and sensors ────────────────────────────────────────────────────
    const int threads = qMax(1, SystemMonitor::readMachineInfo().threads);
    auto *middle = new QHBoxLayout;
    middle->setSpacing(10);
    auto *coresBox = new QGroupBox(tr("CPU threads"), content);
    auto *coresLayout = new QVBoxLayout(coresBox);
    m_cores = new MeterList(threads > 24 ? 3 : threads > 8 ? 2 : 1, coresBox);
    coresLayout->addWidget(m_cores);
    coresLayout->addStretch(1);
    middle->addWidget(coresBox, 3);

    auto *sensorsBox = new QGroupBox(tr("Temperatures and power"), content);
    auto *sensorsLayout = new QVBoxLayout(sensorsBox);
    m_sensors = new MeterList(1, sensorsBox);
    m_sensors->setEmptyText(tr("No temperature sensors are exposed under /sys/class/hwmon."));
    sensorsLayout->addWidget(m_sensors);
    sensorsLayout->addStretch(1);
    middle->addWidget(sensorsBox, 2);

    auto *drivesBox = new QGroupBox(tr("Drives"), content);
    auto *drivesLayout = new QVBoxLayout(drivesBox);
    m_drives = new MeterList(1, drivesBox);
    drivesLayout->addWidget(m_drives);
    drivesLayout->addStretch(1);
    layout->addLayout(middle);
    layout->addWidget(drivesBox);

    // ── Processes ────────────────────────────────────────────────────────────
    auto *procBox = new QGroupBox(tr("Processes"), content);
    auto *procLayout = new QVBoxLayout(procBox);
    auto *procBar = new QHBoxLayout;
    m_processFilter = new QLineEdit(procBox);
    m_processFilter->setPlaceholderText(tr("Filter by name, PID or user…"));
    m_processFilter->setClearButtonEnabled(true);
    connect(m_processFilter, &QLineEdit::textChanged, this, &MonitoringPage::renderProcesses);
    procBar->addWidget(m_processFilter, 1);
    m_processCount = mutedLabel(QString(), procBox);
    procBar->addWidget(m_processCount);
    procBar->addSpacing(12);
    m_endProcess = new QPushButton(tr("End process"), procBox);
    m_endProcess->setToolTip(tr("Ask the selected processes to quit (SIGTERM) · Delete"));
    connect(m_endProcess, &QPushButton::clicked, this, [this] { signalSelected(SIGTERM); });
    procBar->addWidget(m_endProcess);
    m_killProcess = new QPushButton(tr("Kill"), procBox);
    m_killProcess->setProperty("danger", true);
    m_killProcess->setToolTip(
        tr("Stop the selected processes at once (SIGKILL); unsaved work is lost · Shift+Delete"));
    connect(m_killProcess, &QPushButton::clicked, this, [this] { signalSelected(SIGKILL); });
    procBar->addWidget(m_killProcess);
    procLayout->addLayout(procBar);

    m_processes = new QTableWidget(0, 6, procBox);
    m_processes->setHorizontalHeaderLabels(
        { tr("PID"), tr("Process"), tr("User"), tr("CPU"), tr("Memory"), tr("Network") });
    m_processes->horizontalHeaderItem(5)->setToolTip(
        tr("Download plus upload over TCP, excluding loopback. Shown as — for processes "
           "of other users, whose sockets are only visible to root."));
    m_processes->verticalHeader()->setVisible(false);
    m_processes->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_processes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_processes->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_processes->setAlternatingRowColors(true);
    m_processes->setContextMenuPolicy(Qt::CustomContextMenu);
    auto *header = m_processes->horizontalHeader();
    // Not ResizeToContents: that re-measures every row on each cell change,
    // which for a few hundred processes took longer than the refresh interval
    // and pinned the GUI thread. renderProcesses() fits the columns once.
    header->setSectionResizeMode(QHeaderView::Interactive);
    header->setSectionResizeMode(1, QHeaderView::Stretch);
    header->setSectionsClickable(true);
    header->setSortIndicatorShown(true);
    header->setSortIndicator(m_sortColumn, m_sortOrder);
    connect(header, &QHeaderView::sectionClicked, this, [this](int column) {
        if (column == m_sortColumn) {
            m_sortOrder = m_sortOrder == Qt::AscendingOrder ? Qt::DescendingOrder : Qt::AscendingOrder;
        } else {
            m_sortColumn = column;
            // Text reads A→Z, numbers biggest first.
            m_sortOrder = (column == 1 || column == 2) ? Qt::AscendingOrder : Qt::DescendingOrder;
        }
        m_processes->horizontalHeader()->setSortIndicator(m_sortColumn, m_sortOrder);
        renderProcesses();
    });
    connect(m_processes, &QTableWidget::itemSelectionChanged, this,
        &MonitoringPage::updateProcessButtons);
    connect(m_processes, &QWidget::customContextMenuRequested, this,
        &MonitoringPage::showProcessMenu);
    m_processes->setMinimumHeight(420);
    procLayout->addWidget(m_processes);
    layout->addWidget(procBox);

    auto *endKey = new QShortcut(QKeySequence::Delete, m_processes);
    endKey->setContext(Qt::WidgetShortcut);
    connect(endKey, &QShortcut::activated, this, [this] { signalSelected(SIGTERM); });
    auto *killKey = new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Delete), m_processes);
    killKey->setContext(Qt::WidgetShortcut);
    connect(killKey, &QShortcut::activated, this, [this] { signalSelected(SIGKILL); });
    updateProcessButtons();

    layout->addStretch(1);

    scroll->setWidget(content);
    root->addWidget(scroll);

    m_fastTimer = new QTimer(this);
    m_fastTimer->setInterval(kFastMs);
    connect(m_fastTimer, &QTimer::timeout, this, &MonitoringPage::sampleFast);
    m_slowTimer = new QTimer(this);
    m_slowTimer->setInterval(kSlowMs);
    connect(m_slowTimer, &QTimer::timeout, this, &MonitoringPage::sampleSlow);
}

MonitoringPage::Tile MonitoringPage::makeTile(const QString &label, bool withTrend)
{
    Tile t;
    auto *frame = new QFrame(this);
    frame->setProperty("tile", true);
    auto *v = new QVBoxLayout(frame);
    v->setContentsMargins(14, 11, 14, 11);
    v->setSpacing(2);
    auto *caption = new QLabel(label, frame);
    Theme::makeEyebrow(caption);
    v->addWidget(caption);
    t.value = new QLabel(QStringLiteral("—"), frame);
    QFont big = t.value->font();
    big.setPointSizeF(big.pointSizeF() * 1.6);
    big.setWeight(QFont::DemiBold);
    t.value->setFont(big);
    t.value->setTextFormat(Qt::RichText);
    v->addWidget(t.value);
    t.detail = mutedLabel(QString(), frame);
    t.detail->setWordWrap(true);
    v->addWidget(t.detail);
    if (withTrend) {
        t.trend = new Sparkline(frame);
        v->addWidget(t.trend);
    } else {
        v->addStretch(1);
    }
    t.frame = frame;
    return t;
}

void MonitoringPage::addTile(const Tile &tile)
{
    constexpr int kColumns = 5;
    m_tileGrid->addWidget(tile.frame, m_tileCount / kColumns, m_tileCount % kColumns);
    m_tileGrid->setColumnStretch(m_tileCount % kColumns, 1);
    ++m_tileCount;
}

void MonitoringPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    sampleFast();
    sampleSlow();
    // Rates need two samples; take the second one soon rather than in 2 s.
    QTimer::singleShot(500, this, &MonitoringPage::sampleFast);
    m_fastTimer->start();
    m_slowTimer->start();
}

void MonitoringPage::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_fastTimer->stop();
    m_slowTimer->stop();
}

// ── Sampling ─────────────────────────────────────────────────────────────────

void MonitoringPage::sampleFast()
{
    // Reading a few hundred /proc and /sys files takes tens of milliseconds,
    // so it happens off the GUI thread; only the widgets are updated here.
    if (m_sampling)
        return;
    m_sampling = true;
    runInBackground<SystemMonitor::Snapshot>(this, &SystemMonitor::takeSnapshot,
        [this](const SystemMonitor::Snapshot &snapshot) {
            m_sampling = false;
            showSnapshot(snapshot);
        });
}

void MonitoringPage::showSnapshot(const SystemMonitor::Snapshot &snapshot)
{
    using namespace SystemMonitor;
    const ThemeColors &c = Theme::colors();
    const MachineInfo &info = snapshot.machine;

    // This machine.
    QStringList facts;
    if (!info.nixosVersion.isEmpty())
        facts << tr("NixOS %1").arg(info.nixosVersion);
    facts << tr("kernel %1").arg(info.kernel);
    if (!info.cpuModel.isEmpty())
        facts << tr("%1 (%n thread(s))", nullptr, info.threads).arg(info.cpuModel);
    facts << tr("up %1").arg(formatDuration(info.uptimeSeconds));
    for (const Battery &b : snapshot.batteries)
        facts << tr("battery %1 % (%2)").arg(b.percent).arg(b.status.toLower());
    m_machine->setText(QStringLiteral("<span style='font-size:13pt;font-weight:700;color:%1;'>%2"
                                      "</span>&nbsp;&nbsp;<span style='color:%3;'>%4</span>")
                           .arg(c.text.name(), info.hostName.toHtmlEscaped(), c.textMuted.name(),
                               facts.join(QStringLiteral(" · ")).toHtmlEscaped()));

    // CPU.
    const auto &cpu = snapshot.cpu;
    quint64 ticksDelta = 0;
    if (!cpu.isEmpty() && m_lastCpu.size() == cpu.size()) {
        const double total = cpuPercent(m_lastCpu.at(0), cpu.at(0));
        ticksDelta = cpu.at(0).total - m_lastCpu.at(0).total;
        m_cpuTile.value->setText(QStringLiteral("%1 %").arg(total, 0, 'f', 0));
        m_cpuTile.trend->push(total);

        QVector<MeterList::Row> rows;
        for (int i = 1; i < cpu.size(); ++i) {
            const double pct = cpuPercent(m_lastCpu.at(i), cpu.at(i));
            rows << MeterList::Row{ tr("cpu%1").arg(i - 1), QString(), pct / 100.0,
                QStringLiteral("%1 %").arg(pct, 0, 'f', 0) };
        }
        m_cores->setRows(rows);
    }
    m_cpuTile.detail->setText(tr("load %1 · %2 · %3")
                                  .arg(info.load1, 0, 'f', 2)
                                  .arg(info.load5, 0, 'f', 2)
                                  .arg(info.load15, 0, 'f', 2));
    m_lastCpu = cpu;

    // Memory.
    const MemInfo &mem = snapshot.memory;
    if (mem.total > 0) {
        const double pct = 100.0 * mem.used() / mem.total;
        m_memTile.value->setText(QStringLiteral("%1 %").arg(pct, 0, 'f', 0));
        m_memTile.trend->push(pct);
        QString detail = tr("%1 of %2").arg(bytes(mem.used()), bytes(mem.total));
        if (mem.swapTotal > 0)
            detail += tr(" · swap %1 of %2").arg(bytes(mem.swapUsed()), bytes(mem.swapTotal));
        m_memTile.detail->setText(detail);
    }

    // Network.
    const NetTotals &net = snapshot.network;
    const qint64 now = snapshot.takenAtMs;
    if (m_lastNetAt > 0 && now > m_lastNetAt && net.rx >= m_lastNet.rx && net.tx >= m_lastNet.tx) {
        const double seconds = (now - m_lastNetAt) / 1000.0;
        const double down = (net.rx - m_lastNet.rx) / seconds;
        const double up = (net.tx - m_lastNet.tx) / seconds;
        m_downTile.value->setText(bytes(qint64(down)) + QStringLiteral("/s"));
        m_upTile.value->setText(bytes(qint64(up)) + QStringLiteral("/s"));
        m_downTile.trend->push(down);
        m_upTile.trend->push(up);
    }
    m_downTile.detail->setText(tr("%1 since boot").arg(bytes(qint64(net.rx))));
    m_upTile.detail->setText(tr("%1 since boot").arg(bytes(qint64(net.tx))));
    m_lastNet = net;
    m_lastNetAt = now;

    // GPUs: sysfs from the snapshot, NVIDIA through nvidia-smi without blocking.
    updateGpus(snapshot.gpus);
    if (!m_nvidiaSmi.isEmpty() && !m_nvidiaBusy) {
        m_nvidiaBusy = true;
        CommandRunner::captureAsync(this, m_nvidiaSmi, nvidiaSmiArgs(), [this](const QString &out) {
            m_nvidiaBusy = false;
            updateGpus(parseNvidiaSmi(out));
        });
    }

    // Sensors.
    QVector<MeterList::Row> sensorRows;
    for (const Sensor &s : snapshot.sensors) {
        const double ceiling = s.critical > 0 ? s.critical : 100.0;
        sensorRows << MeterList::Row{ s.label, QString(), s.celsius / ceiling,
            QStringLiteral("%1 °C").arg(s.celsius, 0, 'f', 0) };
    }
    for (const Battery &b : snapshot.batteries) {
        if (b.percent >= 0)
            sensorRows << MeterList::Row{ tr("Battery %1").arg(b.name), b.status,
                // A full battery is good news, so the bar shows what is used up.
                (100 - b.percent) / 100.0, QStringLiteral("%1 %").arg(b.percent) };
    }
    m_sensors->setRows(sensorRows);

    updateProcesses(snapshot, ticksDelta);
}

void MonitoringPage::updateGpus(const QVector<SystemMonitor::GpuInfo> &gpus)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto &g : gpus) {
        int utilisation = g.utilisation;
        if (g.rc6ResidencyMs >= 0) {
            // Intel: busy is whatever part of the interval the GPU was not idle.
            const auto last = m_rc6.value(g.id, { -1, 0 });
            m_rc6.insert(g.id, { g.rc6ResidencyMs, now });
            if (last.first < 0 || now <= last.second)
                continue;
            const double idle = double(g.rc6ResidencyMs - last.first) / double(now - last.second);
            utilisation = int(qBound(0.0, 100.0 * (1.0 - idle), 100.0));
        }

        if (!m_gpuTiles.contains(g.id)) {
            Tile t = makeTile(g.name, true);
            t.trend->setCeiling(100);
            t.trend->setFormatter([](double v) { return QStringLiteral("%1 %").arg(v, 0, 'f', 0); });
            addTile(t);
            m_gpuTiles.insert(g.id, t);
        }
        Tile &t = m_gpuTiles[g.id];
        if (utilisation >= 0) {
            t.value->setText(QStringLiteral("%1 %").arg(utilisation));
            t.trend->push(utilisation);
        }
        QStringList detail;
        if (g.memTotal > 0)
            detail << tr("VRAM %1 of %2").arg(bytes(g.memUsed), bytes(g.memTotal));
        if (g.temperature > 0)
            detail << QStringLiteral("%1 °C").arg(g.temperature);
        t.detail->setText(detail.join(QStringLiteral(" · ")));
    }
}

void MonitoringPage::updateProcesses(const SystemMonitor::Snapshot &snapshot,
    quint64 totalTicksDelta)
{
    const auto &procs = snapshot.processes;
    if (totalTicksDelta == 0) {
        if (m_lastProcs.isEmpty()) {
            m_lastProcs = procs;
            m_lastSockets = snapshot.sockets;
            m_lastSocketsAt = snapshot.takenAtMs;
        }
        return;
    }

    // Network: what each socket moved since the last sample. A socket new
    // since then counts in full; one shared by a parent and its children
    // (after fork) counts once, for the lowest PID.
    const double seconds = qMax<qint64>(1, snapshot.takenAtMs - m_lastSocketsAt) / 1000.0;
    QHash<int, SystemMonitor::SocketBytes> netRate;
    QSet<quint64> counted;
    QList<int> netPids = snapshot.processSockets.keys();
    std::sort(netPids.begin(), netPids.end());
    for (int pid : std::as_const(netPids)) {
        SystemMonitor::SocketBytes &sum = netRate[pid];
        for (quint64 inode : snapshot.processSockets.value(pid)) {
            const auto now = snapshot.sockets.find(inode);
            if (now == snapshot.sockets.cend() || counted.contains(inode))
                continue;
            counted.insert(inode);
            const SystemMonitor::SocketBytes before = m_lastSockets.value(inode);
            sum.rx += now->rx - qMin(now->rx, before.rx);
            sum.tx += now->tx - qMin(now->tx, before.tx);
        }
    }
    m_lastSockets = snapshot.sockets;
    m_lastSocketsAt = snapshot.takenAtMs;

    const int threads = qMax(1, int(m_lastCpu.size()) - 1);
    // Like top: 100 % is one fully busy thread.
    const double perThread = double(totalTicksDelta) / threads;
    m_procRows.clear();
    m_procRows.reserve(procs.size());
    for (auto it = procs.cbegin(); it != procs.cend(); ++it) {
        const auto last = m_lastProcs.find(it.key());
        const quint64 before = last == m_lastProcs.cend() ? it->ticks : last->ticks;
        const double cpu = 100.0 * double(it->ticks - qMin(it->ticks, before)) / perThread;
        const auto net = netRate.constFind(it.key());
        const bool known = net != netRate.cend();
        m_procRows << ProcRow{ it.key(), it->name, snapshot.users.value(it.key()), cpu,
            it->rssBytes, known ? net->rx / seconds : -1, known ? net->tx / seconds : -1 };
    }
    m_lastProcs = procs;
    renderProcesses();
}

void MonitoringPage::renderProcesses()
{
    const QString needle = m_processFilter->text().trimmed();
    QVector<const ProcRow *> rows;
    rows.reserve(m_procRows.size());
    for (const ProcRow &r : std::as_const(m_procRows)) {
        if (needle.isEmpty() || r.name.contains(needle, Qt::CaseInsensitive)
            || r.user.contains(needle, Qt::CaseInsensitive)
            || QString::number(r.pid).startsWith(needle))
            rows << &r;
    }

    const int col = m_sortColumn;
    const bool asc = m_sortOrder == Qt::AscendingOrder;
    std::stable_sort(rows.begin(), rows.end(), [col, asc](const ProcRow *a, const ProcRow *b) {
        int c = 0;
        switch (col) {
        case 0: c = a->pid < b->pid ? -1 : a->pid > b->pid; break;
        case 1: c = a->name.compare(b->name, Qt::CaseInsensitive); break;
        case 2: c = a->user.compare(b->user, Qt::CaseInsensitive); break;
        case 3: c = a->cpu < b->cpu ? -1 : a->cpu > b->cpu; break;
        case 4: c = a->rss < b->rss ? -1 : a->rss > b->rss; break;
        case 5: c = a->net() < b->net() ? -1 : a->net() > b->net(); break;
        }
        if (c == 0)   // ties: the bigger memory user first, then PID
            c = a->rss != b->rss ? (a->rss < b->rss ? 1 : -1) : (a->pid < b->pid ? -1 : 1);
        else if (!asc)
            c = -c;
        return c < 0;
    });

    // Rows move between samples, so the selection follows PIDs, not rows.
    const QList<int> selected = selectedPids();
    const QSet<int> keep(selected.cbegin(), selected.cend());
    const QTableWidgetItem *currentItem = m_processes->currentItem();
    const int currentPid = currentItem
        ? m_processes->item(currentItem->row(), 0)->data(Qt::UserRole).toInt()
        : -1;

    QSignalBlocker block(m_processes);
    m_processes->setUpdatesEnabled(false);
    m_processes->clearSelection();
    m_processes->setRowCount(int(rows.size()));
    QItemSelection selection;
    int currentRow = -1;
    for (int i = 0; i < rows.size(); ++i) {
        const ProcRow &r = *rows.at(i);
        auto set = [&](int column, const QString &text, bool right) {
            QTableWidgetItem *item = m_processes->item(i, column);
            if (!item) {
                item = new QTableWidgetItem;
                if (right)
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                m_processes->setItem(i, column, item);
            }
            item->setText(text);
        };
        set(0, QString::number(r.pid), true);
        m_processes->item(i, 0)->setData(Qt::UserRole, r.pid);
        set(1, r.name, false);
        set(2, r.user, false);
        set(3, QStringLiteral("%1 %").arg(r.cpu, 0, 'f', 1), true);
        set(4, r.rss > 0 ? bytes(r.rss) : QStringLiteral("—"), true);   // kernel threads have none
        if (r.netRx < 0) {
            set(5, QStringLiteral("—"), true);
            m_processes->item(i, 5)->setToolTip(QString());
        } else {
            set(5, bytes(qint64(r.net())) + QStringLiteral("/s"), true);
            m_processes->item(i, 5)->setToolTip(tr("↓ %1/s · ↑ %2/s")
                    .arg(bytes(qint64(r.netRx)), bytes(qint64(r.netTx))));
        }
        if (keep.contains(r.pid)) {
            const QModelIndex left = m_processes->model()->index(i, 0);
            const QModelIndex right = m_processes->model()->index(i, 5);
            selection.select(left, right);
        }
        if (r.pid == currentPid)
            currentRow = i;
    }
    if (currentRow >= 0)
        m_processes->selectionModel()->setCurrentIndex(
            m_processes->model()->index(currentRow, 0), QItemSelectionModel::NoUpdate);
    m_processes->selectionModel()->select(selection, QItemSelectionModel::Select);
    for (int column : { 0, 2, 3, 4, 5 })
        m_processes->resizeColumnToContents(column);
    m_processes->setUpdatesEnabled(true);
    block.unblock();

    m_processCount->setText(rows.size() == m_procRows.size()
            ? tr("%n process(es)", nullptr, int(rows.size()))
            : tr("%1 of %2").arg(rows.size()).arg(m_procRows.size()));
    updateProcessButtons();
}

QList<int> MonitoringPage::selectedPids() const
{
    QList<int> pids;
    const auto rows = m_processes->selectionModel()->selectedRows(0);
    for (const QModelIndex &index : rows)
        pids << index.data(Qt::UserRole).toInt();
    return pids;
}

void MonitoringPage::updateProcessButtons()
{
    const bool any = m_processes->selectionModel()->hasSelection();
    m_endProcess->setEnabled(any);
    m_killProcess->setEnabled(any);
}

void MonitoringPage::signalSelected(int signal)
{
    using namespace SystemMonitor;
    QList<int> pids = selectedPids();
    if (pids.isEmpty())
        return;

    // Ending init takes the machine down, ending ourselves closes the window
    // the answer would appear in. Neither is what a click here means.
    const int self = int(QCoreApplication::applicationPid());
    if (pids.removeAll(1) + pids.removeAll(self) > 0 && pids.isEmpty()) {
        emit statusMessage(tr("PID 1 and NixOS Manager itself cannot be ended from here."));
        return;
    }

    QHash<int, const ProcRow *> byPid;
    for (const ProcRow &r : std::as_const(m_procRows))
        byPid.insert(r.pid, &r);
    QStringList names;
    for (int pid : std::as_const(pids)) {
        if (names.size() == 8) {
            names << tr("… and %n more", nullptr, int(pids.size() - 8));
            break;
        }
        const ProcRow *r = byPid.value(pid);
        names << (r ? tr("%1  (PID %2, %3)").arg(r->name).arg(pid).arg(r->user)
                    : tr("PID %1").arg(pid));
    }

    const bool kill = signal == SIGKILL;
    QMessageBox box(QMessageBox::Question, kill ? tr("Kill") : tr("End process"),
        kill ? tr("Kill %n process(es)?", nullptr, int(pids.size()))
             : tr("End %n process(es)?", nullptr, int(pids.size())),
        QMessageBox::NoButton, this);
    QPushButton *cancel = box.addButton(QMessageBox::Cancel);
    box.setInformativeText(
        (kill ? tr("They stop immediately and lose anything unsaved.")
              : tr("They are asked to quit and may save their work first. "
                   "Use Kill for one that does not respond."))
        + QStringLiteral("\n\n") + names.join(QLatin1Char('\n')));
    QPushButton *go = box.addButton(kill ? tr("Kill") : tr("End process"), QMessageBox::AcceptRole);
    if (kill)
        go->setProperty("danger", true);
    box.setDefaultButton(kill ? cancel : go);
    box.exec();
    if (box.clickedButton() != go)
        return;

    QStringList denied;
    QStringList failed;
    int sent = 0;
    for (int pid : std::as_const(pids)) {
        const int err = sendSignal(pid, signal);
        if (err == 0 || err == ESRCH)   // already gone counts as done
            ++sent;
        else if (err == EPERM)
            denied << QString::number(pid);
        else
            failed << QStringLiteral("%1: %2").arg(pid).arg(QString::fromLocal8Bit(strerror(err)));
    }

    if (!failed.isEmpty())
        QMessageBox::warning(this, box.windowTitle(),
            tr("Could not signal:\n%1").arg(failed.join(QLatin1Char('\n'))));

    if (!denied.isEmpty()) {
        CommandRunner::Step step;
        step.label = kill ? tr("Kill processes") : tr("End processes");
        step.program = QStringLiteral("kill");
        step.args << (kill ? QStringLiteral("-KILL") : QStringLiteral("-TERM")) << denied;
        step.privilege = CommandRunner::AsRoot;
        const auto answer = QMessageBox::question(this, box.windowTitle(),
            tr("%n process(es) belong to another user. Run this as root?\n\n%1", nullptr,
                int(denied.size()))
                .arg(m_ctx.runner->commandLine(step)));
        if (answer == QMessageBox::Yes && !m_ctx.runner->run(step))
            emit statusMessage(tr("Another command is still running."));
    }

    if (sent > 0)
        emit statusMessage(kill ? tr("Killed %n process(es).", nullptr, sent)
                                : tr("Asked %n process(es) to quit.", nullptr, sent));
    // Show the result soon rather than at the next tick.
    QTimer::singleShot(400, this, &MonitoringPage::sampleFast);
}

void MonitoringPage::showProcessMenu(const QPoint &pos)
{
    if (!m_processes->itemAt(pos))
        return;
    const QList<int> pids = selectedPids();
    QMenu menu(this);
    menu.addAction(m_endProcess->text(), this, [this] { signalSelected(SIGTERM); });
    menu.addAction(m_killProcess->text(), this, [this] { signalSelected(SIGKILL); });
    menu.addSeparator();
    if (pids.size() == 1) {
        const int pid = pids.first();
        menu.addAction(tr("Copy PID"), this,
            [pid] { QGuiApplication::clipboard()->setText(QString::number(pid)); });
        menu.addAction(tr("Copy command line"), this, [pid] {
            QGuiApplication::clipboard()->setText(SystemMonitor::readCmdline(pid));
        });
    }
    menu.exec(m_processes->viewport()->mapToGlobal(pos));
}

namespace {

/// The Drives box. Runs on a worker thread, so it touches no widgets.
QVector<MeterList::Row> readDrives()
{
    // Real filesystems only, once per device: /nix/store is usually a bind
    // mount of the root filesystem and would otherwise show twice.
    static const QStringList pseudo = { QStringLiteral("tmpfs"), QStringLiteral("devtmpfs"),
        QStringLiteral("ramfs"), QStringLiteral("overlay"), QStringLiteral("squashfs"),
        QStringLiteral("efivarfs"), QStringLiteral("fuse.portal"), QStringLiteral("nsfs") };
    QVector<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
    std::sort(volumes.begin(), volumes.end(), [](const QStorageInfo &a, const QStorageInfo &b) {
        return a.rootPath().size() < b.rootPath().size();
    });
    QSet<QByteArray> seen;
    QVector<MeterList::Row> rows;
    for (const QStorageInfo &v : std::as_const(volumes)) {
        if (!v.isValid() || !v.isReady() || v.bytesTotal() <= 0
            || pseudo.contains(QString::fromLatin1(v.fileSystemType())) || seen.contains(v.device()))
            continue;
        seen.insert(v.device());
        const qint64 used = v.bytesTotal() - v.bytesAvailable();
        rows << MeterList::Row{ v.rootPath(),
            QStringLiteral("%1 · %2%3")
                .arg(QString::fromLocal8Bit(v.device()), QString::fromLatin1(v.fileSystemType()),
                    v.isReadOnly() ? MonitoringPage::tr(" · read-only") : QString()),
            double(used) / double(v.bytesTotal()),
            MonitoringPage::tr("%1 of %2").arg(bytes(used), bytes(v.bytesTotal())) };
    }
    return rows;
}

} // namespace

void MonitoringPage::sampleSlow()
{
    // statfs on a hung network mount can block for a long time; keep that
    // away from the GUI thread too.
    if (!m_drivesBusy) {
        m_drivesBusy = true;
        runInBackground<QVector<MeterList::Row>>(this, &readDrives,
            [this](const QVector<MeterList::Row> &rows) {
                m_drivesBusy = false;
                m_drives->setRows(rows);
            });
    }
    if (!m_servicesBusy) {
        m_servicesBusy = true;
        CommandRunner::captureAsync(this, QStringLiteral("systemctl"), SystemMonitor::systemctlListArgs(),
            [this](const QString &out) {
                m_servicesBusy = false;
                updateServices(out);
            });
    }
}

// ── Services ─────────────────────────────────────────────────────────────────

void MonitoringPage::updateServices(const QString &systemctlOutput)
{
    const ThemeColors &c = Theme::colors();
    int total = 0, running = 0, failed = 0;
    for (const auto &u : SystemMonitor::parseSystemctlUnits(systemctlOutput)) {
        if (u.load == QLatin1String("not-found"))   // referenced but not installed: noise
            continue;
        ++total;
        running += u.sub == QLatin1String("running");
        failed += u.active == QLatin1String("failed");
    }
    if (total == 0) {
        m_servicesTile.value->setText(QStringLiteral("—"));
        m_servicesTile.detail->setText(tr("systemctl is not available."));
        return;
    }
    // Status: colour plus words, never colour alone.
    m_servicesTile.value->setText(QStringLiteral("<span style='color:%1;'>&#9679;</span> %2")
            .arg(failed > 0 ? c.danger.name() : c.success.name(),
                failed > 0 ? tr("%n failed", nullptr, failed) : tr("all fine")));
    m_servicesTile.detail->setText(
        tr("%1 running of %n service(s) · <a href='services' style='color:%2;'>manage</a>",
            nullptr, total)
            .arg(running)
            .arg(c.brand.name()));
}

void MonitoringPage::applyTheme()
{
    if (isVisible())
        sampleFast();
}

} // namespace nixm
