#include "CavaReader.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <algorithm>
#include <csignal>
#include <sys/prctl.h>

namespace {

QByteArray config(int count)
{
    return "[general]\nbars = " + QByteArray::number(count) + "\nframerate = 60\nautosens = 1\nsleep_timer = 1\n"
           "lower_cutoff_freq = 40\nhigher_cutoff_freq = 12000\n"
           "[output]\nchannels = mono\nmono_option = average\nmethod = raw\nraw_target = /dev/stdout\ndata_format = ascii\nascii_max_range = 1000\n"
           "bar_delimiter = 59\nframe_delimiter = 10\n"
           "[smoothing]\nnoise_reduction = 0.7\nmonstercat = 1\n";
}

} // namespace

CavaWorker::~CavaWorker()
{
    stop();
}

void CavaWorker::start(const QString &confFile, int count)
{
    stop();
    m_count = count;
    QDir().mkpath(QFileInfo(confFile).absolutePath());
    QFile conf(confFile);
    if (!conf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit ended();
        return;
    }
    conf.write(config(count));
    conf.close();

    m_proc = new QProcess(this);
    m_proc->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    // cava must not outlive the shell (a crash or a kill gives no destructor a chance to stop it)
    m_proc->setChildProcessModifier([] { prctl(PR_SET_PDEATHSIG, SIGTERM); });
    connect(m_proc, &QProcess::readyReadStandardOutput, this, &CavaWorker::readLines);
    connect(m_proc, &QProcess::finished, this, [this] {
        // a stopped reader has already let go of the process; this is cava ending by itself
        if (!m_proc)
            return;
        m_proc->deleteLater();
        m_proc = nullptr;
        m_last.clear();
        emit ended();
    });
    m_proc->start("cava", {"-p", confFile});
}

void CavaWorker::stop()
{
    if (!m_proc)
        return;
    QProcess *p = m_proc;
    m_proc = nullptr;
    p->disconnect(this);
    p->terminate();
    if (!p->waitForFinished(1000)) {
        p->kill();
        p->waitForFinished(1000);
    }
    delete p;
    m_buffer.clear();
    m_last.clear();
}

void CavaWorker::readLines()
{
    m_buffer += m_proc->readAllStandardOutput();
    const int end = m_buffer.lastIndexOf('\n');
    if (end < 0)
        return;
    // several frames may have piled up: only the newest is drawn
    const int start = end > 0 ? m_buffer.lastIndexOf('\n', end - 1) + 1 : 0;
    const QByteArray line = m_buffer.mid(start, end - start);
    m_buffer.remove(0, end + 1);
    if (line == m_last)
        return;
    m_last = line;

    const QList<QByteArray> parts = line.split(';');
    QList<double> out(m_count);
    for (int i = 0; i < m_count; ++i)
        out[i] = std::min(1.0, parts.value(i).toDouble() / 1000.0);
    emit bars(out);
}

CavaReader::CavaReader(QObject *parent) : QObject(parent), m_worker(new CavaWorker)
{
    qRegisterMetaType<QList<double>>();
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(m_worker, &CavaWorker::bars, this, [this](const QList<double> &bars) {
        m_bars = bars;
        emit barsChanged();
    });
    connect(m_worker, &CavaWorker::ended, this, [this] {
        m_bars.clear();
        emit barsChanged();
    });
    m_thread.setObjectName("thelinecore-cava");
    m_thread.start();
}

CavaReader::~CavaReader()
{
    QMetaObject::invokeMethod(m_worker, [w = m_worker] { w->stop(); }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

void CavaReader::startNow()
{
    if (m_running && !m_confFile.isEmpty())
        QMetaObject::invokeMethod(m_worker, [w = m_worker, conf = m_confFile, n = m_count] { w->start(conf, n); }, Qt::QueuedConnection);
}

void CavaReader::setRunning(bool running)
{
    if (m_running == running)
        return;
    m_running = running;
    if (running) {
        startNow();
    } else {
        QMetaObject::invokeMethod(m_worker, [w = m_worker] { w->stop(); }, Qt::QueuedConnection);
        if (!m_bars.isEmpty()) {
            m_bars.clear();
            emit barsChanged();
        }
    }
    emit runningChanged();
}

void CavaReader::setCount(int count)
{
    // (a negative count used to abort the whole shell: std::bad_alloc in the worker)
    count = std::clamp(count, 1, 512);
    if (m_count == count)
        return;
    m_count = count;
    startNow();
    emit countChanged();
}

void CavaReader::setConfFile(const QString &confFile)
{
    if (m_confFile == confFile)
        return;
    m_confFile = confFile;
    startNow();
    emit confFileChanged();
}
