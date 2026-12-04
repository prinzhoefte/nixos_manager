#include "MonitoringPage.h"

#include "Theme.h"
#include "core/CommandRunner.h"

#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QProcess>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTableWidget>
#include <QTimer>
#include <QToolTip>
#include <QVBoxLayout>

#include <algorithm>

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
    layout->addLayout(middle);

    // ── Drives and processes ─────────────────────────────────────────────────
    auto *lower = new QHBoxLayout;
    lower->setSpacing(10);
    auto *drivesBox = new QGroupBox(tr("Drives"), content);
    auto *drivesLayout = new QVBoxLayout(drivesBox);
    m_drives = new MeterList(1, drivesBox);
    drivesLayout->addWidget(m_drives);
    drivesLayout->addStretch(1);
    lower->addWidget(drivesBox, 1);

    auto *procBox = new QGroupBox(tr("Busiest processes"), content);
    auto *procLayout = new QVBoxLayout(procBox);
    auto *sortRow = new QHBoxLayout;
    sortRow->addWidget(new QLabel(tr("Sort by:"), procBox));
    m_processSort = new QComboBox(procBox);
    m_processSort->addItems({ tr("CPU"), tr("Memory") });
    connect(m_processSort, &QComboBox::currentIndexChanged, this, [this] { updateProcesses(0); });
    sortRow->addWidget(m_processSort);
    sortRow->addStretch(1);
    procLayout->addLayout(sortRow);
    m_processes = new QTableWidget(0, 4, procBox);
    m_processes->setHorizontalHeaderLabels({ tr("PID"), tr("Process"), tr("CPU"), tr("Memory") });
    m_processes->verticalHeader()->setVisible(false);
    m_processes->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_processes->setSelectionMode(QAbstractItemView::NoSelection);
    m_processes->setAlternatingRowColors(true);
    m_processes->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_processes->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_processes->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_processes->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_processes->setMinimumHeight(300);
    procLayout->addWidget(m_processes);
    lower->addWidget(procBox, 1);
    layout->addLayout(lower);

    layout->addWidget(buildServicesGroup());
    layout->addStretch(1);

    scroll->setWidget(content);
    root->addWidget(scroll);

    m_fastTimer = new QTimer(this);
    m_fastTimer->setInterval(kFastMs);
    connect(m_fastTimer, &QTimer::timeout, this, &MonitoringPage::sampleFast);
    m_slowTimer = new QTimer(this);
    m_slowTimer->setInterval(kSlowMs);
    connect(m_slowTimer, &QTimer::timeout, this, &MonitoringPage::sampleSlow);

    connect(m_ctx.runner, &CommandRunner::batchFinished, this, [this] {
        if (m_refreshServicesAfterRun) {
            m_refreshServicesAfterRun = false;
            sampleSlow();
        }
    });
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

