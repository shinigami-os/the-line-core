#include "BluetoothAgent.h"

#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QProcess>
#include <QSignalSpy>
#include <QtTest>

using namespace Qt::StringLiterals;

// BlueZ as the agent sees it: it takes the registration, knows one device's name, and notes what is asked of it.
class FakeBluez : public QDBusVirtualObject {
public:
    QStringList calls;
    QString agentOwner;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &m, const QDBusConnection &bus) override
    {
        QString line = m.member();
        if (m.member() == u"RegisterAgent") {
            agentOwner = m.service();
            line += u' ' + m.arguments().at(1).toString();
        } else if (m.member() == u"Set") {
            line += u' ' + m.arguments().at(1).toString();
        }
        calls << line;
        if (m.member() == u"Get")
            return bus.send(m.createReply(QVariant::fromValue(QDBusVariant(u"Test keyboard"_s))));
        return bus.send(m.createReply());
    }
};

class TestBluetoothAgent : public QObject {
    Q_OBJECT

    QProcess m_daemon;
    QString m_address;
    FakeBluez m_bluez;
    BluetoothAgent *m_agent = nullptr;
    const QDBusObjectPath m_device{u"/org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF"_s};

    QDBusConnection bluez() { return QDBusConnection(u"bluez"_s); }

    QDBusPendingCall request(const QString &method, const QVariantList &args, const QString &from = u"bluez"_s)
    {
        QDBusMessage m = QDBusMessage::createMethodCall(m_bluez.agentOwner, u"/org/kira/TheLine/BluetoothAgent"_s, u"org.bluez.Agent1"_s, method);
        m.setArguments(args);
        return QDBusConnection(from).asyncCall(m);
    }
    QVariant device() const { return QVariant::fromValue(m_device); }

private slots:
    void initTestCase()
    {
        m_daemon.start(u"dbus-daemon"_s, {u"--session"_s, u"--nofork"_s, u"--print-address"_s});
        QVERIFY(m_daemon.waitForReadyRead());
        m_address = QString::fromUtf8(m_daemon.readLine()).trimmed();
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", m_address.toUtf8());
        QVERIFY(QDBusConnection::connectToBus(m_address, u"stranger"_s).isConnected());

        // the shell starts before bluetoothd does
        m_agent = new BluetoothAgent(this);
        QTest::qWait(100);
        QVERIFY(!m_agent->registered());

        QDBusConnection bus = QDBusConnection::connectToBus(m_address, u"bluez"_s);
        QVERIFY(bus.registerVirtualObject(u"/org/bluez"_s, &m_bluez, QDBusConnection::SubPath));
        QVERIFY(bus.registerService(u"org.bluez"_s));
        QTRY_VERIFY(m_agent->registered());
        QTRY_VERIFY(m_bluez.calls.contains(u"RequestDefaultAgent"_s));
        QCOMPARE(m_bluez.calls.first(), u"RegisterAgent KeyboardDisplay"_s);
    }

    void init() { m_bluez.calls.clear(); }
    void cleanup() { QVERIFY(m_agent->kind().isEmpty()); }

    void confirmsOnlyWhenAccepted()
    {
        const QDBusPendingCall yes = request(u"RequestConfirmation"_s, {device(), 1234u});
        QTRY_COMPARE(m_agent->kind(), u"confirm"_s);
        QCOMPARE(m_agent->code(), u"001234"_s);
        QCOMPARE(m_agent->device(), u"Test keyboard"_s);
        QTest::qWait(200);
        QVERIFY(!yes.isFinished());
        m_agent->accept();
        QTRY_VERIFY(yes.isFinished());
        QVERIFY(!yes.isError());

        const QDBusPendingCall no = request(u"RequestConfirmation"_s, {device(), 1234u});
        QTRY_COMPARE(m_agent->kind(), u"confirm"_s);
        m_agent->reject();
        QTRY_VERIFY(no.isFinished());
        QCOMPARE(no.error().name(), u"org.bluez.Error.Rejected"_s);
    }

    void sendsWhatIsTyped()
    {
        const QDBusPendingReply<QString> pin = request(u"RequestPinCode"_s, {device()});
        QTRY_COMPARE(m_agent->kind(), u"pin"_s);
        m_agent->accept(QString());
        m_agent->accept(u"12345678901234567"_s);
        QCOMPARE(m_agent->kind(), u"pin"_s);
        m_agent->accept(u"0000"_s);
        QTRY_VERIFY(pin.isFinished());
        QCOMPARE(pin.value(), u"0000"_s);

        const QDBusPendingReply<uint> passkey = request(u"RequestPasskey"_s, {device()});
        QTRY_COMPARE(m_agent->kind(), u"passkey"_s);
        m_agent->accept(u"12ab"_s);
        m_agent->accept(u"1000000"_s);
        QCOMPARE(m_agent->kind(), u"passkey"_s);
        m_agent->accept(u"001234"_s);
        QTRY_VERIFY(passkey.isFinished());
        QCOMPARE(passkey.value(), 1234u);
    }

