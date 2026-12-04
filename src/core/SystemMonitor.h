#pragma once

#include <QHash>
#include <QString>
#include <QVector>

namespace nixm {

/// Reads the live state of this machine: CPU, memory, GPUs, sensors, drives,
/// network, processes and services. The parsers take the raw text so they can
/// be tested without a running system; the readers only open /proc and /sys.
namespace SystemMonitor {

QByteArray readFile(const QString &path);

// ── CPU ──────────────────────────────────────────────────────────────────────
struct CpuTimes {
    quint64 busy = 0;
    quint64 total = 0;
};
/// /proc/stat: [0] is all CPUs together, then one entry per logical CPU.
QVector<CpuTimes> parseProcStat(const QByteArray &text);
/// Busy share between two samples, 0–100.
double cpuPercent(const CpuTimes &before, const CpuTimes &after);

// ── Memory ───────────────────────────────────────────────────────────────────
struct MemInfo {
    qint64 total = 0;      ///< bytes
    qint64 available = 0;
    qint64 swapTotal = 0;
    qint64 swapFree = 0;
    qint64 used() const { return total - available; }
    qint64 swapUsed() const { return swapTotal - swapFree; }
};
MemInfo parseMeminfo(const QByteArray &text);

// ── Network ──────────────────────────────────────────────────────────────────
struct NetTotals {
    quint64 rx = 0;   ///< bytes received, all interfaces but loopback
    quint64 tx = 0;
};
NetTotals parseNetDev(const QByteArray &text);

// ── GPUs ─────────────────────────────────────────────────────────────────────
struct GpuInfo {
    QString id;               ///< stable key: "nvidia0", "card1"
    QString name;
    int utilisation = -1;     ///< percent, -1 when unknown
    qint64 memUsed = -1;      ///< bytes
    qint64 memTotal = -1;
    int temperature = -1;     ///< °C
    /// Intel only: cumulative idle time, from which the caller derives
    /// utilisation between two samples.
    qint64 rc6ResidencyMs = -1;
};
/// `nvidia-smi --query-gpu=index,name,utilization.gpu,memory.used,memory.total,
///  temperature.gpu --format=csv,noheader,nounits`
QVector<GpuInfo> parseNvidiaSmi(const QString &csv);
QStringList nvidiaSmiArgs();
/// AMD and Intel GPUs through the DRM sysfs interface. NVIDIA cards are left
/// to nvidia-smi.
QVector<GpuInfo> readSysfsGpus(const QString &drmRoot = QStringLiteral("/sys/class/drm"));

// ── Sensors and power ────────────────────────────────────────────────────────
struct Sensor {
    QString label;            ///< "coretemp · Package id 0"
    double celsius = 0;
    double critical = 0;      ///< 0 when the chip does not say
};
QVector<Sensor> readTemperatures(const QString &hwmonRoot = QStringLiteral("/sys/class/hwmon"));

struct Battery {
    QString name;
    int percent = -1;
    QString status;           ///< "Charging", "Discharging", "Full", …
};
QVector<Battery> readBatteries();

// ── Processes ────────────────────────────────────────────────────────────────
struct ProcSample {
    QString name;
    quint64 ticks = 0;        ///< utime + stime
    qint64 rssBytes = 0;
    uint uid = 0;             ///< owner, from the /proc/<pid> directory
};
/// One /proc/<pid>/stat line. False when it cannot be read.
bool parsePidStat(const QByteArray &text, ProcSample *out, qint64 pageSize);
QHash<int, ProcSample> readProcesses();
/// Login name for a uid, or the number when it has none. Cached.
QString userName(uint uid);
/// The full command line of a process, or an empty string (kernel threads,
/// processes that already exited).
QString readCmdline(int pid);
/// kill(2): 0 on success, otherwise errno (EPERM, ESRCH, …).
int sendSignal(int pid, int signal);

/// Bytes moved by one TCP socket since it was opened.
struct SocketBytes {
    quint64 rx = 0;
    quint64 tx = 0;
};
/// Every non-loopback TCP socket, by inode, from the kernel's sock_diag
/// interface (what `ss -ti` reads). Linux keeps no per-process network
/// counters, so per-process traffic is summed from these. UDP sockets carry
/// no byte counts and are not included.
QHash<quint64, SocketBytes> readTcpSockets();
/// The socket inode in a /proc/<pid>/fd link target ("socket:[12345]"), or 0.
quint64 parseSocketLink(const QByteArray &target);
/// Socket inodes held by each process whose fd directory is readable — your
/// own processes, or all of them when running as root. A process that is
/// listed with no sockets uses no network; one that is missing is unknown.
QHash<int, QVector<quint64>> readProcessSockets(const QList<int> &pids);

// ── Services ─────────────────────────────────────────────────────────────────
struct ServiceUnit {
    QString unit;
    QString load;             ///< loaded, not-found, masked
    QString active;           ///< active, inactive, failed, activating
    QString sub;              ///< running, exited, dead, failed, …
    QString description;
};
/// `systemctl list-units --type=service --all --no-legend --plain`
QVector<ServiceUnit> parseSystemctlUnits(const QString &text);
QStringList systemctlListArgs();

/// Everything the Services tab shows about one unit, from `systemctl show`.
struct ServiceDetails {
    QString unit;
    QString description;
    QString load;
    QString active;
    QString sub;
    QString unitFileState;          ///< enabled, disabled, static, linked, …
    QString result;                 ///< success, exit-code, signal, …
    QString fragmentPath;           ///< the unit file
    qint64 activeSinceUs = 0;       ///< CLOCK_MONOTONIC µs, 0 when never active
    qint64 inactiveSinceUs = 0;
    qint64 mainPid = 0;
    qint64 memoryBytes = -1;        ///< -1 when not accounted
    qint64 cpuNs = -1;
    qint64 tasks = -1;
    int restarts = 0;
    bool canReload = false;
};
/// Properties systemctlShowArgs asks for, in the key=value blocks
/// `systemctl show` prints one per unit, separated by a blank line.
QVector<ServiceDetails> parseSystemctlShow(const QString &text);
QStringList systemctlShowArgs(const QStringList &units);
/// CLOCK_MONOTONIC now, the clock systemd's *TimestampMonotonic values use.
qint64 monotonicNowUs();

// ── This machine ─────────────────────────────────────────────────────────────
struct MachineInfo {
    QString hostName;
    QString nixosVersion;
    QString kernel;
    QString cpuModel;
    int threads = 0;
    double uptimeSeconds = 0;
    double load1 = 0, load5 = 0, load15 = 0;
};
MachineInfo readMachineInfo();

// ── One tick of the Monitoring tab ───────────────────────────────────────────
/// Everything the Monitoring tab reads each tick. Taking it only reads files,
/// so it runs on a worker thread and the GUI thread just shows the result.
struct Snapshot {
    qint64 takenAtMs = 0;
    MachineInfo machine;
    QVector<Battery> batteries;
    QVector<CpuTimes> cpu;
    MemInfo memory;
    NetTotals network;
    QVector<GpuInfo> gpus;                  ///< sysfs only; NVIDIA is nvidia-smi
    QVector<Sensor> sensors;
    QHash<int, ProcSample> processes;
    QHash<int, QString> users;              ///< pid → login name
    QHash<quint64, SocketBytes> sockets;    ///< TCP socket inode → bytes
    QHash<int, QVector<quint64>> processSockets;   ///< see readProcessSockets
};
Snapshot takeSnapshot();

/// "3 d 4 h", "5 h 12 min", "42 min".
QString formatDuration(double seconds);

} // namespace SystemMonitor
} // namespace nixm
