#include "AsusdClient.h"
#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusVariant>
#include <QDebug>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <algorithm>

namespace {

// Returns the names of the direct child nodes of an introspected object
QStringList childNodes(const QString &xml)
{
    QStringList nodes;
    QXmlStreamReader reader(xml);
    int depth = 0;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            depth++;
            if (depth == 2 && reader.name() == QLatin1String("node")) {
                const QString name = reader.attributes().value("name").toString();
                if (!name.isEmpty())
                    nodes << name;
            }
        } else if (reader.isEndElement()) {
            depth--;
        }
    }
    return nodes;
}

QString introspect(const QString &service, const QString &path)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(
        service, path, "org.freedesktop.DBus.Introspectable", "Introspect");
    QDBusReply<QString> reply = QDBusConnection::systemBus().call(msg, QDBus::Block, 2000);
    return reply.isValid() ? reply.value() : QString();
}

int speedFromString(const QString &speed)
{
    if (speed.compare("Low", Qt::CaseInsensitive) == 0) return 0;
    if (speed.compare("High", Qt::CaseInsensitive) == 0) return 2;
    return 1;
}

QString speedToString(int speed)
{
    switch (speed) {
        case 0: return QStringLiteral("Low");
        case 2: return QStringLiteral("High");
        default: return QStringLiteral("Med");
    }
}

QString dbusErrorText(const QString &text, const QDBusError &error)
{
    return error.message().isEmpty() ? text : QStringLiteral("%1: %2").arg(text, error.message());
}

}

AsusdClient::AsusdClient(QObject *parent)
    : QObject(parent)
{
    QDBusConnection bus = QDBusConnection::systemBus();

    m_serviceWatcher = new QDBusServiceWatcher(
        SERVICE, bus,
        QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration,
        this);
    connect(m_serviceWatcher, &QDBusServiceWatcher::serviceRegistered,
            this, &AsusdClient::onServiceRegistered);
    connect(m_serviceWatcher, &QDBusServiceWatcher::serviceUnregistered,
            this, &AsusdClient::onServiceUnregistered);

    if (bus.interface() && bus.interface()->isServiceRegistered(SERVICE)) {
        connectToService();
    } else {
        qWarning() << "AsusdClient: asusd is not running, waiting for it";
    }
}

AsusdClient::~AsusdClient() = default;

void AsusdClient::onServiceRegistered()
{
    qDebug() << "AsusdClient: asusd appeared on the bus";
    connectToService();
}

void AsusdClient::onServiceUnregistered()
{
    qWarning() << "AsusdClient: asusd disappeared from the bus";
    disconnectFromService();
}

void AsusdClient::connectToService()
{
    if (m_connected)
        return;

    QDBusConnection bus = QDBusConnection::systemBus();
    bus.connect(SERVICE, PATH_PLATFORM, INTERFACE_PROPERTIES, "PropertiesChanged",
                this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));

    findDevices();
    if (!m_auraPath.isEmpty()) {
        bus.connect(SERVICE, m_auraPath, INTERFACE_PROPERTIES, "PropertiesChanged",
                    this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
    }

    for (const char *attr : {"dgpu_disable", "gpu_mux_mode"}) {
        bus.connect(SERVICE, QString(ARMOURY_ROOT) + "/" + attr, INTERFACE_PROPERTIES, "PropertiesChanged",
                    this, SLOT(onArmouryPropertiesChanged(QString,QVariantMap,QStringList)));
    }

    m_connected = true;
    emit connectedChanged(true);

    refresh();
}

void AsusdClient::disconnectFromService()
{
    if (!m_connected)
        return;

    QDBusConnection bus = QDBusConnection::systemBus();
    bus.disconnect(SERVICE, PATH_PLATFORM, INTERFACE_PROPERTIES, "PropertiesChanged",
                   this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
    if (!m_auraPath.isEmpty()) {
        bus.disconnect(SERVICE, m_auraPath, INTERFACE_PROPERTIES, "PropertiesChanged",
                       this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList)));
    }

    for (const char *attr : {"dgpu_disable", "gpu_mux_mode"}) {
        bus.disconnect(SERVICE, QString(ARMOURY_ROOT) + "/" + attr, INTERFACE_PROPERTIES, "PropertiesChanged",
                       this, SLOT(onArmouryPropertiesChanged(QString,QVariantMap,QStringList)));
    }

    m_auraPath.clear();
    m_slashPath.clear();
    m_armouryAttributes.clear();
    m_hasDgpuDisable = false;
    m_hasGpuMux = false;
    m_connected = false;
    emit connectedChanged(false);
}

