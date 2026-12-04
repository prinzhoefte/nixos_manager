#include "SystemMonitor.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QRegularExpression>
#include <QSysInfo>

#include <QHash>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <dirent.h>
#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <netinet/in.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

namespace nixm {
namespace SystemMonitor {

QByteArray readFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    // sysfs and procfs report a size of 0 or 4096, so read until the end.
    return f.readAll();
}

namespace {

qint64 readNumber(const QString &path, qint64 fallback = -1)
{
    bool ok = false;
    const qint64 v = readFile(path).trimmed().toLongLong(&ok);
    return ok ? v : fallback;
}

QString readLine(const QString &path)
{
    return QString::fromUtf8(readFile(path)).trimmed();
}

} // namespace

// ── CPU ──────────────────────────────────────────────────────────────────────

QVector<CpuTimes> parseProcStat(const QByteArray &text)
{
    QVector<CpuTimes> out;
    for (const QByteArray &line : text.split('\n')) {
        if (!line.startsWith("cpu"))
            continue;
        const QList<QByteArray> f = line.simplified().split(' ');
        if (f.size() < 5)
            continue;
        // user nice system idle iowait irq softirq steal (guest is inside user)
        quint64 values[8] = {};
        for (int i = 0; i < 8 && i + 1 < f.size(); ++i)
            values[i] = f.at(i + 1).toULongLong();
        CpuTimes t;
        const quint64 idle = values[3] + values[4];
        for (quint64 v : values)
            t.total += v;
        t.busy = t.total - idle;
        out << t;
    }
    return out;
}

double cpuPercent(const CpuTimes &before, const CpuTimes &after)
{
    if (after.total <= before.total)
        return 0;
    const double busy = double(after.busy - qMin(after.busy, before.busy));
    return qBound(0.0, 100.0 * busy / double(after.total - before.total), 100.0);
}

// ── Memory ───────────────────────────────────────────────────────────────────

MemInfo parseMeminfo(const QByteArray &text)
{
    MemInfo m;
    for (const QByteArray &line : text.split('\n')) {
        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const QByteArray key = line.left(colon);
        const qint64 kib = line.mid(colon + 1).simplified().split(' ').value(0).toLongLong();
        const qint64 bytes = kib * 1024;
        if (key == "MemTotal")
            m.total = bytes;
        else if (key == "MemAvailable")
            m.available = bytes;
        else if (key == "SwapTotal")
            m.swapTotal = bytes;
        else if (key == "SwapFree")
            m.swapFree = bytes;
    }
    return m;
}

// ── Network ──────────────────────────────────────────────────────────────────

NetTotals parseNetDev(const QByteArray &text)
{
    NetTotals n;
    for (const QByteArray &line : text.split('\n')) {
        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const QByteArray name = line.left(colon).trimmed();
        if (name == "lo")
            continue;
        const QList<QByteArray> f = line.mid(colon + 1).simplified().split(' ');
        if (f.size() < 9)
            continue;
        n.rx += f.at(0).toULongLong();
        n.tx += f.at(8).toULongLong();
    }
    return n;
}

// ── GPUs ─────────────────────────────────────────────────────────────────────

QStringList nvidiaSmiArgs()
{
    return { QStringLiteral("--query-gpu=index,name,utilization.gpu,memory.used,memory.total,"
                            "temperature.gpu"),
        QStringLiteral("--format=csv,noheader,nounits") };
}

QVector<GpuInfo> parseNvidiaSmi(const QString &csv)
{
    QVector<GpuInfo> out;
    for (const QString &line : csv.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        const QStringList f = line.split(QLatin1Char(','));
        if (f.size() < 6)
            continue;
        auto number = [&](int i) {
            bool ok = false;
            const qint64 v = f.at(i).trimmed().toLongLong(&ok);   // "[N/A]" → -1
            return ok ? v : qint64(-1);
        };
        GpuInfo g;
        g.id = QStringLiteral("nvidia") + f.at(0).trimmed();
        g.name = f.at(1).trimmed();
        g.utilisation = int(number(2));
        g.memUsed = number(3) < 0 ? -1 : number(3) * 1024 * 1024;   // MiB
        g.memTotal = number(4) < 0 ? -1 : number(4) * 1024 * 1024;
        g.temperature = int(number(5));
        out << g;
    }
    return out;
}

QVector<GpuInfo> readSysfsGpus(const QString &drmRoot)
{
    QVector<GpuInfo> out;
    static const QRegularExpression cardRe(QStringLiteral("^card\\d+$"));
    const auto cards = QDir(drmRoot).entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &card : cards) {
        if (!cardRe.match(card).hasMatch())
            continue;
        const QString dev = drmRoot + QLatin1Char('/') + card + QStringLiteral("/device");
        const QString vendor = readLine(dev + QStringLiteral("/vendor"));
        GpuInfo g;
        g.id = card;
        if (vendor == QLatin1String("0x1002")) {
            g.name = QStringLiteral("AMD Radeon");
            g.utilisation = int(readNumber(dev + QStringLiteral("/gpu_busy_percent")));
            g.memUsed = readNumber(dev + QStringLiteral("/mem_info_vram_used"));
            g.memTotal = readNumber(dev + QStringLiteral("/mem_info_vram_total"));
        } else if (vendor == QLatin1String("0x8086")) {
            g.name = QStringLiteral("Intel graphics");
            for (const QString &rc6 : { drmRoot + QLatin1Char('/') + card
                         + QStringLiteral("/gt/gt0/rc6_residency_ms"),
                     drmRoot + QLatin1Char('/') + card + QStringLiteral("/power/rc6_residency_ms") }) {
                g.rc6ResidencyMs = readNumber(rc6);
                if (g.rc6ResidencyMs >= 0)
                    break;
            }
        } else {
            continue;
        }
        // The card's own hwmon carries its temperature (amdgpu "edge").
        const auto hwmons = QDir(dev + QStringLiteral("/hwmon")).entryList(
            { QStringLiteral("hwmon*") }, QDir::Dirs | QDir::System);
        for (const QString &h : hwmons) {
            const qint64 milli = readNumber(dev + QStringLiteral("/hwmon/") + h
                + QStringLiteral("/temp1_input"));
            if (milli > 0) {
                g.temperature = int(milli / 1000);
                break;
            }
        }
        if (g.utilisation >= 0 || g.rc6ResidencyMs >= 0 || g.memTotal > 0)
            out << g;
    }
    return out;
}

