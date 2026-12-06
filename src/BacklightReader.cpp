#include "BacklightReader.h"

#include <QFile>
#include <QProcess>
#include <cmath>

BacklightWorker::BacklightWorker() : m_timer(this)
{
    m_timer.setInterval(1000);
    connect(&m_timer, &QTimer::timeout, this, &BacklightWorker::poll);
}

void BacklightWorker::discover()
{
    // device,class,current,percent,max
    QProcess p;
    p.start("brightnessctl", {"-m"});
    if (!p.waitForFinished(3000))
        return;
    const QStringList f = QString::fromUtf8(p.readAllStandardOutput()).trimmed().split(',');
    if (f.size() < 5 || f[1] != "backlight" || f[4].toDouble() <= 0)
        return;
    m_max = f[4].toDouble();
    m_path = "/sys/class/backlight/" + f[0] + "/brightness";
    emit found(f[0], m_max, f[2].toDouble() / m_max);
}

void BacklightWorker::setActive(bool active)
{
    if (active && !m_path.isEmpty()) {
        m_last = -1;   // what was set while it wasn't looked at is told once
        poll();
        m_timer.start();
    } else {
        m_timer.stop();
    }
}

void BacklightWorker::poll()
{
    QFile f(m_path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    bool ok = false;
    const double v = f.readAll().trimmed().toDouble(&ok) / m_max;
    // a change is reported, the same level again is not: the GUI thread used to be woken once a second for nothing
    if (ok && std::isfinite(v) && v != m_last) {
        m_last = v;
        emit level(v);
    }
}

BacklightReader::BacklightReader(QObject *parent) : QObject(parent), m_worker(new BacklightWorker)
{
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &BacklightWorker::found, this, [this](const QString &, double, double value) {
        m_value = value;
        m_available = true;
        emit availableChanged();
        emit valueChanged();
        QMetaObject::invokeMethod(m_worker, [w = m_worker, on = m_active] { w->setActive(on); }, Qt::QueuedConnection);
    });
    connect(m_worker, &BacklightWorker::level, this, [this](double value) {
        // below a step of the slider: the hardware rounding, not a change
        if (std::abs(value - m_value) > 0.004) {
            m_value = value;
            emit valueChanged();
        }
    });
    m_thread.setObjectName("thelinecore-backlight");
    m_thread.start();
    QMetaObject::invokeMethod(m_worker, [w = m_worker] { w->discover(); }, Qt::QueuedConnection);
}

BacklightReader::~BacklightReader()
{
    m_thread.quit();
    m_thread.wait();
}

void BacklightReader::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (m_available)
        QMetaObject::invokeMethod(m_worker, [w = m_worker, on = active] { w->setActive(on); }, Qt::QueuedConnection);
    emit activeChanged();
}
