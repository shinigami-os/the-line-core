#include "BluetoothAgent.h"

#include <QDBusConnectionInterface>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>

using namespace Qt::StringLiterals;

namespace {
const QString bluez = u"org.bluez"_s;
const QString manager = u"org.bluez.AgentManager1"_s;
const QString device1 = u"org.bluez.Device1"_s;
const QString properties = u"org.freedesktop.DBus.Properties"_s;
const QString agentPath = u"/org/kira/TheLine/BluetoothAgent"_s;

QDBusMessage call(const QString &path, const QString &interface, const QString &method, const QVariantList &args = {})
{
    QDBusMessage m = QDBusMessage::createMethodCall(bluez, path, interface, method);
    m.setArguments(args);
    return m;
}

QString sixDigits(uint passkey)
{
    return u"%1"_s.arg(passkey, 6, 10, u'0');
}
}

BluetoothAgent::BluetoothAgent(QObject *parent)
    : QObject(parent)
    , m_bus(QDBusConnection::systemBus())
    , m_watcher(bluez, m_bus, QDBusServiceWatcher::WatchForOwnerChange)
{
    // BlueZ gives up after a minute, and says so unless it was only showing a code
    m_limit.setSingleShot(true);
    m_limit.setInterval(90000);
    connect(&m_limit, &QTimer::timeout, this, &BluetoothAgent::reject);

    new BluetoothAgentAdaptor(this);
    if (!m_bus.isConnected() || !m_bus.registerObject(agentPath, this, QDBusConnection::ExportAdaptors))
        return;
    connect(&m_watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this](const QString &, const QString &, const QString &now) {
        bluezLeft();
        if (!now.isEmpty()) {
            m_owner = now;
            bluezCame();
        }
    });
    QDBusMessage who = QDBusMessage::createMethodCall(u"org.freedesktop.DBus"_s, u"/org/freedesktop/DBus"_s, u"org.freedesktop.DBus"_s, u"GetNameOwner"_s);
    who.setArguments({bluez});
    auto *w = new QDBusPendingCallWatcher(m_bus.asyncCall(who), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w] {
        w->deleteLater();
        const QDBusPendingReply<QString> reply = *w;
        if (reply.isError() || !m_owner.isEmpty())
            return;
        m_owner = reply.value();
        bluezCame();
    });
}

BluetoothAgent::~BluetoothAgent()
{
    if (m_registered)
        m_bus.send(call(u"/org/bluez"_s, manager, u"UnregisterAgent"_s, {QVariant::fromValue(QDBusObjectPath(agentPath))}));
    m_bus.unregisterObject(agentPath);
}

void BluetoothAgent::bluezCame()
{
    const QVariant path = QVariant::fromValue(QDBusObjectPath(agentPath));
    auto *w = new QDBusPendingCallWatcher(m_bus.asyncCall(call(u"/org/bluez"_s, manager, u"RegisterAgent"_s, {path, u"KeyboardDisplay"_s})), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, path] {
        w->deleteLater();
        if (w->isError()) {
            qWarning("Bluetooth agent: %s", qPrintable(w->error().message()));
            return;
        }
        // the one that is asked for pairings started by other programs (the settings app)
        m_bus.send(call(u"/org/bluez"_s, manager, u"RequestDefaultAgent"_s, {path}));
        m_registered = true;
        emit registeredChanged();
    });
}

void BluetoothAgent::bluezLeft()
{
    m_owner.clear();
    finish();
    if (m_registered) {
        m_registered = false;
        emit registeredChanged();
    }
}

bool BluetoothAgent::fromBluez(const QDBusMessage &message) const
{
    if (!m_owner.isEmpty() && message.service() == m_owner)
        return true;
    message.setDelayedReply(true);
    m_bus.send(message.createErrorReply(u"org.bluez.Error.Rejected"_s, u"not BlueZ"_s));
    return false;
}

void BluetoothAgent::ask(const QString &kind, const QDBusObjectPath &device, const QString &code, const QDBusMessage &message)
{
    if (!fromBluez(message))
        return;
    const bool shows = kind == u"show";
    if (!shows)
        message.setDelayedReply(true);
    // the same code again, for each key typed on the device
    if (shows && m_message.type() != QDBusMessage::MethodCallMessage && m_path == device.path() && m_nextCode == code)
        return;
    // a code only shown is not refused by the next question: that one can be a later step of the same pairing
    if (m_message.type() == QDBusMessage::MethodCallMessage)
        reject();
    else
        finish();

    const quint64 serial = ++m_serial;
    m_nextCode = code;
    m_message = shows ? QDBusMessage() : message;
    m_path = device.path();
    watchDevice(true);
    m_limit.start();

    auto *w = new QDBusPendingCallWatcher(m_bus.asyncCall(call(m_path, properties, u"Get"_s, {device1, u"Alias"_s})), this);
    connect(w, &QDBusPendingCallWatcher::finished, this, [this, w, serial, kind, code] {
        w->deleteLater();
        if (serial != m_serial || m_path.isEmpty())
            return;
        const QDBusPendingReply<QDBusVariant> reply = *w;
        m_device = reply.isError() ? QString() : reply.value().variant().toString();
        if (m_device.isEmpty())
            m_device = m_path.section(u"dev_"_s, -1).replace(u'_', u':');
        m_kind = kind;
        m_code = code;
        emit requestChanged();
    });
}

