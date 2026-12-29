#ifndef ASUSDCLIENT_H
#define ASUSDCLIENT_H

#include <QObject>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusServiceWatcher>
#include <QColor>
#include <QVariantList>
#include <functional>
#include "DBusTypes.h"

struct FanPoint {
    int temp = 0;   // °C
    int pwm = 0;    // 0..255
    bool operator==(const FanPoint &o) const { return temp == o.temp && pwm == o.pwm; }
};
using FanCurve = QList<FanPoint>;

// The curves of one profile. enabled = false: the firmware controls the fans.
struct FanCurveSet {
    FanCurve cpu, gpu;
    bool enabled = false;
    bool operator==(const FanCurveSet &o) const { return enabled == o.enabled && cpu == o.cpu && gpu == o.gpu; }
    bool operator!=(const FanCurveSet &o) const { return !(*this == o); }
};

struct PowerLimit {
    int value = -1, min = -1, max = -1;
    bool adjustable() const { return min >= 0 && max > min; }
};

// Talks to asusd (asusctl daemon) over the system bus.
//
// All profile numbers in this class' public API use the APP numbering
// (Quiet = 0, Balanced = 1, Performance = 2). Conversion to the daemon's
// numbering (Balanced = 0, Performance = 1, Quiet = 2) happens internally.
class AsusdClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool connected READ isConnected NOTIFY connectedChanged)
    Q_PROPERTY(int platformProfile READ platformProfile NOTIFY platformProfileChanged)
    Q_PROPERTY(quint8 chargeLimit READ chargeLimit NOTIFY chargeLimitChanged)
    Q_PROPERTY(quint32 ledBrightness READ ledBrightness NOTIFY ledBrightnessChanged)

public:
    // App-side profile numbering
    enum Profile {
        ProfileQuiet = 0,
        ProfileBalanced = 1,
        ProfilePerformance = 2
    };

    using Done = std::function<void(bool ok)>;

    // App-side fan numbering
    enum Fan {
        FanCpu = 0,
        FanGpu = 1
    };

    explicit AsusdClient(QObject *parent = nullptr);
    ~AsusdClient() override;

    bool isConnected() const { return m_connected; }

    // Platform profile (app numbering)
    int platformProfile() const { return m_platformProfile; }
    void setPlatformProfile(int profile, Done done = nullptr);
    void readPlatformProfile(std::function<void(bool ok, int profile)> done);

    // Battery
    quint8 chargeLimit() const { return m_chargeLimit; }
    void setChargeLimit(quint8 limit);

    // Keyboard LED (Aura)
    bool hasAura() const { return !m_auraPath.isEmpty(); }
    quint32 ledBrightness() const { return m_ledBrightness; }
    void setLedBrightness(quint32 level);
    QList<quint32> supportedAuraModes() const { return m_supportedAuraModes; }
    quint32 auraMode() const { return m_auraMode; }
    QColor auraColor1() const { return m_auraColor1; }
    QColor auraColor2() const { return m_auraColor2; }
    int auraSpeed() const { return m_auraSpeed; }   // 0 = low, 1 = medium, 2 = high
    void setLedMode(quint32 mode, const QColor &color1, const QColor &color2, int speed);

    // Slash lightbar
    bool hasSlash() const { return !m_slashPath.isEmpty(); }
    QString slashPath() const { return m_slashPath; }
    // asusd >= 6.4 exposes the Slash mode as a readable/writable byte
    bool slashModeIsByte() const { return m_slashModeIsByte; }

    // Fan curves (asusd stores them per profile and applies them itself
    // whenever the platform profile changes)
    void readFanCurves(int profile, std::function<void(bool ok, FanCurveSet)> done);
    void writeFanCurves(int profile, const FanCurveSet &set, Done done);
    void resetFanCurves(int profile, Done done);

    // Power limits via asus-armoury (ppt_*, nv_*). asusd keeps them per
    // profile and power source; writes only work while tuning is enabled,
    // which in turn needs an enabled fan curve.
    QStringList armouryAttributes() const { return m_armouryAttributes; }
    void readPowerTuning(std::function<void(bool ok, bool enabled)> done);
    void setPowerTuning(bool enabled, Done done);
    void readPowerLimit(const QString &attribute, std::function<void(bool ok, PowerLimit)> done);
    void setPowerLimit(const QString &attribute, int value, Done done);

    // GPU mode via the kernel asus-armoury driver (dgpu_disable, gpu_mux_mode).
    // asusd queues GPU writes and applies them at shutdown, so a change
    // becomes active after the next reboot. -1 = not available / not queued.
    bool hasArmouryGpu() const { return m_hasDgpuDisable; }
    bool hasGpuMux() const { return m_hasGpuMux; }
    int dgpuDisable() const { return m_dgpuDisable; }
    int dgpuDisableQueued() const { return m_dgpuDisableQueued; }
    int gpuMux() const { return m_gpuMux; }
    int gpuMuxQueued() const { return m_gpuMuxQueued; }
    // Queue new values (-1 leaves an attribute untouched). Setting the
    // current value clears a queued change.
    void setGpuAttributes(int dgpuDisable, int gpuMux);
    void fetchArmouryGpu();

    void refresh();

    static int profileFromDbus(quint32 dbusProfile);
    quint32 profileToDbus(int profile) const;

    // Generic async property helpers (also used by SlashController)
    void getProperty(const QString &path, const QString &interface, const QString &name,
                     std::function<void(const QVariant &)> onSuccess,
                     std::function<void()> onError = nullptr);
    void setProperty(const QString &path, const QString &interface, const QString &name,
                     const QVariant &value, std::function<void()> onSuccess,
                     const QString &errorText, std::function<void()> onError = nullptr);

    static constexpr const char* SERVICE = "xyz.ljones.Asusd";