QWidget *MonitoringPage::buildServicesGroup()
{
    auto *group = new QGroupBox(tr("System services"), this);
    auto *layout = new QVBoxLayout(group);

    auto *top = new QHBoxLayout;
    m_serviceFilter = new QLineEdit(group);
    m_serviceFilter->setPlaceholderText(tr("Filter services…"));
    m_serviceFilter->setClearButtonEnabled(true);
    connect(m_serviceFilter, &QLineEdit::textChanged, this, &MonitoringPage::applyServiceFilter);
    top->addWidget(m_serviceFilter, 1);
    m_serviceState = new QComboBox(group);
    m_serviceState->addItems({ tr("All services"), tr("Running"), tr("Failed"), tr("Not running") });
    connect(m_serviceState, &QComboBox::currentIndexChanged, this,
        &MonitoringPage::applyServiceFilter);
    top->addWidget(m_serviceState);
    m_serviceSummary = new QLabel(group);
    m_serviceSummary->setTextFormat(Qt::RichText);
    top->addWidget(m_serviceSummary);
    layout->addLayout(top);

    m_services = new QTableWidget(0, 3, group);
    m_services->setHorizontalHeaderLabels({ tr("Service"), tr("State"), tr("Description") });
    m_services->verticalHeader()->setVisible(false);
    m_services->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_services->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_services->setSelectionMode(QAbstractItemView::SingleSelection);
    m_services->setAlternatingRowColors(true);
    m_services->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_services->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_services->horizontalHeader()->setStretchLastSection(true);
    m_services->setMinimumHeight(320);
    connect(m_services, &QTableWidget::itemSelectionChanged, this, [this] {
        const bool any = !selectedService().isEmpty();
        for (QPushButton *b : { m_start, m_stop, m_restart, m_log })
            b->setEnabled(any);
    });
    connect(m_services, &QTableWidget::itemDoubleClicked, this, &MonitoringPage::showServiceLog);
    layout->addWidget(m_services);

    auto *buttons = new QHBoxLayout;
    m_start = new QPushButton(tr("Start"), group);
    m_stop = new QPushButton(tr("Stop"), group);
    m_stop->setProperty("danger", true);
    m_restart = new QPushButton(tr("Restart"), group);
    m_log = new QPushButton(tr("Show log"), group);
    connect(m_start, &QPushButton::clicked, this, [this] { runServiceAction(QStringLiteral("start")); });
    connect(m_stop, &QPushButton::clicked, this, [this] { runServiceAction(QStringLiteral("stop")); });
    connect(m_restart, &QPushButton::clicked, this,
        [this] { runServiceAction(QStringLiteral("restart")); });
    connect(m_log, &QPushButton::clicked, this, &MonitoringPage::showServiceLog);
    for (QPushButton *b : { m_start, m_stop, m_restart, m_log }) {
        b->setEnabled(false);
        buttons->addWidget(b);
    }
    buttons->addStretch(1);
    auto *note = mutedLabel(tr("Enabling a service for good belongs in the configuration "
                               "(services.<name>.enable); these actions last until the next boot "
                               "or rebuild."),
        group);
    note->setWordWrap(true);
    buttons->addWidget(note, 2);
    layout->addLayout(buttons);

    applyTheme();
    return group;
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

void MonitoringPage::runAsync(const QString &program, const QStringList &args,
    std::function<void(const QString &)> done)
{
    auto *proc = new QProcess(this);
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ALL"), QStringLiteral("C"));
    proc->setProcessEnvironment(env);
    connect(proc, &QProcess::finished, this, [proc, done] {
        done(QString::fromUtf8(proc->readAllStandardOutput()));
        proc->deleteLater();
    });
    connect(proc, &QProcess::errorOccurred, this, [proc, done](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) {
            done(QString());
            proc->deleteLater();
        }
    });
    proc->start(program, args);
}

// ── Sampling ─────────────────────────────────────────────────────────────────