void BluetoothAgent::accept(const QString &text)
{
    if (m_kind.isEmpty() || m_message.type() != QDBusMessage::MethodCallMessage)
        return;
    QDBusMessage reply;
    if (m_kind == u"pin") {
        const QByteArray pin = text.toUtf8();
        if (pin.isEmpty() || pin.size() > 16)
            return;
        reply = m_message.createReply(text);
    } else if (m_kind == u"passkey") {
        bool ok = false;
        const uint passkey = text.trimmed().toUInt(&ok);
        if (!ok || passkey > 999999)
            return;
        reply = m_message.createReply(QVariant::fromValue(passkey));
    } else {
        reply = m_message.createReply();
    }
    // asked once, not for each of the device's profiles and at each connection
    if (m_kind == u"service")
        m_bus.send(call(m_path, properties, u"Set"_s, {device1, u"Trusted"_s, QVariant::fromValue(QDBusVariant(true))}));
    m_bus.send(reply);
    m_message = QDBusMessage();
    finish();
}

void BluetoothAgent::reject()
{
    if (m_message.type() == QDBusMessage::MethodCallMessage)
        m_bus.send(m_message.createErrorReply(u"org.bluez.Error.Rejected"_s, u"refused"_s));
    else if (m_kind == u"show")
        m_bus.send(call(m_path, device1, u"CancelPairing"_s));
    finish();
}

void BluetoothAgent::finish()
{
    m_limit.stop();
    if (m_path.isEmpty())
        return;
    watchDevice(false);
    ++m_serial;
    m_message = QDBusMessage();
    m_path.clear();
    m_kind.clear();
    m_device.clear();
    m_code.clear();
    m_nextCode.clear();
    emit requestChanged();
}

void BluetoothAgent::watchDevice(bool on)
{
    const char *slot = SLOT(deviceChanged(QString,QVariantMap,QStringList));
    if (on)
        m_bus.connect(bluez, m_path, properties, u"PropertiesChanged"_s, this, slot);
    else
        m_bus.disconnect(bluez, m_path, properties, u"PropertiesChanged"_s, this, slot);
}

// a shown code has no answer to wait for: the device is paired, or its link is gone
void BluetoothAgent::deviceChanged(const QString &interface, const QVariantMap &changed, const QStringList &)
{
    if (interface != device1 || m_message.type() == QDBusMessage::MethodCallMessage)
        return;
    const QVariant connected = changed.value(u"Connected"_s);
    if (changed.value(u"Paired"_s).toBool() || (connected.isValid() && !connected.toBool()))
        finish();
}

void BluetoothAgentAdaptor::Release(const QDBusMessage &message)
{
    if (!m_agent->fromBluez(message))
        return;
    m_agent->finish();
    if (m_agent->m_registered) {
        m_agent->m_registered = false;
        emit m_agent->registeredChanged();
    }
}

void BluetoothAgentAdaptor::Cancel(const QDBusMessage &message)
{
    if (m_agent->fromBluez(message))
        m_agent->finish();
}

QString BluetoothAgentAdaptor::RequestPinCode(const QDBusObjectPath &device, const QDBusMessage &message)
{
    m_agent->ask(u"pin"_s, device, QString(), message);
    return {};
}

uint BluetoothAgentAdaptor::RequestPasskey(const QDBusObjectPath &device, const QDBusMessage &message)
{
    m_agent->ask(u"passkey"_s, device, QString(), message);
    return 0;
}

void BluetoothAgentAdaptor::DisplayPinCode(const QDBusObjectPath &device, const QString &pincode, const QDBusMessage &message)
{
    m_agent->ask(u"show"_s, device, pincode, message);
}

void BluetoothAgentAdaptor::DisplayPasskey(const QDBusObjectPath &device, uint passkey, ushort, const QDBusMessage &message)
{
    m_agent->ask(u"show"_s, device, sixDigits(passkey), message);
}

void BluetoothAgentAdaptor::RequestConfirmation(const QDBusObjectPath &device, uint passkey, const QDBusMessage &message)
{
    m_agent->ask(u"confirm"_s, device, sixDigits(passkey), message);
}

void BluetoothAgentAdaptor::RequestAuthorization(const QDBusObjectPath &device, const QDBusMessage &message)
{
    m_agent->ask(u"authorize"_s, device, QString(), message);
}

void BluetoothAgentAdaptor::AuthorizeService(const QDBusObjectPath &device, const QString &, const QDBusMessage &message)
{
    m_agent->ask(u"service"_s, device, QString(), message);
}