void AsusdClient::findDevices()
{
    m_auraPath.clear();
    m_slashPath.clear();
    m_slashModeIsByte = false;

    const QString auraRoot = QStringLiteral("/xyz/ljones/aura");
    const QStringList nodes = childNodes(introspect(SERVICE, auraRoot));

    for (const QString &node : nodes) {
        const QString path = auraRoot + "/" + node;
        const QString xml = introspect(SERVICE, path);

        // The Slash lightbar is either its own "slash" object or an extra
        // interface on the keyboard object (e.g. Zephyrus G14 GA403)
        if (m_slashPath.isEmpty() && xml.contains(QLatin1String("\"xyz.ljones.Slash\""))) {
            m_slashPath = path;
            m_slashModeIsByte = QRegularExpression(
                "<property\\s+name=\"Mode\"\\s+type=\"y\"").match(xml).hasMatch();
        }

        // AniMe matrix and external SCSI devices are not the keyboard
        if (node == QLatin1String("slash") || node == QLatin1String("anime") || node.endsWith(QLatin1String("_scsi")))
            continue;

        if (m_auraPath.isEmpty() && xml.contains(QLatin1String("\"xyz.ljones.Aura\"")))
            m_auraPath = path;
    }

    const QStringList armoury = childNodes(introspect(SERVICE, ARMOURY_ROOT));
    m_armouryAttributes = armoury;
    m_hasDgpuDisable = armoury.contains(QLatin1String("dgpu_disable"));
    m_hasGpuMux = armoury.contains(QLatin1String("gpu_mux_mode"));

    qDebug() << "AsusdClient: armoury GPU attributes: dgpu_disable" << m_hasDgpuDisable
             << "gpu_mux_mode" << m_hasGpuMux;
    qDebug() << "AsusdClient: keyboard aura device:" << (m_auraPath.isEmpty() ? "none" : m_auraPath)
             << "slash:" << (m_slashPath.isEmpty() ? "none" : m_slashPath);
}

void AsusdClient::refresh()
{
    if (!m_connected)
        return;

    fetchPlatformProfileChoices();
    fetchPlatformProfile();
    fetchChargeLimit();
    fetchLedState();
    fetchArmouryGpu();
}

// --- Generic property helpers --------------------------------------------

void AsusdClient::getProperty(const QString &path, const QString &interface, const QString &name,
                              std::function<void(const QVariant &)> onSuccess,
                              std::function<void()> onError)
{
    QDBusMessage msg = QDBusMessage::createMethodCall(SERVICE, path, INTERFACE_PROPERTIES, "Get");
    msg << interface << name;

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [name, onSuccess, onError](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        if (reply.type() == QDBusMessage::ErrorMessage || reply.arguments().isEmpty()) {
            qWarning() << "AsusdClient: failed to read" << name << ":" << reply.errorMessage();
            if (onError) onError();
            return;
        }
        onSuccess(reply.arguments().constFirst().value<QDBusVariant>().variant());
    });
}

void AsusdClient::setProperty(const QString &path, const QString &interface, const QString &name,
                              const QVariant &value, std::function<void()> onSuccess,
                              const QString &errorText, std::function<void()> onError)
{
    if (!m_connected) {
        emit errorOccurred(tr("asusd is not running"));
        if (onError) onError();
        return;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(SERVICE, path, INTERFACE_PROPERTIES, "Set");
    msg << interface << name << QVariant::fromValue(QDBusVariant(value));

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, name, onSuccess, onError, errorText](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        QDBusPendingReply<> reply = *w;
        if (reply.isError()) {
            qWarning() << "AsusdClient: failed to set" << name << ":" << reply.error().message();
            emit errorOccurred(dbusErrorText(errorText, reply.error()));
            if (onError) onError();
            return;
        }
        if (onSuccess) onSuccess();
    });
}

