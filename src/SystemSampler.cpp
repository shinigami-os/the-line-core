#include "SystemSampler.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {

QByteArray slurp(const QString &path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

QString firstLine(const QString &path)
{
    return QString::fromUtf8(slurp(path)).section(u'\n', 0, 0).trimmed();
}

QString groupOf(const QString &chip)
{
    static const QHash<QString, QString> groups = {
        {"coretemp", "CPU"}, {"k10temp", "CPU"}, {"zenpower", "CPU"}, {"cpu_thermal", "CPU"}, {"amdgpu", "GPU"},
        {"radeon", "GPU"}, {"nouveau", "GPU"}, {"nvme", "Disk"}, {"drivetemp", "Disk"}, {"acpitz", "Board"},
        {"pch_cometlake", "Board"},
    };
    const auto it = groups.constFind(chip);
    if (it != groups.constEnd())
        return *it;
    return chip.startsWith("iwlwifi") ? QStringLiteral("Wi-Fi") : chip;
}

int groupOrder(const QString &group)
{
    static const QStringList order = {"CPU", "GPU", "Disk", "Board", "Wi-Fi"};
    const int i = order.indexOf(group);
    return i < 0 ? 99 : i;
}

// The first run of digits of a label ("Core 10" -> 10), so cores come in their own order.
int numberIn(const QString &label)
{
    static const QRegularExpression digits(QStringLiteral("\\d+"));
    const auto m = digits.match(label);
    return m.hasMatch() ? m.captured().toInt() : 0;
}

QString nameOf(const QString &chip, QString label)
{
    static const QRegularExpression package(QStringLiteral("^Package id \\d+$"));
    label.replace(package, "Package");
    if (!label.isEmpty())
        return label;
    if (chip == "acpitz")
        return "ACPI";
    if (chip == "nvme")
        return "Drive";
    return chip.startsWith("iwlwifi") ? QStringLiteral("Card") : chip;
}

// Every hwmon temperature, read straight from sysfs: no process, no shell.
void readSensors(Snapshot &out, bool wantList)
{
    static const QRegularExpression coreTemp(QStringLiteral("^T(ctl|die)$"));
    static const QRegularExpression gpuLabel(QStringLiteral("edge|junction"));

    int cpuRank = 9;
    const QDir hwmon("/sys/class/hwmon");
    for (const QString &h : hwmon.entryList({"hwmon*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString base = hwmon.filePath(h);
        const QString chip = firstLine(base + "/name");
        if (chip.isEmpty())
            continue;
        const QString group = groupOf(chip);
        const QDir dir(base);
        for (const QString &file : dir.entryList({"temp*_input"}, QDir::Files, QDir::Name)) {
            const QString stem = base + "/" + file.chopped(6);
            bool ok = false;
            const double c = firstLine(base + "/" + file).toDouble(&ok) / 1000.0;
            if (!ok || !std::isfinite(c) || c <= 0)
                continue;
            const QString label = firstLine(stem + "_label");
            const int rounded = int(std::lround(c));

            if (wantList) {
                bool critOk = false;
                const double crit = firstLine(stem + "_crit").toDouble(&critOk) / 1000.0;
                out.temps.append({group, nameOf(chip, label), rounded, critOk && crit != 0 ? crit : qQNaN()});
            }
            // the CPU's one figure: the package (Intel), Tctl / Tdie (AMD), else the first CPU sensor, else the board
            const int rank = label.startsWith("Package") || coreTemp.match(label).hasMatch() ? 0
                : group == "CPU" ? 1 : chip == "acpitz" ? 2 : 9;
            if (rank < cpuRank) {
                cpuRank = rank;
                out.cpuTemp = rounded;
            }
            if (group == "GPU" && (std::isnan(out.gpuTemp) || gpuLabel.match(label).hasMatch()))
                out.gpuTemp = std::max(std::isnan(out.gpuTemp) ? 0.0 : out.gpuTemp, double(rounded));
        }
    }
    if (wantList) {
        std::stable_sort(out.temps.begin(), out.temps.end(), [](const TempReading &a, const TempReading &b) {
            if (groupOrder(a.group) != groupOrder(b.group))
                return groupOrder(a.group) < groupOrder(b.group);
            if (const int g = QString::localeAwareCompare(a.group, b.group))
                return g < 0;
            const bool pa = a.label.startsWith("Package"), pb = b.label.startsWith("Package");
            if (pa != pb)
                return pa;
            return numberIn(a.label) < numberIn(b.label);
        });
    }
}

} // namespace

void SamplerWorker::sample(bool sensorsToo)
{
    Snapshot s;
    const bool watching = m_watching->load();

    // /proc/stat: every line "cpu" or "cpuN", then user nice system idle iowait ...
    QList<double> cores;
    for (const QByteArray &line : slurp("/proc/stat").split('\n')) {
        if (!line.startsWith("cpu"))
            continue;
        const QList<QByteArray> f = line.simplified().split(' ');
        if (f.size() < 6)
            continue;
        double total = 0;
        for (int i = 1; i < f.size(); ++i)
            total += f[i].toDouble();
        const double idle = f[4].toDouble() + f[5].toDouble();
        Prev &p = m_prev[f[0]];
        const double load = p.total > 0 && total > p.total ? 1 - (idle - p.idle) / (total - p.total) : 0;
        p = {idle, total};
        if (f[0] == "cpu")
            s.cpu = load;
        else
            cores.append(load);
    }
    if (watching || !m_haveCores) {
        s.haveCores = true;
        s.cores = cores;
        m_haveCores = !cores.isEmpty();
    }

    QHash<QByteArray, double> mem;
    for (const QByteArray &line : slurp("/proc/meminfo").split('\n')) {
        const int colon = line.indexOf(':');
        if (colon > 0)
            mem.insert(line.left(colon), line.mid(colon + 1).trimmed().split(' ').value(0).toDouble());
    }
    s.ramTotalKiB = mem.value("MemTotal");
    s.ramUsedKiB = s.ramTotalKiB - mem.value("MemAvailable");
    s.swapTotalKiB = mem.value("SwapTotal");
    s.swapUsedKiB = s.swapTotalKiB - mem.value("SwapFree");
    s.ram = s.ramTotalKiB > 0 ? s.ramUsedKiB / s.ramTotalKiB : 0;
    s.swap = s.swapTotalKiB > 0 ? s.swapUsedKiB / s.swapTotalKiB : 0;

    const QList<QByteArray> loads = slurp("/proc/loadavg").simplified().split(' ');
    s.load = QString::fromLatin1(loads.mid(0, 3).join(' '));
    // whole minutes: nothing shows the seconds, and a value that changes every second rebuilds the labels
    s.uptime = std::floor(slurp("/proc/uptime").split(' ').value(0).toDouble() / 60) * 60;

    if (sensorsToo) {
        s.haveSensors = true;
        s.haveTemps = watching;
        readSensors(s, watching);
    }
    emit done(s);
}

SystemSampler::SystemSampler(QObject *parent) : QObject(parent), m_worker(new SamplerWorker(&m_watchingFlag))
{
    qRegisterMetaType<Snapshot>();
    m_worker->moveToThread(&m_thread);
    connect(m_worker, &SamplerWorker::done, this, &SystemSampler::apply, Qt::QueuedConnection);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.setObjectName("thelinecore-sampler");
    m_thread.start();
}

SystemSampler::~SystemSampler()
{
    m_thread.quit();
    m_thread.wait();
}

void SystemSampler::tick()
{
    if (m_busy)
        return;
    m_busy = true;
    const bool sensors = m_sensorsDue || (m_count++ % 2 == 0);
    m_sensorsDue = false;
    QMetaObject::invokeMethod(m_worker, "sample", Qt::QueuedConnection, Q_ARG(bool, sensors));
}

void SystemSampler::setWatching(bool watching)
{
    if (m_watching == watching)
        return;
    m_watching = watching;
    m_watchingFlag = watching;
    // the list of sensors is wanted now, not on the next sensor round
    m_sensorsDue = watching;
    emit watchingChanged();
    if (watching)
        tick();
}

void SystemSampler::apply(const Snapshot &n)
{
    m_busy = false;

#define SET(field, signal) \
    if (m_s.field != n.field) { m_s.field = n.field; emit signal(); }
    SET(cpu, cpuChanged)
    SET(ram, ramChanged)
    SET(swap, swapChanged)
    SET(ramUsedKiB, ramUsedKiBChanged)
    SET(ramTotalKiB, ramTotalKiBChanged)
    SET(swapUsedKiB, swapUsedKiBChanged)
    SET(swapTotalKiB, swapTotalKiBChanged)
    SET(load, loadChanged)
    SET(uptime, uptimeChanged)
#undef SET

    if (n.haveCores && m_s.cores != n.cores) {
        m_s.cores = n.cores;
        emit coresChanged();
    }

    if (n.haveSensors) {
        // NaN != NaN: compare the way a reading is meant (both absent is no change)
        auto differs = [](double a, double b) { return std::isnan(a) != std::isnan(b) || (!std::isnan(a) && a != b); };
        if (differs(m_s.cpuTemp, n.cpuTemp)) {
            m_s.cpuTemp = n.cpuTemp;
            emit cpuTempChanged();
        }
        if (differs(m_s.gpuTemp, n.gpuTemp)) {
            m_s.gpuTemp = n.gpuTemp;
            emit gpuTempChanged();
        }
        if (n.haveTemps && n.temps != m_tempList) {
            m_tempList = n.temps;
            m_temps.clear();
            m_temps.reserve(n.temps.size());
            for (const TempReading &t : n.temps)
                m_temps.append(QVariantMap{{"group", t.group}, {"label", t.label}, {"c", t.c}, {"crit", t.crit}});
            emit tempsChanged();
        }
    }
    emit sampled();
}