void MonitoringPage::sampleFast()
{
    using namespace SystemMonitor;
    const ThemeColors &c = Theme::colors();
    const MachineInfo info = readMachineInfo();

    // This machine.
    QStringList facts;
    if (!info.nixosVersion.isEmpty())
        facts << tr("NixOS %1").arg(info.nixosVersion);
    facts << tr("kernel %1").arg(info.kernel);
    if (!info.cpuModel.isEmpty())
        facts << tr("%1 (%n thread(s))", nullptr, info.threads).arg(info.cpuModel);
    facts << tr("up %1").arg(formatDuration(info.uptimeSeconds));
    for (const Battery &b : readBatteries())
        facts << tr("battery %1 % (%2)").arg(b.percent).arg(b.status.toLower());
    m_machine->setText(QStringLiteral("<span style='font-size:13pt;font-weight:700;color:%1;'>%2"
                                      "</span>&nbsp;&nbsp;<span style='color:%3;'>%4</span>")
                           .arg(c.text.name(), info.hostName.toHtmlEscaped(), c.textMuted.name(),
                               facts.join(QStringLiteral(" · ")).toHtmlEscaped()));

    // CPU.
    const auto cpu = parseProcStat(readFile(QStringLiteral("/proc/stat")));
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
    const MemInfo mem = parseMeminfo(readFile(QStringLiteral("/proc/meminfo")));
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
    const NetTotals net = parseNetDev(readFile(QStringLiteral("/proc/net/dev")));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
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

    // GPUs: sysfs straight away, NVIDIA through nvidia-smi without blocking.
    updateGpus(readSysfsGpus());
    if (!m_nvidiaSmi.isEmpty() && !m_nvidiaBusy) {
        m_nvidiaBusy = true;
        runAsync(m_nvidiaSmi, nvidiaSmiArgs(), [this](const QString &out) {
            m_nvidiaBusy = false;
            updateGpus(parseNvidiaSmi(out));
        });
    }

    // Sensors.
    QVector<MeterList::Row> sensorRows;
    for (const Sensor &s : readTemperatures()) {
        const double ceiling = s.critical > 0 ? s.critical : 100.0;
        sensorRows << MeterList::Row{ s.label, QString(), s.celsius / ceiling,
            QStringLiteral("%1 °C").arg(s.celsius, 0, 'f', 0) };
    }
    for (const Battery &b : readBatteries()) {
        if (b.percent >= 0)
            sensorRows << MeterList::Row{ tr("Battery %1").arg(b.name), b.status,
                // A full battery is good news, so the bar shows what is used up.
                (100 - b.percent) / 100.0, QStringLiteral("%1 %").arg(b.percent) };
    }
    m_sensors->setRows(sensorRows);

    updateProcesses(ticksDelta);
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

void MonitoringPage::updateProcesses(quint64 totalTicksDelta)
{
    using namespace SystemMonitor;
    struct Row {
        int pid;
        QString name;
        double cpu;
        qint64 rss;
    };

    // A sort change re-uses the last sample rather than taking a new one.
    // ponytail: function-static, fine for the one Monitoring page there is.
    static QVector<Row> rows;
    if (totalTicksDelta > 0) {
        const auto procs = readProcesses();
        const int threads = qMax(1, int(m_lastCpu.size()) - 1);
        // Like top: 100 % is one fully busy thread.
        const double perThread = double(totalTicksDelta) / threads;
        rows.clear();
        for (auto it = procs.cbegin(); it != procs.cend(); ++it) {
            const auto last = m_lastProcs.find(it.key());
            const quint64 before = last == m_lastProcs.cend() ? it->ticks : last->ticks;
            const double cpu = 100.0 * double(it->ticks - qMin(it->ticks, before)) / perThread;
            rows << Row{ it.key(), it->name, cpu, it->rssBytes };
        }
        m_lastProcs = procs;
    } else if (m_lastProcs.isEmpty()) {
        m_lastProcs = readProcesses();
    }

    const bool byMemory = m_processSort->currentIndex() == 1;
    std::sort(rows.begin(), rows.end(), [byMemory](const Row &a, const Row &b) {
        return byMemory ? a.rss > b.rss : (a.cpu != b.cpu ? a.cpu > b.cpu : a.rss > b.rss);
    });

    const int shown = qMin<int>(12, int(rows.size()));
    m_processes->setRowCount(shown);
    for (int i = 0; i < shown; ++i) {
        const Row &r = rows.at(i);
        auto set = [&](int col, const QString &text, bool right) {
            auto *item = new QTableWidgetItem(text);
            if (right)
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            m_processes->setItem(i, col, item);
        };
        set(0, QString::number(r.pid), true);
        set(1, r.name, false);
        set(2, QStringLiteral("%1 %").arg(r.cpu, 0, 'f', 1), true);
        set(3, r.rss > 0 ? bytes(r.rss) : QStringLiteral("—"), true);   // kernel threads have none
    }
}

void MonitoringPage::sampleSlow()
{
    updateDrives();
    if (!m_servicesBusy) {
        m_servicesBusy = true;
        runAsync(QStringLiteral("systemctl"), SystemMonitor::systemctlListArgs(),
            [this](const QString &out) {
                m_servicesBusy = false;
                updateServices(out);
            });
    }
}

void MonitoringPage::updateDrives()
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
                    v.isReadOnly() ? tr(" · read-only") : QString()),
            double(used) / double(v.bytesTotal()),
            tr("%1 of %2").arg(bytes(used), bytes(v.bytesTotal())) };
    }
    m_drives->setRows(rows);
}

// ── Services ─────────────────────────────────────────────────────────────────

void MonitoringPage::updateServices(const QString &systemctlOutput)
{
    const ThemeColors &c = Theme::colors();
    m_units.clear();
    for (const auto &u : SystemMonitor::parseSystemctlUnits(systemctlOutput))
        if (u.load != QLatin1String("not-found"))   // referenced but not installed: noise
            m_units << u;

    int running = 0, failed = 0;
    for (const auto &u : std::as_const(m_units)) {
        running += u.sub == QLatin1String("running");
        failed += u.active == QLatin1String("failed");
    }
    if (m_units.isEmpty()) {
        m_servicesTile.value->setText(QStringLiteral("—"));
        m_servicesTile.detail->setText(tr("systemctl is not available."));
        m_serviceSummary->clear();
    } else {
        // Status: colour plus words, never colour alone.
        m_servicesTile.value->setText(failed > 0
                ? QStringLiteral("<span style='color:%1;'>&#9679;</span> %2")
                      .arg(c.danger.name(), tr("%n failed", nullptr, failed))
                : QStringLiteral("<span style='color:%1;'>&#9679;</span> %2")
                      .arg(c.success.name(), tr("all fine")));
        m_servicesTile.detail->setText(tr("%1 running of %n service(s)", nullptr,
            int(m_units.size())).arg(running));
        m_serviceSummary->setText(tr("%1 running · %2").arg(running).arg(failed > 0
                ? QStringLiteral("<span style='color:%1;font-weight:700;'>%2</span>")
                      .arg(c.danger.name(), tr("%n failed", nullptr, failed))
                : tr("none failed")));
    }
    applyServiceFilter();
}