signals:
    void connectedChanged(bool connected);
    void platformProfileChanged(int profile);
    void chargeLimitChanged(quint8 limit);
    void ledBrightnessChanged(quint32 brightness);
    void auraModeDataChanged();
    void supportedAuraModesChanged();
    void powerTuningChanged();
    void armouryGpuChanged();
    void errorOccurred(const QString &error);

private slots:
    void onServiceRegistered();
    void onServiceUnregistered();
    void onPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);
    void onArmouryPropertiesChanged(const QString &interface, const QVariantMap &changed, const QStringList &invalidated);

private:
    void connectToService();
    void disconnectFromService();
    void findDevices();
    void fetchPlatformProfile();
    void fetchPlatformProfileChoices();
    void fetchChargeLimit();
    void fetchLedState();
    bool applyAuraEffect(const QVariant &value);
    void applySupportedAuraModes(const QVariant &value);
    void callFanCurves(const QString &method, const QVariantList &args,
                       std::function<void(bool, const QDBusMessage &)> done,
                       const QString &errorText);
    void writeFanCurve(int profile, int fan, const FanCurve &curve, bool enabled, Done done);
    void setFanCurvesEnabled(int profile, bool enabled, Done done);

    // Fan names exactly as asusd reports them
    QString m_fanNames[2] = {QStringLiteral("CPU"), QStringLiteral("GPU")};

    static constexpr const char* PATH_PLATFORM = "/xyz/ljones";
    static constexpr const char* INTERFACE_PLATFORM = "xyz.ljones.Platform";
    static constexpr const char* INTERFACE_AURA = "xyz.ljones.Aura";
    static constexpr const char* INTERFACE_FAN_CURVES = "xyz.ljones.FanCurves";
    static constexpr const char* INTERFACE_ARMOURY = "xyz.ljones.AsusArmoury";
    static constexpr const char* ARMOURY_ROOT = "/xyz/ljones/asus_armoury";
    static constexpr const char* INTERFACE_PROPERTIES = "org.freedesktop.DBus.Properties";

    QDBusServiceWatcher *m_serviceWatcher = nullptr;
    QString m_auraPath;
    QString m_slashPath;
    bool m_slashModeIsByte = false;
    bool m_fanCurveStructs = true;   // asusd 6.x uses (yyyyyyyy)

    QStringList m_armouryAttributes;
    bool m_hasDgpuDisable = false;
    bool m_hasGpuMux = false;
    int m_dgpuDisable = -1;
    int m_dgpuDisableQueued = -1;
    int m_gpuMux = -1;
    int m_gpuMuxQueued = -1;

    bool m_connected = false;
    int m_platformProfile = ProfileBalanced;
    QList<quint32> m_profileChoices;  // daemon numbering
    quint8 m_chargeLimit = 100;

    quint32 m_ledBrightness = 2; // Medium
    QList<quint32> m_supportedAuraModes;
    quint32 m_auraMode = AsusdAuraMode::Static;
    QColor m_auraColor1 = QColor(255, 0, 0);
    QColor m_auraColor2 = QColor(0, 0, 0);
    int m_auraSpeed = 1;
};

#endif // ASUSDCLIENT_H
