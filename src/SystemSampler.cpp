#include "SystemSampler.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <fcntl.h>
#include <unistd.h>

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

} // namespace

SamplerWorker::~SamplerWorker()
{
    closeSensors();
}

void SamplerWorker::closeSensors()
{
    for (Sensor &sensor : m_sensors) {
        if (sensor.fd >= 0)
            ::close(sensor.fd);
    }
    m_sensors.clear();
    m_cpuSensor = -1;
    m_mapped = false;
}

// Every hwmon temperature input there is, with what is needed to show it, looked at once.
void SamplerWorker::discover(const QString &root)
{
    static const QRegularExpression coreTemp(QStringLiteral("^T(ctl|die)$"));
    static const QRegularExpression gpuLabel(QStringLiteral("edge|junction"));

    closeSensors();
    int cpuRank = 9;
    bool haveGpu = false;
    const QDir hwmon(root + "/sys/class/hwmon");
    for (const QString &h : hwmon.entryList({"hwmon*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        const QString base = hwmon.filePath(h);
        const QString chip = firstLine(base + "/name");
        if (chip.isEmpty())
            continue;
        const QString group = groupOf(chip);
        const QDir dir(base);
        for (const QString &file : dir.entryList({"temp*_input"}, QDir::Files, QDir::Name)) {
            const QString stem = base + "/" + file.chopped(6);
            Sensor sensor;
            sensor.input = base + "/" + file;
            double c = 0;
            // an input that reads nothing (an embedded controller's unused slots) is not a sensor
            if (!readMilli(sensor, c)) {
                if (sensor.fd >= 0)
                    ::close(sensor.fd);
                continue;
            }
            const QString label = firstLine(stem + "_label");
            sensor.group = group;
            sensor.name = nameOf(chip, label);
            bool critOk = false;
            const double crit = firstLine(stem + "_crit").toDouble(&critOk) / 1000.0;
            sensor.crit = critOk && crit != 0 ? crit : qQNaN();
            // the CPU's one figure: the package (Intel), Tctl / Tdie (AMD), else the first CPU sensor, else the board
            sensor.cpuRank = label.startsWith("Package") || coreTemp.match(label).hasMatch() ? 0
                : group == "CPU" ? 1 : chip == "acpitz" ? 2 : 9;
            // the GPU's: the first one, and every edge or junction one (the highest of them is shown)
            if (group == "GPU" && (!haveGpu || gpuLabel.match(label).hasMatch())) {
                sensor.gpu = true;
                haveGpu = true;
            }
            if (sensor.cpuRank < cpuRank) {
                cpuRank = sensor.cpuRank;
                m_cpuSensor = m_sensors.size();
            }
            m_sensors.append(sensor);
        }
    }
    // two sensors of one group with the same name (a second package, an unlabelled drive pair) are told apart by a number
    QHash<QString, int> total;
    for (const Sensor &sensor : std::as_const(m_sensors))
        ++total[sensor.group + "\n" + sensor.name];
    QHash<QString, int> seen;
    for (Sensor &sensor : m_sensors) {
        const QString key = sensor.group + "\n" + sensor.name;
        if (total[key] > 1)
            sensor.name += " " + QString::number(++seen[key]);
    }
    m_mapped = true;
    m_mappedRoot = root;
}

// One pread of an input kept open (opened here the first time); false when it can't be read or reads nothing.
bool SamplerWorker::readMilli(Sensor &sensor, double &celsius)
{
    if (sensor.fd < 0)
        sensor.fd = ::open(sensor.input.toLocal8Bit().constData(), O_RDONLY | O_CLOEXEC);
    if (sensor.fd < 0)
        return false;
    char buf[32];
    const ssize_t n = ::pread(sensor.fd, buf, sizeof(buf) - 1, 0);
    if (n <= 0) {
        ::close(sensor.fd);
        sensor.fd = -1;
        return false;
    }
    buf[n] = '\0';
    char *end = nullptr;
    const double milli = std::strtod(buf, &end);
    if (end == buf || !std::isfinite(milli) || milli <= 0)
        return false;
    celsius = milli / 1000.0;
    return true;
}

void SamplerWorker::readSensors(Snapshot &out, bool wantList, const QString &root)
{
    // Looked at again whenever the list is wanted (the dashboard opens): a drive or a USB device may have come or gone.
    if (!m_mapped || m_mappedRoot != root || (wantList && !m_listFresh))
        discover(root);
    m_listFresh = wantList;

    double gpuMax = qQNaN();
    for (int attempt = 0; attempt < 2; ++attempt) {
        bool failed = false;
        gpuMax = qQNaN();
        out.cpuTemp = qQNaN();
        out.temps.clear();
        for (int i = 0; i < m_sensors.size(); ++i) {
            Sensor &sensor = m_sensors[i];
            // at rest only the two that are shown
            if (!wantList && i != m_cpuSensor && !sensor.gpu)
                continue;
            double c = 0;
            if (!readMilli(sensor, c)) {
                failed = true;
                continue;
            }
            const int rounded = int(std::lround(c));
            if (wantList)
                out.temps.append({sensor.group, sensor.name, rounded, sensor.crit});
            if (i == m_cpuSensor)
                out.cpuTemp = rounded;
            if (sensor.gpu)
                gpuMax = std::isnan(gpuMax) ? double(rounded) : std::max(gpuMax, double(rounded));
        }
        // a sensor that went away (the topology changed): look again once
        if (!failed || attempt == 1 || wantList)
            break;
        discover(root);
    }
    out.gpuTemp = gpuMax;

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

void SamplerWorker::sample(bool sensorsToo, const QString &root)
{
    Snapshot s;
    const bool watching = m_watching->load();

    // /proc/stat: every line "cpu" or "cpuN", then user nice system idle iowait ...
    QList<double> cores;
    for (const QByteArray &line : slurp(root + "/proc/stat").split('\n')) {
        if (!line.startsWith("cpu"))
            continue;
        const QList<QByteArray> f = line.simplified().split(' ');
        if (f.size() < 6)
            continue;
        // user nice system idle iowait irq softirq steal: guest and guest_nice are already inside user and nice
        double total = 0;
        for (int i = 1; i < f.size() && i <= 8; ++i)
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
    for (const QByteArray &line : slurp(root + "/proc/meminfo").split('\n')) {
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

    const QList<QByteArray> loads = slurp(root + "/proc/loadavg").simplified().split(' ');
    s.load = QString::fromLatin1(loads.mid(0, 3).join(' '));
    // whole minutes: nothing shows the seconds, and a value that changes every second rebuilds the labels
    s.uptime = std::floor(slurp(root + "/proc/uptime").split(' ').value(0).toDouble() / 60) * 60;

    if (sensorsToo) {
        s.haveSensors = true;
        s.haveTemps = watching;
        readSensors(s, watching, root);
    }
    emit done(s);
}

SystemSampler::SystemSampler(QObject *parent) : QObject(parent), m_worker(new SamplerWorker(&m_watchingFlag))
{
    qRegisterMetaType<Snapshot>();
    m_worker->moveToThread(&m_thread);
    connect(m_worker, &SamplerWorker::done, this, &SystemSampler::received, Qt::QueuedConnection);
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
    request(false);
}

void SystemSampler::prepare()
{
    request(true);
}

void SystemSampler::request(bool hold)
{
    if (m_busy)
        return;
    m_busy = true;
    m_hold = hold;
    const bool sensors = m_sensorsDue || (m_count++ % 2 == 0);
    m_sensorsDue = false;
    QMetaObject::invokeMethod(m_worker, [w = m_worker, sensors, root = m_root] { w->sample(sensors, root); }, Qt::QueuedConnection);
}

// A sample is in: taken in at once, or kept until publish().
void SystemSampler::received(const Snapshot &snapshot)
{
    m_busy = false;
    if (!m_hold) {
        apply(snapshot);
        return;
    }
    // a sample kept back and not yet published is replaced by the newer one, but its sensor round must not be lost
    if (m_havePending) {
        Snapshot merged = snapshot;
        if (!merged.haveSensors && m_pending.haveSensors) {
            merged.haveSensors = true;
            merged.haveTemps = m_pending.haveTemps;
            merged.cpuTemp = m_pending.cpuTemp;
            merged.gpuTemp = m_pending.gpuTemp;
            merged.temps = m_pending.temps;
        }
        m_pending = merged;
    } else {
        m_pending = snapshot;
    }
    m_havePending = true;
}

void SystemSampler::publish()
{
    if (!m_havePending)
        return;
    m_havePending = false;
    apply(m_pending);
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
