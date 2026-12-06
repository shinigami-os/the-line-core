#pragma once

#include <QObject>
#include <QThread>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class BacklightWorker : public QObject {
    Q_OBJECT
public:
    BacklightWorker();

public slots:
    void discover();
    void setActive(bool active);

signals:
    void found(const QString &device, double max, double value);
    void level(double value);

private:
    void poll();

    QTimer m_timer;
    QString m_path;
    double m_max = 0;
    double m_last = -1;   // the level last reported: what is read again and found the same wakes nobody
};

// The backlight's level, read straight from /sys/class/backlight once a second (no brightnessctl process) and only
// while `active`; brightnessctl is run once to learn which device it drives and its maximum. Setting stays with
// brightnessctl (it has the permission to write).
class BacklightReader : public QObject {
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(double value READ value NOTIFY valueChanged FINAL)   // 0..1
    Q_PROPERTY(bool available READ available NOTIFY availableChanged FINAL)
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged FINAL)

public:
    explicit BacklightReader(QObject *parent = nullptr);
    ~BacklightReader() override;

    double value() const { return m_value; }
    bool available() const { return m_available; }
    bool active() const { return m_active; }
    void setActive(bool active);

    // The level brightnessctl is about to set, so the reader doesn't report it back as a change from outside.
    Q_INVOKABLE void expect(double value) { m_value = value; }

signals:
    void valueChanged();
    void availableChanged();
    void activeChanged();

private:
    QThread m_thread;
    BacklightWorker *m_worker;
    double m_value = 0;
    bool m_available = false;
    bool m_active = true;
};
