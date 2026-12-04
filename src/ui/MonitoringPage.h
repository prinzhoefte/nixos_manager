#pragma once

#include "AppContext.h"
#include "core/SystemMonitor.h"

#include <QHash>
#include <QWidget>

#include <functional>

class QComboBox;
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
/// drives, the busiest processes and the state of every systemd service.
/// Sampling only runs while the tab is visible.
class MonitoringPage : public QWidget
{
    Q_OBJECT

public:
    explicit MonitoringPage(const AppContext &ctx, QWidget *parent = nullptr);

public slots:
    void applyTheme();

signals:
    void statusMessage(const QString &text);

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

    QWidget *buildServicesGroup();
    Tile makeTile(const QString &label, bool withTrend);
    void addTile(const Tile &tile);

    void sampleFast();
    void sampleSlow();
    void updateGpus(const QVector<SystemMonitor::GpuInfo> &gpus);
    void updateProcesses(quint64 totalTicksDelta);
    void updateDrives();
    void updateServices(const QString &systemctlOutput);
    void applyServiceFilter();
    void runServiceAction(const QString &verb);
    void showServiceLog();
    QString selectedService() const;
    /// Starts a read-only command without blocking the UI.
    void runAsync(const QString &program, const QStringList &args,
        std::function<void(const QString &)> done);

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
    QComboBox *m_processSort = nullptr;

    QLabel *m_serviceSummary = nullptr;
    QLineEdit *m_serviceFilter = nullptr;
    QComboBox *m_serviceState = nullptr;
    QTableWidget *m_services = nullptr;
    QVector<SystemMonitor::ServiceUnit> m_units;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QPushButton *m_restart = nullptr;
    QPushButton *m_log = nullptr;
    bool m_refreshServicesAfterRun = false;

    QVector<SystemMonitor::CpuTimes> m_lastCpu;
    SystemMonitor::NetTotals m_lastNet;
    qint64 m_lastNetAt = 0;
    QHash<int, SystemMonitor::ProcSample> m_lastProcs;
    bool m_nvidiaBusy = false;
    bool m_servicesBusy = false;
    QString m_nvidiaSmi;
};

} // namespace nixm
