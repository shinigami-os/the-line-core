// SystemSampler against fixture trees: a folder that stands for / with a /proc and a /sys/class/hwmon made here.
#include "SystemSampler.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>
#include <cmath>

namespace {

void put(const QString &root, const QString &path, const QString &text)
{
    const QString full = root + path;
    QDir().mkpath(QFileInfo(full).absolutePath());
    QFile f(full);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(full));
    f.write(text.toUtf8());
}

// one hwmon chip: name, and inputs as {file stem, label, milli-degrees, crit milli-degrees ("" = none)}
struct Input {
    QString stem, label, milli, crit;
};
void chip(const QString &root, const QString &hwmon, const QString &name, const QList<Input> &inputs)
{
    put(root, "/sys/class/hwmon/" + hwmon + "/name", name + "\n");
    for (const Input &i : inputs) {
        put(root, "/sys/class/hwmon/" + hwmon + "/" + i.stem + "_input", i.milli + "\n");
        if (!i.label.isEmpty())
            put(root, "/sys/class/hwmon/" + hwmon + "/" + i.stem + "_label", i.label + "\n");
        if (!i.crit.isEmpty())
            put(root, "/sys/class/hwmon/" + hwmon + "/" + i.stem + "_crit", i.crit + "\n");
    }
}

QString stat(int idle, int busy)
{
    // user nice system idle iowait irq softirq steal guest guest_nice
    return QString("cpu  %1 0 0 %2 0 0 0 0 0 0\ncpu0 %1 0 0 %2 0 0 0 0 0 0\n").arg(busy).arg(idle);
}

} // namespace

class SamplerTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { qRegisterMetaType<Snapshot>(); }

    void load_comes_from_two_samples()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        put(r, "/proc/meminfo", "MemTotal: 1000 kB\nMemAvailable: 250 kB\nSwapTotal: 0 kB\nSwapFree: 0 kB\n");
        put(r, "/proc/loadavg", "0.42 0.38 0.30 1/200 999\n");
        put(r, "/proc/uptime", "7260.55 100.0\n");
        SystemSampler s;
        s.setRoot(r);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        s.tick();
        QVERIFY(sampled.wait(2000));
        QCOMPARE(s.cpu(), 0.0);   // nothing before it to compare with
        // 100 more ticks of which 25 busy: 25 %
        put(r, "/proc/stat", stat(1075, 125));
        s.tick();
        QVERIFY(sampled.wait(2000));
        QVERIFY(std::abs(s.cpu() - 0.25) < 1e-9);
    }

    void guest_time_is_not_counted_twice()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        // a KVM guest ran: guest (50) is already inside user (100 + 50), so the total is user+idle only
        put(r, "/proc/stat", "cpu  100 0 0 900 0 0 0 0 50 0\ncpu0 100 0 0 900 0 0 0 0 50 0\n");
        SystemSampler s;
        s.setRoot(r);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        s.tick();
        QVERIFY(sampled.wait(2000));
        put(r, "/proc/stat", "cpu  200 0 0 1000 0 0 0 0 150 0\ncpu0 200 0 0 1000 0 0 0 0 150 0\n");
        s.tick();
        QVERIFY(sampled.wait(2000));
        // 100 busy of 200: 50 % (counting guest again it would have been 100/300... 150+100 of 400)
        QVERIFY2(std::abs(s.cpu() - 0.5) < 1e-9, qPrintable(QString::number(s.cpu())));
    }

    void memory_load_and_uptime()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        put(r, "/proc/meminfo", "MemTotal: 1000 kB\nMemAvailable: 250 kB\nSwapTotal: 400 kB\nSwapFree: 300 kB\n");
        put(r, "/proc/loadavg", "0.42 0.38 0.30 1/200 999\n");
        put(r, "/proc/uptime", "7260.55 100.0\n");
        SystemSampler s;
        s.setRoot(r);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        s.tick();
        QVERIFY(sampled.wait(2000));
        QCOMPARE(s.ramTotalKiB(), 1000.0);
        QCOMPARE(s.ramUsedKiB(), 750.0);
        QCOMPARE(s.ram(), 0.75);
        QCOMPARE(s.swapUsedKiB(), 100.0);
        QCOMPARE(s.swap(), 0.25);
        QCOMPARE(s.load(), QString("0.42 0.38 0.30"));
        QCOMPARE(s.uptime(), 7260.0);   // whole minutes
    }

    void sensors_at_rest_are_the_cpu_and_the_gpu()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        chip(r, "hwmon0", "acpitz", {{"temp1", "", "47000", "100000"}});
        chip(r, "hwmon1", "coretemp", {{"temp1", "Package id 0", "55400", "100000"}, {"temp2", "Core 0", "52000", ""}});
        chip(r, "hwmon2", "amdgpu", {{"temp1", "edge", "61000", ""}, {"temp2", "junction", "66000", ""}, {"temp3", "mem", "70000", ""}});
        chip(r, "hwmon3", "thinkpad", {{"temp1", "unused", "0", ""}});   // an input that reads nothing is not a sensor
        SystemSampler s;
        s.setRoot(r);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        s.tick();
        QVERIFY(sampled.wait(2000));
        QCOMPARE(s.cpuTemp(), 55.0);    // the package, not the board's 47 or a core's 52
        QCOMPARE(s.gpuTemp(), 66.0);    // the hottest of edge and junction, the memory's 70 is not counted
        QVERIFY(s.temps().isEmpty());   // the list is only for the dashboard
    }

    void sensors_list_while_watching()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        chip(r, "hwmon0", "acpitz", {{"temp1", "", "47000", "100000"}});
        chip(r, "hwmon1", "coretemp", {{"temp1", "Package id 0", "55400", "100000"}, {"temp2", "Core 10", "52000", ""}, {"temp3", "Core 2", "51000", ""}});
        chip(r, "hwmon2", "nvme", {{"temp1", "Composite", "38000", "84850"}});
        chip(r, "hwmon3", "thinkpad", {{"temp1", "unused", "0", ""}});
        SystemSampler s;
        s.setRoot(r);
        s.setWatching(true);   // asks for a sample at once
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        QVERIFY(sampled.wait(2000));
        const QVariantList t = s.temps();
        QStringList seen;
        for (const QVariant &v : t) {
            const QVariantMap m = v.toMap();
            seen << m["group"].toString() + "/" + m["label"].toString() + "=" + m["c"].toString();
        }
        // CPU first (the package first, cores in number order: 2 before 10), then the disk, then the board
        QCOMPARE(seen, (QStringList{"CPU/Package=55", "CPU/Core 2=51", "CPU/Core 10=52", "Disk/Composite=38", "Board/ACPI=47"}));
        QCOMPARE(t.first().toMap()["crit"].toDouble(), 100.0);
    }

    void a_sensor_that_went_away_leaves_the_list()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        chip(r, "hwmon1", "coretemp", {{"temp1", "Package id 0", "55400", ""}});
        chip(r, "hwmon2", "nvme", {{"temp1", "Composite", "38000", ""}});
        SystemSampler s;
        s.setRoot(r);
        s.setWatching(true);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        QVERIFY(sampled.wait(2000));
        QCOMPARE(s.temps().size(), 2);
        QVERIFY(QDir(r + "/sys/class/hwmon/hwmon2").removeRecursively());
        // the dashboard closes (samples go on at rest, a second apart) and opens again: the topology is looked at again
        s.setWatching(false);
        s.tick();
        QVERIFY(sampled.wait(2000));
        s.setWatching(true);
        QVERIFY(sampled.wait(2000));
        QCOMPARE(s.temps().size(), 1);
    }

    void sensors_with_the_same_name_are_numbered()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        // a two-socket machine, and a chip with two inputs and no labels
        chip(r, "hwmon0", "coretemp", {{"temp1", "Package id 0", "55000", ""}});
        chip(r, "hwmon1", "coretemp", {{"temp1", "Package id 1", "57000", ""}});
        chip(r, "hwmon2", "nvme", {{"temp1", "", "38000", ""}, {"temp2", "", "40000", ""}});
        SystemSampler s;
        s.setRoot(r);
        s.setWatching(true);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        QVERIFY(sampled.wait(2000));
        QStringList names;
        for (const QVariant &v : s.temps())
            names << v.toMap()["label"].toString();
        QCOMPARE(names, (QStringList{"Package 1", "Package 2", "Drive 1", "Drive 2"}));
    }

    void prepared_figures_wait_for_publish()
    {
        QTemporaryDir dir;
        const QString r = dir.path();
        put(r, "/proc/stat", stat(1000, 100));
        SystemSampler s;
        s.setRoot(r);
        QSignalSpy sampled(&s, &SystemSampler::sampled);
        s.tick();
        QVERIFY(sampled.wait(2000));
        sampled.clear();
        put(r, "/proc/stat", stat(1075, 125));
        s.prepare();
        QTest::qWait(300);   // long enough for the worker thread to be done
        QCOMPARE(sampled.count(), 0);
        QCOMPARE(s.cpu(), 0.0);
        s.publish();
        QCOMPARE(sampled.count(), 1);
        QVERIFY(std::abs(s.cpu() - 0.25) < 1e-9);
        s.publish();   // nothing is waiting: nothing happens
        QCOMPARE(sampled.count(), 1);
    }
};

QTEST_MAIN(SamplerTest)
#include "tst_sampler.moc"
