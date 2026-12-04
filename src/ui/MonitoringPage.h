#pragma once

#include "AppContext.h"
#include "core/SystemMonitor.h"

#include <QHash>
#include <QWidget>


class QGridLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QTimer;

namespace nixm {

class MeterList;
class Sparkline;

/// Live view of this machine: CPU, memory, GPUs, network, temperatures,
/// drives, a count of running and failed services, and a task-manager style
/// process list that can end or kill processes. Sampling only runs while the
/// tab is visible.
class MonitoringPage : public QWidget
{
    Q_OBJECT

public:
    explicit MonitoringPage(const AppContext &ctx, QWidget *parent = nullptr);

public slots:
    void applyTheme();

signals:
    void statusMessage(const QString &text);
    /// The Services tile's "manage" link.
    void servicesRequested();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    /// A stat tile: label, headline value, a muted detail line and a trend.
    struct Tile {
        QWidget *frame = nullptr;
        QLabel *value = nullptr;
        QLabel *detail = nullptr;
        Sparkline *trend = nullptr;
    };

    Tile makeTile(const QString &label, bool withTrend);
    void addTile(const Tile &tile);

    /// Takes a SystemMonitor::Snapshot on a worker thread, then shows it.
    void sampleFast();
    void sampleSlow();
    void showSnapshot(const SystemMonitor::Snapshot &snapshot);
    void updateGpus(const QVector<SystemMonitor::GpuInfo> &gpus);
    void updateProcesses(const SystemMonitor::Snapshot &snapshot, quint64 totalTicksDelta);
    /// Filters, sorts and shows m_procRows, keeping the selection by PID.
    void renderProcesses();
    QList<int> selectedPids() const;
    void updateProcessButtons();
    /// Sends `signal` to the selected processes after asking; offers to retry
    /// as root for the ones that belong to someone else.
    void signalSelected(int signal);
    void showProcessMenu(const QPoint &pos);
    void updateServices(const QString &systemctlOutput);

    AppContext m_ctx;
    QTimer *m_fastTimer = nullptr;
    QTimer *m_slowTimer = nullptr;

    QLabel *m_machine = nullptr;
    QGridLayout *m_tileGrid = nullptr;
    int m_tileCount = 0;
    Tile m_cpuTile;
    Tile m_memTile;
    Tile m_downTile;
    Tile m_upTile;
    Tile m_servicesTile;
    QHash<QString, Tile> m_gpuTiles;
    QHash<QString, QPair<qint64, qint64>> m_rc6;   // id → (residency ms, sampled at ms)

    MeterList *m_cores = nullptr;
    MeterList *m_sensors = nullptr;
    MeterList *m_drives = nullptr;
    QTableWidget *m_processes = nullptr;
    QLineEdit *m_processFilter = nullptr;
    QLabel *m_processCount = nullptr;
    QPushButton *m_endProcess = nullptr;
    QPushButton *m_killProcess = nullptr;

    struct ProcRow {
        int pid;
        QString name;
        QString user;
        double cpu;
        qint64 rss;
        double netRx;   ///< bytes/s; -1 when the process's sockets are not visible
        double netTx;
        double net() const { return netRx < 0 ? -1 : netRx + netTx; }
    };
    QVector<ProcRow> m_procRows;
    int m_sortColumn = 3;                          // CPU
    Qt::SortOrder m_sortOrder = Qt::DescendingOrder;


    QVector<SystemMonitor::CpuTimes> m_lastCpu;
    SystemMonitor::NetTotals m_lastNet;
    qint64 m_lastNetAt = 0;
    QHash<int, SystemMonitor::ProcSample> m_lastProcs;
    QHash<quint64, SystemMonitor::SocketBytes> m_lastSockets;
    qint64 m_lastSocketsAt = 0;
    bool m_sampling = false;
    bool m_drivesBusy = false;
    bool m_nvidiaBusy = false;
    bool m_servicesBusy = false;
    QString m_nvidiaSmi;
};

} // namespace nixm