// --- Platform profile ------------------------------------------------------

int AsusdClient::profileFromDbus(quint32 dbusProfile)
{
    switch (dbusProfile) {
        case AsusdProfile::Balanced: return ProfileBalanced;
        case AsusdProfile::Performance: return ProfilePerformance;
        case AsusdProfile::Quiet: return ProfileQuiet;
        case AsusdProfile::LowPower: return ProfileQuiet;
        default:
            qWarning() << "AsusdClient: unexpected platform profile" << dbusProfile << "- treating as Balanced";
            return ProfileBalanced;
    }
}

quint32 AsusdClient::profileToDbus(int profile) const
{
    switch (profile) {
        case ProfileQuiet:
            // Some models only offer "low-power" instead of "quiet"
            if (!m_profileChoices.isEmpty() && !m_profileChoices.contains(AsusdProfile::Quiet)
                && m_profileChoices.contains(AsusdProfile::LowPower)) {
                return AsusdProfile::LowPower;
            }
            return AsusdProfile::Quiet;
        case ProfilePerformance:
            return AsusdProfile::Performance;
        default:
            return AsusdProfile::Balanced;
    }
}

void AsusdClient::fetchPlatformProfile()
{
    getProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "PlatformProfile", [this](const QVariant &value) {
        const int profile = profileFromDbus(value.toUInt());
        if (m_platformProfile != profile) {
            m_platformProfile = profile;
            emit platformProfileChanged(profile);
        }
    });
}

void AsusdClient::readPlatformProfile(std::function<void(bool, int)> done)
{
    getProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "PlatformProfile",
                [done](const QVariant &value) { done(true, profileFromDbus(value.toUInt())); },
                [done]() { done(false, ProfileBalanced); });
}

void AsusdClient::fetchPlatformProfileChoices()
{
    getProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "PlatformProfileChoices", [this](const QVariant &value) {
        m_profileChoices.clear();
        if (value.canConvert<QDBusArgument>()) {
            const QDBusArgument arg = value.value<QDBusArgument>();
            arg.beginArray();
            while (!arg.atEnd()) {
                quint32 choice = 0;
                arg >> choice;
                m_profileChoices << choice;
            }
            arg.endArray();
        } else {
            for (const QVariant &v : value.toList())
                m_profileChoices << v.toUInt();
        }
    });
}

void AsusdClient::setPlatformProfile(int profile, Done done)
{
    if (profile < ProfileQuiet || profile > ProfilePerformance) {
        qWarning() << "AsusdClient: invalid profile" << profile;
        if (done) done(false);
        return;
    }

    setProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "PlatformProfile",
                QVariant::fromValue(profileToDbus(profile)),
                [this, profile, done]() {
                    if (m_platformProfile != profile) {
                        m_platformProfile = profile;
                        emit platformProfileChanged(profile);
                    }
                    if (done) done(true);
                },
                tr("Failed to set performance profile"),
                [this, done]() {
                    // Re-sync the UI with the real hardware state
                    fetchPlatformProfile();
                    if (done) done(false);
                });
}

// --- Battery ---------------------------------------------------------------

void AsusdClient::fetchChargeLimit()
{
    getProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "ChargeControlEndThreshold", [this](const QVariant &value) {
        const quint8 limit = static_cast<quint8>(value.toUInt());
        if (m_chargeLimit != limit) {
            m_chargeLimit = limit;
            emit chargeLimitChanged(limit);
        }
    });
}

void AsusdClient::setChargeLimit(quint8 limit)
{
    setProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "ChargeControlEndThreshold",
                QVariant::fromValue(static_cast<uchar>(limit)),
                [this, limit]() {
                    if (m_chargeLimit != limit) {
                        m_chargeLimit = limit;
                        emit chargeLimitChanged(limit);
                    }
                },
                tr("Failed to set charge limit"),
                [this]() { fetchChargeLimit(); });
}

// --- Keyboard LED ----------------------------------------------------------