    void showsACodeUntilPaired()
    {
        QSignalSpy changes(m_agent, &BluetoothAgent::requestChanged);
        for (ushort typed = 0; typed < 4; ++typed)
            request(u"DisplayPasskey"_s, {device(), 42u, QVariant::fromValue(typed)});
        QTRY_COMPARE(m_agent->kind(), u"show"_s);
        QTest::qWait(100);
        QCOMPARE(m_agent->code(), u"000042"_s);
        QCOMPARE(changes.count(), 1);

        QDBusMessage paired = QDBusMessage::createSignal(m_device.path(), u"org.freedesktop.DBus.Properties"_s, u"PropertiesChanged"_s);
        paired.setArguments({u"org.bluez.Device1"_s, QVariantMap{{u"Paired"_s, true}}, QStringList()});
        bluez().send(paired);
        QTRY_VERIFY(m_agent->kind().isEmpty());
        QVERIFY(!m_bluez.calls.contains(u"CancelPairing"_s));

        // a next step of the same pairing takes the code's place without ending it
        request(u"DisplayPinCode"_s, {device(), u"1111"_s});
        QTRY_COMPARE(m_agent->kind(), u"show"_s);
        const QDBusPendingCall next = request(u"RequestAuthorization"_s, {device()});
        QTRY_COMPARE(m_agent->kind(), u"authorize"_s);
        m_agent->accept();
        QTRY_VERIFY(next.isFinished());
        QVERIFY(!m_bluez.calls.contains(u"CancelPairing"_s));

        request(u"DisplayPinCode"_s, {device(), u"9876"_s});
        QTRY_COMPARE(m_agent->kind(), u"show"_s);
        m_agent->reject();
        QTRY_VERIFY(m_bluez.calls.contains(u"CancelPairing"_s));
    }

    void trustsAfterAService()
    {
        const QDBusPendingCall no = request(u"AuthorizeService"_s, {device(), u"0000110b"_s});
        QTRY_COMPARE(m_agent->kind(), u"service"_s);
        m_agent->reject();
        QTRY_VERIFY(no.isError());
        QVERIFY(!m_bluez.calls.contains(u"Set Trusted"_s));

        const QDBusPendingCall yes = request(u"AuthorizeService"_s, {device(), u"0000110b"_s});
        QTRY_COMPARE(m_agent->kind(), u"service"_s);
        m_agent->accept();
        QTRY_VERIFY(yes.isFinished());
        QVERIFY(!yes.isError());
        QTRY_VERIFY(m_bluez.calls.contains(u"Set Trusted"_s));
    }

    void cancelled()
    {
        const QDBusPendingCall call = request(u"RequestAuthorization"_s, {device()});
        QTRY_COMPARE(m_agent->kind(), u"authorize"_s);
        request(u"Cancel"_s, {});
        QTRY_VERIFY(m_agent->kind().isEmpty());
        m_agent->accept();
        QTest::qWait(100);
        QVERIFY(!call.isFinished() || call.isError());
    }

    void onlyBluezIsHeard()
    {
        for (const QString &method : {u"RequestConfirmation"_s, u"DisplayPasskey"_s}) {
            QVariantList args{device(), 1u};
            if (method == u"DisplayPasskey")
                args << QVariant::fromValue(ushort(0));
            const QDBusPendingCall call = request(method, args, u"stranger"_s);
            QTRY_VERIFY(call.isFinished());
            QVERIFY(call.isError());
            QVERIFY(m_agent->kind().isEmpty());
        }
        const QDBusPendingCall real = request(u"RequestConfirmation"_s, {device(), 5u});
        QTRY_COMPARE(m_agent->kind(), u"confirm"_s);
        const QDBusPendingCall cancel = request(u"Cancel"_s, {}, u"stranger"_s);
        QTRY_VERIFY(cancel.isError());
        QCOMPARE(m_agent->kind(), u"confirm"_s);
        m_agent->reject();
        QTRY_VERIFY(real.isError());
    }

    void bluezRestarts()
    {
        const QDBusPendingCall call = request(u"RequestConfirmation"_s, {device(), 5u});
        QTRY_COMPARE(m_agent->kind(), u"confirm"_s);
        bluez().unregisterService(u"org.bluez"_s);
        QTRY_VERIFY(!m_agent->registered());
        QVERIFY(m_agent->kind().isEmpty());
        QVERIFY(bluez().registerService(u"org.bluez"_s));
        QTRY_VERIFY(m_agent->registered());
        QCOMPARE(m_bluez.calls.count(u"RegisterAgent KeyboardDisplay"_s), 1);
    }

    void cleanupTestCase()
    {
        delete m_agent;
        QTRY_VERIFY(m_bluez.calls.contains(u"UnregisterAgent"_s));
        m_daemon.terminate();
        m_daemon.waitForFinished();
    }
};

QTEST_GUILESS_MAIN(TestBluetoothAgent)
#include "tst_bluetoothagent.moc"