// ── Sensors and power ────────────────────────────────────────────────────────

QVector<Sensor> readTemperatures(const QString &hwmonRoot)
{
    QVector<Sensor> out;
    const auto chips = QDir(hwmonRoot).entryList({ QStringLiteral("hwmon*") },
        QDir::Dirs | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
    static const QRegularExpression inputRe(QStringLiteral("^temp(\\d+)_input$"));
    for (const QString &chip : chips) {
        const QString dir = hwmonRoot + QLatin1Char('/') + chip + QLatin1Char('/');
        const QString chipName = readLine(dir + QStringLiteral("name"));
        const auto inputs = QDir(dir).entryList({ QStringLiteral("temp*_input") }, QDir::Files);
        for (const QString &input : inputs) {
            const auto m = inputRe.match(input);
            if (!m.hasMatch())
                continue;
            const QString n = m.captured(1);
            const QString label = readLine(dir + QStringLiteral("temp%1_label").arg(n));
            // Per-core readings repeat the package figure; keep the summary.
            if (chipName == QLatin1String("coretemp") && label.startsWith(QLatin1String("Core")))
                continue;
            const qint64 milli = readNumber(dir + input);
            if (milli <= 0)
                continue;
            Sensor s;
            s.label = label.isEmpty() ? chipName : chipName + QStringLiteral(" · ") + label;
            s.celsius = milli / 1000.0;
            const qint64 crit = readNumber(dir + QStringLiteral("temp%1_crit").arg(n), 0);
            s.critical = crit > 0 ? crit / 1000.0 : 0;
            out << s;
        }
    }
    return out;
}

QVector<Battery> readBatteries()
{
    QVector<Battery> out;
    const QString root = QStringLiteral("/sys/class/power_supply/");
    const auto supplies = QDir(root).entryList(QDir::Dirs | QDir::System | QDir::NoDotAndDotDot);
    for (const QString &s : supplies) {
        if (readLine(root + s + QStringLiteral("/type")) != QLatin1String("Battery"))
            continue;
        Battery b;
        b.name = s;
        b.percent = int(readNumber(root + s + QStringLiteral("/capacity")));
        b.status = readLine(root + s + QStringLiteral("/status"));
        out << b;
    }
    return out;
}

// ── Processes ────────────────────────────────────────────────────────────────

bool parsePidStat(const QByteArray &text, ProcSample *out, qint64 pageSize)
{
    // "<pid> (<comm>) <state> …": comm may contain spaces and parentheses, so
    // split at the last ')'.
    const int open = text.indexOf('(');
    const int close = text.lastIndexOf(')');
    if (open < 0 || close < open)
        return false;
    const QList<QByteArray> f = text.mid(close + 2).simplified().split(' ');
    // Fields after comm, 0-based: state=0 … utime=11 stime=12 … rss=21
    if (f.size() < 22)
        return false;
    out->name = QString::fromUtf8(text.mid(open + 1, close - open - 1));
    out->ticks = f.at(11).toULongLong() + f.at(12).toULongLong();
    out->rssBytes = f.at(21).toLongLong() * pageSize;
    return true;
}

QHash<int, ProcSample> readProcesses()
{
    QHash<int, ProcSample> out;
    static const qint64 pageSize = sysconf(_SC_PAGESIZE);
    const auto entries = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &entry : entries) {
        bool isPid = false;
        const int pid = entry.toInt(&isPid);
        if (!isPid)
            continue;
        ProcSample s;
        if (!parsePidStat(readFile(QStringLiteral("/proc/%1/stat").arg(pid)), &s, pageSize))
            continue;
        struct stat st;
        if (::stat(QByteArray("/proc/") + entry.toLatin1(), &st) == 0)
            s.uid = st.st_uid;
        out.insert(pid, s);
    }
    return out;
}