void AsusdClient::fetchLedState()
{
    if (m_auraPath.isEmpty())
        return;

    getProperty(m_auraPath, INTERFACE_AURA, "Brightness", [this](const QVariant &value) {
        const quint32 brightness = value.toUInt();
        if (m_ledBrightness != brightness) {
            m_ledBrightness = brightness;
            emit ledBrightnessChanged(brightness);
        }
    });

    getProperty(m_auraPath, INTERFACE_AURA, "SupportedBasicModes", [this](const QVariant &value) {
        applySupportedAuraModes(value);
    });

    getProperty(m_auraPath, INTERFACE_AURA, "LedModeData", [this](const QVariant &value) {
        if (applyAuraEffect(value))
            emit auraModeDataChanged();
    });
}

void AsusdClient::applySupportedAuraModes(const QVariant &value)
{
    QList<quint32> modes;
    if (value.canConvert<QDBusArgument>()) {
        const QDBusArgument arg = value.value<QDBusArgument>();
        arg.beginArray();
        while (!arg.atEnd()) {
            quint32 mode = 0;
            arg >> mode;
            modes << mode;
        }
        arg.endArray();
    } else {
        for (const QVariant &v : value.toList())
            modes << v.toUInt();
    }
    std::sort(modes.begin(), modes.end());

    if (m_supportedAuraModes != modes) {
        m_supportedAuraModes = modes;
        emit supportedAuraModesChanged();
    }
}

bool AsusdClient::applyAuraEffect(const QVariant &value)
{
    if (!value.canConvert<QDBusArgument>())
        return false;

    const QDBusArgument arg = value.value<QDBusArgument>();
    if (arg.currentSignature() != QLatin1String("(uu(yyy)(yyy)ss)")) {
        qWarning() << "AsusdClient: unexpected LedModeData signature" << arg.currentSignature();
        return false;
    }

    quint32 mode = 0, zone = 0;
    uchar r1 = 0, g1 = 0, b1 = 0, r2 = 0, g2 = 0, b2 = 0;
    QString speed, direction;

    arg.beginStructure();
    arg >> mode >> zone;
    arg.beginStructure();
    arg >> r1 >> g1 >> b1;
    arg.endStructure();
    arg.beginStructure();
    arg >> r2 >> g2 >> b2;
    arg.endStructure();
    arg >> speed >> direction;
    arg.endStructure();

    m_auraMode = mode;
    m_auraColor1 = QColor(r1, g1, b1);
    m_auraColor2 = QColor(r2, g2, b2);
    m_auraSpeed = speedFromString(speed);
    return true;
}

void AsusdClient::setLedBrightness(quint32 level)
{
    if (m_auraPath.isEmpty()) {
        emit errorOccurred(tr("No keyboard backlight found"));
        return;
    }

    setProperty(m_auraPath, INTERFACE_AURA, "Brightness", QVariant::fromValue(level),
                [this, level]() {
                    if (m_ledBrightness != level) {
                        m_ledBrightness = level;
                        emit ledBrightnessChanged(level);
                    }
                },
                tr("Failed to set keyboard brightness"),
                [this]() { fetchLedState(); });
}

void AsusdClient::setLedMode(quint32 mode, const QColor &color1, const QColor &color2, int speed)
{
    if (m_auraPath.isEmpty()) {
        emit errorOccurred(tr("No keyboard backlight found"));
        return;
    }

    const QColor c2 = color2.isValid() ? color2 : QColor(0, 0, 0);

    // LedModeData has the signature (uu(yyy)(yyy)ss):
    // mode, zone, colour1, colour2, speed, direction
    QDBusArgument effect;
    effect.beginStructure();
    effect << mode << quint32(0);
    effect.beginStructure();
    effect << uchar(color1.red()) << uchar(color1.green()) << uchar(color1.blue());
    effect.endStructure();
    effect.beginStructure();
    effect << uchar(c2.red()) << uchar(c2.green()) << uchar(c2.blue());
    effect.endStructure();
    effect << speedToString(speed) << QStringLiteral("Right");
    effect.endStructure();

    setProperty(m_auraPath, INTERFACE_AURA, "LedModeData", QVariant::fromValue(effect),
                [this, mode, color1, c2, speed]() {
                    m_auraMode = mode;
                    m_auraColor1 = color1;
                    m_auraColor2 = c2;
                    m_auraSpeed = speed;
                    emit auraModeDataChanged();
                },
                tr("Failed to set keyboard effect"),
                [this]() { fetchLedState(); });
}

