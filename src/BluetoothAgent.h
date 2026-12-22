#pragma once

#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusServiceWatcher>
#include <QObject>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// What BlueZ asks while a device is being paired (org.bluez.Agent1), one question at a time: `kind` says which, and
// accept() or reject() answers it. Nothing is ever accepted without them.
//   confirm    is `code` on the device's screen too?
//   authorize  a device with no screen wants to pair
//   service    a paired device that is not trusted wants to connect
//   pin        type the device's PIN (text)
//   passkey    type the number the device shows
//   show       type `code` on the device: closes by itself once it is paired
class BluetoothAgent : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_ADDED_IN_VERSION(1, 2)

    Q_PROPERTY(bool registered READ registered NOTIFY registeredChanged FINAL)
    Q_PROPERTY(QString kind READ kind NOTIFY requestChanged FINAL)      // "" when nothing is asked
    Q_PROPERTY(QString device READ device NOTIFY requestChanged FINAL)   // its name, or its address
    Q_PROPERTY(QString code READ code NOTIFY requestChanged FINAL)

public:
    explicit BluetoothAgent(QObject *parent = nullptr);
    ~BluetoothAgent() override;

    bool registered() const { return m_registered; }
    QString kind() const { return m_kind; }
    QString device() const { return m_device; }
    QString code() const { return m_code; }

    Q_INVOKABLE void accept(const QString &text = QString());
    Q_INVOKABLE void reject();

signals:
    void registeredChanged();
    void requestChanged();

private slots:
    void deviceChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    friend class BluetoothAgentAdaptor;

    void bluezCame();
    void bluezLeft();
    void ask(const QString &kind, const QDBusObjectPath &device, const QString &code, const QDBusMessage &message);
    void finish();
    void watchDevice(bool on);
    bool fromBluez(const QDBusMessage &message) const;

    QDBusConnection m_bus;
    QDBusServiceWatcher m_watcher;
    QTimer m_limit;
    QString m_owner;   // org.bluez's own bus name: nobody else is answered
    QDBusMessage m_message;
    bool m_registered = false;
    quint64 m_serial = 0;
    QString m_path;
    QString m_kind;
    QString m_device;
    QString m_code;
    QString m_nextCode;   // the code of a question whose device name is still being read
};

class BluetoothAgentAdaptor : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.bluez.Agent1")

public:
    explicit BluetoothAgentAdaptor(BluetoothAgent *agent) : QDBusAbstractAdaptor(agent), m_agent(agent) {}

public slots:
    void Release(const QDBusMessage &message);
    void Cancel(const QDBusMessage &message);
    QString RequestPinCode(const QDBusObjectPath &device, const QDBusMessage &message);
    uint RequestPasskey(const QDBusObjectPath &device, const QDBusMessage &message);
    void DisplayPinCode(const QDBusObjectPath &device, const QString &pincode, const QDBusMessage &message);
    void DisplayPasskey(const QDBusObjectPath &device, uint passkey, ushort entered, const QDBusMessage &message);
    void RequestConfirmation(const QDBusObjectPath &device, uint passkey, const QDBusMessage &message);
    void RequestAuthorization(const QDBusObjectPath &device, const QDBusMessage &message);
    void AuthorizeService(const QDBusObjectPath &device, const QString &uuid, const QDBusMessage &message);

private:
    BluetoothAgent *m_agent;
};