QString userName(uint uid)
{
    // Called from the sampling worker; getpwuid and the cache are not
    // thread-safe on their own.
    static QMutex mutex;
    const QMutexLocker lock(&mutex);
    static QHash<uint, QString> cache;
    auto it = cache.find(uid);
    if (it == cache.end()) {
        const passwd *pw = ::getpwuid(uid);
        it = cache.insert(uid, pw ? QString::fromLocal8Bit(pw->pw_name) : QString::number(uid));
    }
    return *it;
}

QString readCmdline(int pid)
{
    QByteArray raw = readFile(QStringLiteral("/proc/%1/cmdline").arg(pid));
    raw.replace('\0', ' ');
    return QString::fromLocal8Bit(raw).trimmed();
}

int sendSignal(int pid, int signal)
{
    return ::kill(pid, signal) == 0 ? 0 : errno;
}

namespace {

bool isLoopback(int family, const __be32 addr[4])
{
    const auto *b = reinterpret_cast<const unsigned char *>(addr);
    if (family == AF_INET)
        return b[0] == 127;
    // ::1, or an IPv4-mapped ::ffff:127.x.y.z
    static const unsigned char mapped[12] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff };
    static const unsigned char zero[15] = {};
    return (memcmp(b, zero, 15) == 0 && b[15] == 1)
        || (memcmp(b, mapped, 12) == 0 && b[12] == 127);
}

void dumpTcp(int fd, int family, QHash<quint64, SocketBytes> *out)
{
    struct {
        nlmsghdr nlh;
        inet_diag_req_v2 req;
    } request = {};
    request.nlh.nlmsg_len = sizeof(request);
    request.nlh.nlmsg_type = SOCK_DIAG_BY_FAMILY;
    request.nlh.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
    request.req.sdiag_family = family;
    request.req.sdiag_protocol = IPPROTO_TCP;
    request.req.idiag_ext = 1 << (INET_DIAG_INFO - 1);
    // Listening sockets move no data. TCP_LISTEN is state 10; <linux/tcp.h>
    // does not export the state numbers.
    constexpr int kTcpListen = 10;
    request.req.idiag_states = 0xfff & ~(1 << kTcpListen);
    if (::send(fd, &request, sizeof(request), 0) < 0)
        return;

    alignas(nlmsghdr) char buffer[32768];
    for (;;) {
        const ssize_t len = ::recv(fd, buffer, sizeof(buffer), 0);
        if (len <= 0)
            return;
        int left = int(len);
        for (auto *h = reinterpret_cast<nlmsghdr *>(buffer); NLMSG_OK(h, left);
             h = NLMSG_NEXT(h, left)) {
            if (h->nlmsg_type == NLMSG_DONE || h->nlmsg_type == NLMSG_ERROR)
                return;
            const auto *msg = static_cast<const inet_diag_msg *>(NLMSG_DATA(h));
            if (msg->idiag_inode == 0 || isLoopback(msg->idiag_family, msg->id.idiag_dst))
                continue;
            int attrLen = int(h->nlmsg_len - NLMSG_LENGTH(sizeof(*msg)));
            for (auto *a = reinterpret_cast<rtattr *>(const_cast<inet_diag_msg *>(msg) + 1);
                 RTA_OK(a, attrLen); a = RTA_NEXT(a, attrLen)) {
                if (a->rta_type != INET_DIAG_INFO)
                    continue;
                // Older kernels send a shorter struct; missing fields stay 0.
                tcp_info info = {};
                memcpy(&info, RTA_DATA(a), qMin<size_t>(RTA_PAYLOAD(a), sizeof(info)));
                out->insert(msg->idiag_inode, { info.tcpi_bytes_received, info.tcpi_bytes_acked });
            }
        }
    }
}

} // namespace