// --- Change notifications --------------------------------------------------

void AsusdClient::onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    if (interface == QLatin1String(INTERFACE_PLATFORM)) {
        if (changed.contains("PlatformProfile")) {
            const int profile = profileFromDbus(changed.value("PlatformProfile").toUInt());
            if (m_platformProfile != profile) {
                m_platformProfile = profile;
                emit platformProfileChanged(profile);
            }
        } else if (invalidated.contains("PlatformProfile")) {
            fetchPlatformProfile();
        }

        if (changed.contains("EnablePptGroup") || invalidated.contains("EnablePptGroup"))
            emit powerTuningChanged();

        if (changed.contains("ChargeControlEndThreshold")) {
            const quint8 limit = static_cast<quint8>(changed.value("ChargeControlEndThreshold").toUInt());
            if (m_chargeLimit != limit) {
                m_chargeLimit = limit;
                emit chargeLimitChanged(limit);
            }
        } else if (invalidated.contains("ChargeControlEndThreshold")) {
            fetchChargeLimit();
        }
    } else if (interface == QLatin1String(INTERFACE_AURA)) {
        if (changed.contains("Brightness")) {
            const quint32 brightness = changed.value("Brightness").toUInt();
            if (m_ledBrightness != brightness) {
                m_ledBrightness = brightness;
                emit ledBrightnessChanged(brightness);
            }
        }
        if (changed.contains("LedModeData")) {
            if (applyAuraEffect(changed.value("LedModeData")))
                emit auraModeDataChanged();
        }
        if (invalidated.contains("Brightness") || invalidated.contains("LedModeData"))
            fetchLedState();
    }
}

// --- GPU via asus-armoury ----------------------------------------------------

void AsusdClient::fetchArmouryGpu()
{
    auto fetch = [this](const char *attr, const char *property, int *target) {
        getProperty(QString(ARMOURY_ROOT) + "/" + attr, INTERFACE_ARMOURY, property,
                    [this, target](const QVariant &value) {
            const int v = value.toInt();
            if (*target != v) {
                *target = v;
                emit armouryGpuChanged();
            }
        });
    };

    if (m_hasDgpuDisable) {
        fetch("dgpu_disable", "CurrentValue", &m_dgpuDisable);
        fetch("dgpu_disable", "QueuedGpuValue", &m_dgpuDisableQueued);
    }
    if (m_hasGpuMux) {
        fetch("gpu_mux_mode", "CurrentValue", &m_gpuMux);
        fetch("gpu_mux_mode", "QueuedGpuValue", &m_gpuMuxQueued);
    }
}

void AsusdClient::setGpuAttributes(int dgpuDisable, int gpuMux)
{
    if (!m_hasDgpuDisable) {
        emit errorOccurred(tr("GPU switching is not supported by asusd on this device"));
        return;
    }

    if (dgpuDisable >= 0) {
        setProperty(QString(ARMOURY_ROOT) + "/dgpu_disable", INTERFACE_ARMOURY, "CurrentValue",
                    QVariant::fromValue(static_cast<int>(dgpuDisable)),
                    [this]() { fetchArmouryGpu(); },
                    tr("Failed to change GPU mode"),
                    [this]() { fetchArmouryGpu(); });
    }
    if (gpuMux >= 0 && m_hasGpuMux) {
        setProperty(QString(ARMOURY_ROOT) + "/gpu_mux_mode", INTERFACE_ARMOURY, "CurrentValue",
                    QVariant::fromValue(static_cast<int>(gpuMux)),
                    [this]() { fetchArmouryGpu(); },
                    tr("Failed to change GPU MUX mode"),
                    [this]() { fetchArmouryGpu(); });
    }
}

void AsusdClient::onArmouryPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated)
{
    Q_UNUSED(interface)
    Q_UNUSED(changed)
    Q_UNUSED(invalidated)
    // The signal doesn't say which attribute changed; re-read both
    fetchArmouryGpu();
}

// --- Power limits (asus-armoury) ---------------------------------------------