void MonitoringPage::applyServiceFilter()
{
    const ThemeColors &c = Theme::colors();
    const QString keep = selectedService();
    const QString needle = m_serviceFilter->text().trimmed();
    const int state = m_serviceState->currentIndex();

    QVector<const SystemMonitor::ServiceUnit *> shown;
    for (const auto &u : std::as_const(m_units)) {
        const bool isRunning = u.sub == QLatin1String("running");
        const bool isFailed = u.active == QLatin1String("failed");
        if ((state == 1 && !isRunning) || (state == 2 && !isFailed)
            || (state == 3 && (isRunning || isFailed)))
            continue;
        if (!needle.isEmpty() && !u.unit.contains(needle, Qt::CaseInsensitive)
            && !u.description.contains(needle, Qt::CaseInsensitive))
            continue;
        shown << &u;
    }
    // Failed first, then running, then the rest; alphabetical within each.
    auto rank = [](const SystemMonitor::ServiceUnit *u) {
        return u->active == QLatin1String("failed") ? 0 : u->sub == QLatin1String("running") ? 1 : 2;
    };
    std::stable_sort(shown.begin(), shown.end(), [&](auto *a, auto *b) {
        return rank(a) != rank(b) ? rank(a) < rank(b) : a->unit < b->unit;
    });

    m_services->setRowCount(int(shown.size()));
    int reselect = -1;
    for (int row = 0; row < shown.size(); ++row) {
        const auto *u = shown.at(row);
        auto *name = new QTableWidgetItem(u->unit);
        auto *stateItem = new QTableWidgetItem(
            u->active == u->sub ? u->active : QStringLiteral("%1 (%2)").arg(u->active, u->sub));
        QColor dot = c.textMuted;
        if (u->active == QLatin1String("failed"))
            dot = c.danger;
        else if (u->sub == QLatin1String("running"))
            dot = c.success;
        else if (u->active == QLatin1String("activating") || u->active == QLatin1String("deactivating")
            || u->active == QLatin1String("reloading"))
            dot = c.amber;
        stateItem->setIcon(Theme::dot(dot));
        if (u->active == QLatin1String("failed"))
            stateItem->setForeground(c.danger);
        m_services->setItem(row, 0, name);
        m_services->setItem(row, 1, stateItem);
        m_services->setItem(row, 2, new QTableWidgetItem(u->description));
        if (u->unit == keep)
            reselect = row;
    }
    if (reselect >= 0)
        m_services->selectRow(reselect);
}

QString MonitoringPage::selectedService() const
{
    const auto rows = m_services->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return {};
    auto *item = m_services->item(rows.first().row(), 0);
    return item ? item->text() : QString();
}

void MonitoringPage::runServiceAction(const QString &verb)
{
    const QString unit = selectedService();
    if (unit.isEmpty())
        return;
    CommandRunner::Step step;
    step.label = QStringLiteral("%1 %2").arg(verb, unit);
    step.program = QStringLiteral("systemctl");
    step.args << verb << unit;
    step.privilege = CommandRunner::AsRoot;

    const auto answer = QMessageBox::question(this, tr("Service"),
        tr("Run this now?\n\n%1").arg(m_ctx.runner->commandLine(step)),
        QMessageBox::Yes | QMessageBox::No, verb == QLatin1String("stop") ? QMessageBox::No
                                                                          : QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return;
    if (m_ctx.runner->run(step))
        m_refreshServicesAfterRun = true;
}

void MonitoringPage::showServiceLog()
{
    const QString unit = selectedService();
    if (unit.isEmpty())
        return;
    CommandRunner::Step step;
    step.label = QStringLiteral("log of %1").arg(unit);
    step.program = QStringLiteral("journalctl");
    step.args << QStringLiteral("--unit") << unit << QStringLiteral("--lines")
              << QStringLiteral("200") << QStringLiteral("--no-pager");
    if (!m_ctx.runner->run(step))
        emit statusMessage(tr("Another command is still running."));
}

void MonitoringPage::applyTheme()
{
    m_start->setIcon(Theme::icon(QStringLiteral("run")));
    m_stop->setIcon(Theme::icon(QStringLiteral("stop")));
    m_restart->setIcon(Theme::icon(QStringLiteral("reload")));
    m_log->setIcon(Theme::icon(QStringLiteral("history")));
    if (isVisible()) {
        sampleFast();
        applyServiceFilter();
    }
}

} // namespace nixm