QHash<quint64, SocketBytes> readTcpSockets()
{
    QHash<quint64, SocketBytes> out;
    const int fd = ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
    if (fd < 0)
        return out;
    dumpTcp(fd, AF_INET, &out);
    dumpTcp(fd, AF_INET6, &out);
    ::close(fd);
    return out;
}

quint64 parseSocketLink(const QByteArray &target)
{
    if (!target.startsWith("socket:[") || !target.endsWith(']'))
        return 0;
    return target.mid(8, target.size() - 9).toULongLong();
}

QHash<int, QVector<quint64>> readProcessSockets(const QList<int> &pids)
{
    QHash<int, QVector<quint64>> out;
    char target[64];
    for (int pid : pids) {
        const QByteArray dir = "/proc/" + QByteArray::number(pid) + "/fd";
        DIR *d = ::opendir(dir.constData());
        if (!d)
            continue;   // someone else's process
        QVector<quint64> &inodes = out[pid];
        while (const dirent *e = ::readdir(d)) {
            if (e->d_name[0] == '.')
                continue;
            const ssize_t n = ::readlinkat(::dirfd(d), e->d_name, target, sizeof(target));
            if (n > 0)
                if (const quint64 inode = parseSocketLink(QByteArray::fromRawData(target, int(n))))
                    inodes << inode;
        }
        ::closedir(d);
    }
    return out;
}

// ── Services ─────────────────────────────────────────────────────────────────

QStringList systemctlListArgs()
{
    return { QStringLiteral("list-units"), QStringLiteral("--type=service"),
        QStringLiteral("--all"), QStringLiteral("--no-legend"), QStringLiteral("--plain"),
        QStringLiteral("--no-pager") };
}

QVector<ServiceUnit> parseSystemctlUnits(const QString &text)
{
    QVector<ServiceUnit> out;
    for (QString line : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        line = line.trimmed();
        // Without --plain, failed units carry a "●" marker.
        if (line.startsWith(QChar(0x25CF)))
            line = line.mid(1).trimmed();
        const QStringList f = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (f.size() < 4 || !f.at(0).contains(QLatin1Char('.')))
            continue;
        ServiceUnit u;
        u.unit = f.at(0);
        u.load = f.at(1);
        u.active = f.at(2);
        u.sub = f.at(3);
        u.description = f.mid(4).join(QLatin1Char(' '));
        out << u;
    }
    return out;
}

QStringList systemctlShowArgs(const QStringList &units)
{
    return QStringList{ QStringLiteral("show"), QStringLiteral("--no-pager"),
               QStringLiteral("--property=Id,Description,LoadState,ActiveState,SubState,"
                              "UnitFileState,Result,FragmentPath,ActiveEnterTimestampMonotonic,"
                              "InactiveEnterTimestampMonotonic,MainPID,MemoryCurrent,"
                              "CPUUsageNSec,TasksCurrent,NRestarts,CanReload") }
        + units;
}

