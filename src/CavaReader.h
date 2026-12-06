#pragma once

#include <QList>
#include <QObject>
#include <QProcess>
#include <QThread>
#include <QtQml/qqmlregistration.h>

class CavaWorker : public QObject {
    Q_OBJECT
public:
    CavaWorker() = default;
    ~CavaWorker() override;

public slots:
    void start(const QString &confFile, int count);
    void stop();

signals:
    void bars(const QList<double> &bars);
    void ended();

private:
    void readLines();

    QProcess *m_proc = nullptr;
    QByteArray m_buffer;
    QByteArray m_last;
    int m_count = 0;
};

// cava's frequency bars (0..1 each, lowest first). cava is run and its 60 lines a second parsed on a thread of its
// own: the GUI thread only gets a frame that differs from the last one, so silence costs it nothing.
class CavaReader : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QList<double> bars READ bars NOTIFY barsChanged FINAL)
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged FINAL)
    Q_PROPERTY(int count READ count WRITE setCount NOTIFY countChanged FINAL)
    // Where cava's config is written (its directory is made).
    Q_PROPERTY(QString confFile READ confFile WRITE setConfFile NOTIFY confFileChanged FINAL)

public:
    explicit CavaReader(QObject *parent = nullptr);
    ~CavaReader() override;

    QList<double> bars() const { return m_bars; }
    bool running() const { return m_running; }
    int count() const { return m_count; }
    QString confFile() const { return m_confFile; }
    void setRunning(bool running);
    void setCount(int count);
    void setConfFile(const QString &confFile);

signals:
    void barsChanged();
    void runningChanged();
    void countChanged();
    void confFileChanged();

private:
    void startNow();

    QThread m_thread;
    CavaWorker *m_worker;
    QList<double> m_bars;
    QString m_confFile;
    int m_count = 64;
    bool m_running = false;
};