void AsusdClient::readPowerTuning(std::function<void(bool, bool)> done)
{
    getProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "EnablePptGroup",
                [done](const QVariant &value) { done(true, value.toBool()); },
                [done]() { done(false, false); });
}

void AsusdClient::setPowerTuning(bool enabled, Done done)
{
    setProperty(PATH_PLATFORM, INTERFACE_PLATFORM, "EnablePptGroup", QVariant::fromValue(enabled),
                [done]() { done(true); }, tr("Failed to switch custom power limits"),
                [done]() { done(false); });
}

void AsusdClient::readPowerLimit(const QString &attribute, std::function<void(bool, PowerLimit)> done)
{
    // One GetAll instead of three Gets: value and range belong together
    QDBusMessage msg = QDBusMessage::createMethodCall(
        SERVICE, QString(ARMOURY_ROOT) + "/" + attribute, INTERFACE_PROPERTIES, "GetAll");
    msg << QString(INTERFACE_ARMOURY);

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [attribute, done](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusPendingReply<QVariantMap> reply = *w;
        if (reply.isError()) {
            qWarning() << "AsusdClient: failed to read" << attribute << ":" << reply.error().message();
            done(false, {});
            return;
        }
        const QVariantMap p = reply.value();
        PowerLimit limit;
        limit.value = p.value("CurrentValue", -1).toInt();
        limit.min = p.value("MinValue", -1).toInt();
        limit.max = p.value("MaxValue", -1).toInt();
        done(true, limit);
    });
}

void AsusdClient::setPowerLimit(const QString &attribute, int value, Done done)
{
    setProperty(QString(ARMOURY_ROOT) + "/" + attribute, INTERFACE_ARMOURY, "CurrentValue",
                QVariant::fromValue(value), [done]() { done(true); },
                tr("Failed to set power limit"), [done]() { done(false); });
}

// --- Fan curves ------------------------------------------------------------

void AsusdClient::callFanCurves(const QString &method, const QVariantList &args,
                                std::function<void(bool, const QDBusMessage &)> done,
                                const QString &errorText)
{
    if (!m_connected) {
        emit errorOccurred(tr("asusd is not running"));
        done(false, {});
        return;
    }

    QDBusMessage msg = QDBusMessage::createMethodCall(SERVICE, PATH_PLATFORM, INTERFACE_FAN_CURVES, method);
    msg.setArguments(args);

    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::systemBus().asyncCall(msg), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, method, done, errorText](QDBusPendingCallWatcher *w) {
        w->deleteLater();
        const QDBusMessage reply = w->reply();
        const bool ok = reply.type() != QDBusMessage::ErrorMessage;
        if (!ok) {
            qWarning() << "AsusdClient:" << method << "failed:" << reply.errorMessage();
            if (!errorText.isEmpty())
                emit errorOccurred(QStringLiteral("%1: %2").arg(errorText, reply.errorMessage()));
        }
        done(ok, reply);
    });
}

namespace {

// asusd sends the 8 curve values either as a fixed struct (yyyyyyyy) or,
// in other zvariant versions, as a byte array (ay). Accept both.
QByteArray readCurveBytes(const QDBusArgument &arg)
{
    QByteArray values;
    if (arg.currentType() == QDBusArgument::StructureType) {
        arg.beginStructure();
        while (!arg.atEnd()) {
            uchar v = 0;
            arg >> v;
            values.append(static_cast<char>(v));
        }
        arg.endStructure();
    } else {
        arg >> values;
    }
    return values;
}

void writeCurveBytes(QDBusArgument &arg, const QByteArray &values, bool asStruct)
{
    if (asStruct) {
        arg.beginStructure();
        for (char v : values)
            arg << static_cast<uchar>(v);
        arg.endStructure();
    } else {
        arg << values;
    }
}

}