QVector<ServiceDetails> parseSystemctlShow(const QString &text)
{
    QVector<ServiceDetails> out;
    ServiceDetails d;
    // Unset counters read "[not set]" or UINT64_MAX, both of which fail to
    // convert and come out as -1.
    auto number = [](const QString &v) {
        bool ok = false;
        const qint64 n = v.toLongLong(&ok);
        return ok ? n : qint64(-1);
    };
    auto flush = [&] {
        if (!d.unit.isEmpty())
            out << d;
        d = ServiceDetails();
    };
    for (const QString &line : text.split(QLatin1Char('\n'))) {
        if (line.trimmed().isEmpty()) {
            flush();
            continue;
        }
        const int eq = line.indexOf(QLatin1Char('='));
        if (eq < 0)
            continue;
        const QString key = line.left(eq);
        const QString value = line.mid(eq + 1);
        if (key == QLatin1String("Id"))
            d.unit = value;
        else if (key == QLatin1String("Description"))
            d.description = value;
        else if (key == QLatin1String("LoadState"))
            d.load = value;
        else if (key == QLatin1String("ActiveState"))
            d.active = value;
        else if (key == QLatin1String("SubState"))
            d.sub = value;
        else if (key == QLatin1String("UnitFileState"))
            d.unitFileState = value;
        else if (key == QLatin1String("Result"))
            d.result = value;
        else if (key == QLatin1String("FragmentPath"))
            d.fragmentPath = value;
        else if (key == QLatin1String("ActiveEnterTimestampMonotonic"))
            d.activeSinceUs = qMax<qint64>(0, number(value));
        else if (key == QLatin1String("InactiveEnterTimestampMonotonic"))
            d.inactiveSinceUs = qMax<qint64>(0, number(value));
        else if (key == QLatin1String("MainPID"))
            d.mainPid = qMax<qint64>(0, number(value));
        else if (key == QLatin1String("MemoryCurrent"))
            d.memoryBytes = number(value);
        else if (key == QLatin1String("CPUUsageNSec"))
            d.cpuNs = number(value);
        else if (key == QLatin1String("TasksCurrent"))
            d.tasks = number(value);
        else if (key == QLatin1String("NRestarts"))
            d.restarts = int(qMax<qint64>(0, number(value)));
        else if (key == QLatin1String("CanReload"))
            d.canReload = value == QLatin1String("yes");
    }
    flush();
    return out;
}

qint64 monotonicNowUs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return qint64(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

// ── This machine ─────────────────────────────────────────────────────────────

MachineInfo readMachineInfo()
{
    MachineInfo m;
    m.hostName = QSysInfo::machineHostName();
    m.nixosVersion = readLine(QStringLiteral("/run/current-system/nixos-version"));
    m.kernel = QSysInfo::kernelVersion();

    const QString cpuinfo = QString::fromUtf8(readFile(QStringLiteral("/proc/cpuinfo")));
    for (const QString &line : cpuinfo.split(QLatin1Char('\n'))) {
        if (line.startsWith(QLatin1String("processor")))
            ++m.threads;
        else if (m.cpuModel.isEmpty() && line.startsWith(QLatin1String("model name")))
            m.cpuModel = line.section(QLatin1Char(':'), 1).simplified();
    }

    m.uptimeSeconds = readLine(QStringLiteral("/proc/uptime")).section(QLatin1Char(' '), 0, 0)
                          .toDouble();
    const QStringList load = readLine(QStringLiteral("/proc/loadavg")).split(QLatin1Char(' '));
    if (load.size() >= 3) {
        m.load1 = load.at(0).toDouble();
        m.load5 = load.at(1).toDouble();
        m.load15 = load.at(2).toDouble();
    }
    return m;
}

Snapshot takeSnapshot()
{
    Snapshot s;
    s.takenAtMs = QDateTime::currentMSecsSinceEpoch();
    s.machine = readMachineInfo();
    s.batteries = readBatteries();
    s.cpu = parseProcStat(readFile(QStringLiteral("/proc/stat")));
    s.memory = parseMeminfo(readFile(QStringLiteral("/proc/meminfo")));
    s.network = parseNetDev(readFile(QStringLiteral("/proc/net/dev")));
    s.gpus = readSysfsGpus();
    s.sensors = readTemperatures();
    s.processes = readProcesses();
    for (auto it = s.processes.cbegin(); it != s.processes.cend(); ++it)
        s.users.insert(it.key(), userName(it->uid));
    s.sockets = readTcpSockets();
    s.processSockets = readProcessSockets(s.processes.keys());
    return s;
}

QString formatDuration(double seconds)
{
    const qint64 minutes = qint64(seconds / 60);
    const qint64 days = minutes / (60 * 24);
    const qint64 hours = (minutes / 60) % 24;
    if (days > 0)
        return QStringLiteral("%1 d %2 h").arg(days).arg(hours);
    if (hours > 0)
        return QStringLiteral("%1 h %2 min").arg(hours).arg(minutes % 60);
    if (minutes > 0)
        return QStringLiteral("%1 min").arg(minutes);
    return QStringLiteral("%1 s").arg(qint64(seconds));
}

} // namespace SystemMonitor
} // namespace nixm
