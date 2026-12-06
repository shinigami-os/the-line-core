#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <atomic>

struct TempReading {
    QString group;
    QString label;
    int c = 0;
    double crit = 0;

    bool operator==(const TempReading &o) const
    {
        return group == o.group && label == o.label && c == o.c
            && ((qIsNaN(crit) && qIsNaN(o.crit)) || crit == o.crit);
    }
};

struct Snapshot {
    double cpu = 0;
    bool haveCores = false;
    QList<double> cores;
    double ram = 0, swap = 0;
    double ramUsedKiB = 0, ramTotalKiB = 0, swapUsedKiB = 0, swapTotalKiB = 0;
    QString load;
    double uptime = 0;
    bool haveSensors = false;
    bool haveTemps = false;
    double cpuTemp = qQNaN();
    double gpuTemp = qQNaN();
    QList<TempReading> temps;
};
Q_DECLARE_METATYPE(Snapshot)

// Reads /proc and the hwmon sensors on a thread of its own and hands the GUI thread one finished snapshot per sample;
// a property only changes (and only wakes its bindings) when its value did.
class SamplerWorker : public QObject {
    Q_OBJECT
public:
    explicit SamplerWorker(std::atomic<bool> *watching) : m_watching(watching) {}
    ~SamplerWorker() override;

public slots:
    // `root`: a folder standing for / ("" = the real one); /proc and /sys are read under it
    void sample(bool sensorsToo, const QString &root);

signals:
    void done(const Snapshot &snapshot);

private:
    // One hwmon temperature input, found once. Only the CPU's and the GPU's are read at rest, through a file descriptor kept
    // open (a read is then one pread); all of them while the dashboard shows the list.
    struct Sensor {
        QString input;
        QString group;
        QString name;
        double crit = 0;
        int cpuRank = 9;
        bool gpu = false;     // counts towards the GPU's one figure
        int fd = -1;
    };

    void discover(const QString &root);
    bool readMilli(Sensor &sensor, double &celsius);
    void readSensors(Snapshot &out, bool wantList, const QString &root);
    void closeSensors();

    struct Prev {
        double idle = 0, total = 0;
    };
    QHash<QByteArray, Prev> m_prev;
    bool m_haveCores = false;
    std::atomic<bool> *m_watching;
    QList<Sensor> m_sensors;
    int m_cpuSensor = -1;
    bool m_mapped = false;
    QString m_mappedRoot;
    bool m_listFresh = false;   // the topology was looked at for the dashboard's list
};

class SystemSampler : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(double cpu READ cpu NOTIFY cpuChanged FINAL)
    Q_PROPERTY(QList<double> cores READ cores NOTIFY coresChanged FINAL)
    Q_PROPERTY(double ram READ ram NOTIFY ramChanged FINAL)
    Q_PROPERTY(double swap READ swap NOTIFY swapChanged FINAL)
    Q_PROPERTY(double ramUsedKiB READ ramUsedKiB NOTIFY ramUsedKiBChanged FINAL)
    Q_PROPERTY(double ramTotalKiB READ ramTotalKiB NOTIFY ramTotalKiBChanged FINAL)
    Q_PROPERTY(double swapUsedKiB READ swapUsedKiB NOTIFY swapUsedKiBChanged FINAL)
    Q_PROPERTY(double swapTotalKiB READ swapTotalKiB NOTIFY swapTotalKiBChanged FINAL)
    Q_PROPERTY(QString load READ load NOTIFY loadChanged FINAL)
    Q_PROPERTY(double uptime READ uptime NOTIFY uptimeChanged FINAL)
    Q_PROPERTY(double cpuTemp READ cpuTemp NOTIFY cpuTempChanged FINAL)
    Q_PROPERTY(double gpuTemp READ gpuTemp NOTIFY gpuTempChanged FINAL)
    Q_PROPERTY(QVariantList temps READ temps NOTIFY tempsChanged FINAL)
    // The dashboard is open: per-core loads and the sensor list are only kept while it is.
    Q_PROPERTY(bool watching READ watching WRITE setWatching NOTIFY watchingChanged FINAL)
    // A folder that stands for / (the tests' fixture trees): /proc and /sys are read under it. "" is the real machine.
    Q_PROPERTY(QString root READ root WRITE setRoot FINAL)

public:
    explicit SystemSampler(QObject *parent = nullptr);
    ~SystemSampler() override;

    double cpu() const { return m_s.cpu; }
    QList<double> cores() const { return m_s.cores; }
    double ram() const { return m_s.ram; }
    double swap() const { return m_s.swap; }
    double ramUsedKiB() const { return m_s.ramUsedKiB; }
    double ramTotalKiB() const { return m_s.ramTotalKiB; }
    double swapUsedKiB() const { return m_s.swapUsedKiB; }
    double swapTotalKiB() const { return m_s.swapTotalKiB; }
    QString load() const { return m_s.load; }
    double uptime() const { return m_s.uptime; }
    double cpuTemp() const { return m_s.cpuTemp; }
    double gpuTemp() const { return m_s.gpuTemp; }
    QVariantList temps() const { return m_temps; }
    bool watching() const { return m_watching; }
    void setWatching(bool watching);
    QString root() const { return m_root; }
    void setRoot(const QString &root) { m_root = root; }

    // One sample, on the clock's tick. The sensors are read every second one (and at once when the dashboard opens). The
    // figures are taken in as soon as the sample is done.
    Q_INVOKABLE void tick();

    // The same sample, but kept back: its figures change nothing until publish(). A shell that wants them to land in the same
    // frame as something else (the clock's new second) takes the sample a moment earlier and publishes it at that moment.
    Q_INVOKABLE void prepare();
    Q_INVOKABLE void publish();

signals:
    void cpuChanged();
    void coresChanged();
    void ramChanged();
    void swapChanged();
    void ramUsedKiBChanged();
    void ramTotalKiBChanged();
    void swapUsedKiBChanged();
    void swapTotalKiBChanged();
    void loadChanged();
    void uptimeChanged();
    void cpuTempChanged();
    void gpuTempChanged();
    void tempsChanged();
    void watchingChanged();
    // One snapshot has been taken in, whether or not anything in it differed (the history follows this).
    void sampled();

private:
    void request(bool hold);
    void received(const Snapshot &snapshot);
    void apply(const Snapshot &snapshot);

    QThread m_thread;
    SamplerWorker *m_worker;
    Snapshot m_s;
    QVariantList m_temps;
    QList<TempReading> m_tempList;
    std::atomic<bool> m_watchingFlag{false};
    bool m_watching = false;
    QString m_root;
    bool m_busy = false;
    bool m_hold = false;          // the sample on its way is kept back until publish()
    bool m_havePending = false;
    Snapshot m_pending;
    bool m_sensorsDue = true;
    int m_count = 0;
};