void AsusdClient::readFanCurves(int profile, std::function<void(bool, FanCurveSet)> done)
{
    callFanCurves("FanCurveData", {QVariant::fromValue(profileToDbus(profile))},
                  [this, done](bool ok, const QDBusMessage &reply) {
        if (!ok || reply.arguments().isEmpty() || !reply.arguments().constFirst().canConvert<QDBusArgument>()) {
            done(false, {});
            return;
        }

        // a(s(yyyyyyyy)(yyyyyyyy)b): fan, pwm[8], temp[8], enabled
        const QDBusArgument arg = reply.arguments().constFirst().value<QDBusArgument>();
        m_fanCurveStructs = arg.currentSignature().contains(QLatin1String("(yyyyyyyy)"));
        FanCurveSet set;

        arg.beginArray();
        while (!arg.atEnd()) {
            QString fanName;
            bool enabled = false;

            arg.beginStructure();
            arg >> fanName;
            const QByteArray pwm = readCurveBytes(arg);
            const QByteArray temp = readCurveBytes(arg);
            arg >> enabled;
            arg.endStructure();

            FanCurve curve;
            const int count = qMin(pwm.size(), temp.size());
            for (int i = 0; i < count; ++i)
                curve << FanPoint{static_cast<uchar>(temp.at(i)), static_cast<uchar>(pwm.at(i))};

            if (fanName.compare("CPU", Qt::CaseInsensitive) == 0) {
                m_fanNames[FanCpu] = fanName;
                set.cpu = curve;
                set.enabled = set.enabled || enabled;
            } else if (fanName.compare("GPU", Qt::CaseInsensitive) == 0) {
                m_fanNames[FanGpu] = fanName;
                set.gpu = curve;
                set.enabled = set.enabled || enabled;
            }
            // A third (MID) fan keeps the curve it has
        }
        arg.endArray();

        done(!set.cpu.isEmpty() || !set.gpu.isEmpty(), set);
    }, QString());
}

void AsusdClient::writeFanCurve(int profile, int fan, const FanCurve &curve, bool enabled, Done done)
{
    if (curve.isEmpty()) {   // the laptop doesn't have this fan
        done(true);
        return;
    }
    if (curve.size() != 8) {
        emit errorOccurred(tr("A fan curve needs exactly 8 points"));
        done(false);
        return;
    }

    QByteArray pwm, temps;
    for (const FanPoint &point : curve) {
        temps.append(static_cast<char>(point.temp));
        pwm.append(static_cast<char>(point.pwm));
    }

    // CurveData (s(yyyyyyyy)(yyyyyyyy)b): fan, pwm, temp, enabled
    QDBusArgument arg;
    arg.beginStructure();
    arg << m_fanNames[fan];
    writeCurveBytes(arg, pwm, m_fanCurveStructs);
    writeCurveBytes(arg, temps, m_fanCurveStructs);
    arg << enabled;
    arg.endStructure();

    callFanCurves("SetFanCurve", {QVariant::fromValue(profileToDbus(profile)), QVariant::fromValue(arg)},
                  [done](bool ok, const QDBusMessage &) { done(ok); }, tr("Failed to set fan curve"));
}

void AsusdClient::writeFanCurves(int profile, const FanCurveSet &set, Done done)
{
    writeFanCurve(profile, FanCpu, set.cpu, set.enabled, [this, profile, set, done](bool ok) {
        if (!ok) { done(false); return; }
        writeFanCurve(profile, FanGpu, set.gpu, set.enabled, [this, profile, set, done](bool ok) {
            if (!ok) { done(false); return; }
            // Covers a third fan as well: all fans of a profile switch together
            setFanCurvesEnabled(profile, set.enabled, done);
        });
    });
}

void AsusdClient::setFanCurvesEnabled(int profile, bool enabled, Done done)
{
    callFanCurves("SetFanCurvesEnabled",
                  {QVariant::fromValue(profileToDbus(profile)), QVariant::fromValue(enabled)},
                  [done](bool ok, const QDBusMessage &) { done(ok); },
                  tr("Failed to enable fan curves"));
}

void AsusdClient::resetFanCurves(int profile, Done done)
{
    // Restore the factory curves and hand fan control back to the firmware
    callFanCurves("SetCurvesToDefaults", {QVariant::fromValue(profileToDbus(profile))},
                  [this, profile, done](bool ok, const QDBusMessage &) {
                      if (ok) setFanCurvesEnabled(profile, false, done);
                      else done(false);
                  },
                  tr("Failed to reset fan curves"));
}
