#ifndef MODECONTROLLER_H
#define MODECONTROLLER_H

#include <QMap>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <functional>
#include "AsusdClient.h"

// Modes, fan presets and power presets.
//
//   fan preset   = fan curves (CPU + GPU)
//   power preset = platform profile + optional watt limits
//   mode         = both together: Silent, Balanced and Turbo use the fan and
//                  the power preset of the same name. Any other combination,
//                  and any edited curve or limit, is "Custom".
//
// asusd stores one fan curve per platform profile and applies it when the
// profile becomes active. The presets are therefore kept by this app; the
// chosen fan preset is written into the slot of the active profile, and slots
// of inactive profiles always hold the preset of the mode with the same name.
// That way Fn+F5 or asusctl still switch between complete modes.
class ModeController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ isAvailable NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ isBusy NOTIFY busyChanged)
    Q_PROPERTY(int currentMode READ currentMode NOTIFY stateChanged)
    Q_PROPERTY(QString currentModeName READ currentModeName NOTIFY stateChanged)
    // A custom combination has been used before and can be selected again
    Q_PROPERTY(bool hasCustomMode READ hasCustomMode NOTIFY stateChanged)

    // [{id, name, builtin}]; includes "custom" while there are unsaved values
    Q_PROPERTY(QVariantList fanPresets READ fanPresets NOTIFY presetsChanged)
    Q_PROPERTY(QString fanPreset READ fanPreset NOTIFY stateChanged)
    Q_PROPERTY(bool fansAvailable READ fansAvailable NOTIFY stateChanged)
    // The curves in use, [{temp, fan}] with fan in percent
    Q_PROPERTY(QVariantList cpuCurve READ cpuCurve NOTIFY stateChanged)
    Q_PROPERTY(QVariantList gpuCurve READ gpuCurve NOTIFY stateChanged)
    // false: the firmware controls the fans
    Q_PROPERTY(bool fanCurvesEnabled READ fanCurvesEnabled NOTIFY stateChanged)
    // What the fan controller of the laptop really runs, read from the kernel
    // by checkHardware(): "active" (the shown curves), "different" or "" (unknown)
    Q_PROPERTY(QString hardwareState READ hardwareState NOTIFY hardwareStateChanged)

    Q_PROPERTY(QVariantList powerPresets READ powerPresets NOTIFY presetsChanged)
    Q_PROPERTY(QString powerPreset READ powerPreset NOTIFY stateChanged)
    // Which presets the three modes stand for: [{name, fan, power}]
    Q_PROPERTY(QVariantList modes READ modes NOTIFY stateChanged)
    // Counts up with every change. The editor binds to it, because it asks for
    // the values of a preset with fanPresetData() and powerPresetData().
    Q_PROPERTY(int revision READ revision NOTIFY stateChanged)
    Q_PROPERTY(bool onBattery READ onBattery NOTIFY stateChanged)

    // Switch the mode when the charger is plugged in or removed
    Q_PROPERTY(bool autoSwitch READ autoSwitch WRITE setAutoSwitch NOTIFY autoSwitchChanged)
    Q_PROPERTY(int modeOnAc READ modeOnAc WRITE setModeOnAc NOTIFY autoSwitchChanged)
    Q_PROPERTY(int modeOnBattery READ modeOnBattery WRITE setModeOnBattery NOTIFY autoSwitchChanged)

public:
    enum Mode { Silent = 0, Balanced = 1, Turbo = 2, Custom = 3 };
    Q_ENUM(Mode)

    // readOnBattery tells the current power source. asusd reports a change
    // earlier than setOnBattery() does, so it is asked again before reading.
    ModeController(AsusdClient *client, std::function<bool()> readOnBattery, QObject *parent = nullptr);

    bool isAvailable() const { return m_synced; }
    bool isBusy() const { return m_busy; }
    int currentMode() const { return modeOf(m_sel); }
    QString currentModeName() const { return modeName(currentMode()); }
    bool hasCustomMode() const { return m_hasLastCustom; }

    QVariantList fanPresets() const;
    QString fanPreset() const { return m_sel.fanId; }
    bool fansAvailable() const { return m_fansAvailable; }
    QVariantList cpuCurve() const { return toPoints(shownCurves().cpu); }
    QVariantList gpuCurve() const { return toPoints(shownCurves().gpu); }
    bool fanCurvesEnabled() const { return shownCurves().enabled; }

    QVariantList powerPresets() const;
    QString powerPreset() const { return m_sel.powerId; }
    QVariantList modes() const;
    int revision() const { return m_revision; }
    bool onBattery() const { return m_onBattery; }

    bool autoSwitch() const { return m_autoSwitch; }
    int modeOnAc() const { return m_modeOnAc; }
    int modeOnBattery() const { return m_modeOnBattery; }
    void setAutoSwitch(bool on);
    void setModeOnAc(int mode);
    void setModeOnBattery(int mode);

    Q_INVOKABLE QString modeName(int mode) const;
    Q_INVOKABLE QString modeDescription(int mode) const;

    // Custom selects the last custom combination
    Q_INVOKABLE void setMode(int mode);
    Q_INVOKABLE void setFanPreset(const QString &id);
    Q_INVOKABLE void setPowerPreset(const QString &id);

    // --- Editor: changes presets and modes, never the selection ---

    Q_INVOKABLE void setModeFan(int mode, const QString &fanId);
    Q_INVOKABLE void setModePower(int mode, const QString &powerId);

    // {cpu, gpu, enabled, inUse}
    Q_INVOKABLE QVariantMap fanPresetData(const QString &id) const;
    Q_INVOKABLE void editFanCurve(const QString &id, int fan, const QVariantList &points);
    // Factory curves for Silent, Balanced or Turbo
    Q_INVOKABLE void resetFanPreset(const QString &id);

    // {profile, builtin, inUse, limitsEnabled, limits}. Each limit is
    // {attr, name, unit, value, min, max}; the list is empty until the ranges
    // of that power source have been seen once.
    Q_INVOKABLE QVariantMap powerPresetData(const QString &id, bool battery) const;
    Q_INVOKABLE void setPowerProfile(const QString &id, int profile);   // own presets only
    Q_INVOKABLE void setLimit(const QString &id, bool battery, const QString &attribute, int value);
    Q_INVOKABLE void setLimitsEnabled(const QString &id, bool battery, bool enabled);

    // New preset with the values of another one. Returns its id, "" if refused.
    Q_INVOKABLE QString createFanPreset(const QString &name, const QString &sourceId);
    Q_INVOKABLE QString createPowerPreset(const QString &name, const QString &sourceId);
    // Modes that used it go back to their original preset
    Q_INVOKABLE void deleteFanPreset(const QString &id);
    Q_INVOKABLE void deletePowerPreset(const QString &id);

    // Re-read the state from asusd (e.g. when the window is opened)
    Q_INVOKABLE void refresh();

    QString hardwareState() const { return m_hardwareState; }
    Q_INVOKABLE void checkHardware();
    void setHwmonRoot(const QString &path) { m_hwmonRoot = path; }   // for tests

    // Time asusd gets to react to a new power source or profile
    void setSettleTime(int msec) { m_settleMs = msec; }

    static FanCurve normalizedCurve(const QVariantList &points);

public slots:
    void setOnBattery(bool onBattery);

signals:
    void stateChanged();
    void presetsChanged();
    void hardwareStateChanged();
    void busyChanged();
    void currentModeChanged(int mode);
    void autoSwitchChanged();
    void errorOccurred(const QString &message);

private:
    using Done = AsusdClient::Done;
    using Step = std::function<void(Done)>;
    using Limits = QMap<QString, int>;

    struct FanPreset {
        QString id, name;
        FanCurveSet curves;
    };
    struct PowerPreset {
        QString id, name;
        int profile = Balanced;
        Limits ac, battery;   // empty: firmware defaults on that power source
        const Limits &limits(bool onBattery) const { return onBattery ? battery : ac; }
        Limits &limits(bool onBattery) { return onBattery ? battery : ac; }
    };
    struct Selection {
        QString fanId, powerId;
        bool operator==(const Selection &o) const { return fanId == o.fanId && powerId == o.powerId; }
    };

    static QString builtinId(int mode);
    static int builtinMode(const QString &id);   // -1 for other presets
    static QVariantList toPoints(const FanCurve &curve);

    int modeOf(const Selection &sel) const;
    Selection modeSelection(int mode) const { return m_modeMap[mode]; }
    // The selection that belongs to a platform profile set by Fn+F5 or asusctl
    int modeOfProfile(int profile) const;   // -1: no mode uses this profile
    Selection selectionOfProfile(int profile) const;
    QString slotFan(int profile) const;
    FanPreset *findFan(const QString &id);
    PowerPreset *findPower(const QString &id);
    PowerPreset power(const QString &id) const;
    bool compatible(const Selection &sel) const;
    bool allCompatible() const;
    void presetEdited();
    void setModeMap(int mode, const Selection &sel);
    QString checkedName(const QString &name, const QVariantList &existing);
    // What a fan preset means for the slot of a platform profile
    FanCurveSet curvesFor(const QString &fanId, int profile) const;
    FanCurveSet shownCurves() const;
    bool slotMatches(const QString &fanId, int profile) const;
    bool limitsMatch(const Limits &wanted) const;
    static int clampedTo(const QMap<QString, PowerLimit> &ranges, const QString &attribute, int value);
    int clamped(const QString &attribute, int value) const { return clampedTo(m_limits, attribute, value); }

    // Talking to asusd: one operation at a time, the newest request wins
    void select(const Selection &sel);
    void requestApply();
    void requestSync();
    void next();
    void startSync();
    void startApply();
    void readState(Done done);
    void readTuning(Done done);
    void applyLimits(Done done);
    void reconcile();
    void setBusy(bool busy);
    void runSteps(QList<Step> steps, Done done);

    void onConnectedChanged(bool connected);
    void onExternalChange();
    void onPowerSourceSettled();

    void notify();
    void load();
    void save() const;

    AsusdClient *m_client;
    std::function<bool()> m_readOnBattery;
    QTimer m_externalTimer;
    QTimer m_sourceTimer;
    int m_settleMs = 1500;

    // Presets and selection (persistent)
    QList<FanPreset> m_fanPresets;       // builtin ones first
    QList<PowerPreset> m_powerPresets;   // builtin ones first
    Selection m_modeMap[3];              // presets of Silent, Balanced and Turbo
    int m_modeHint = Balanced;           // the chosen one if several modes are equal
    FanPreset m_customFan;
    PowerPreset m_customPower;
    Selection m_sel;
    Selection m_lastCustom;
    bool m_hasLastCustom = false;
    bool m_hasSavedSelection = false;

    // State of asusd
    int m_hwProfile = Balanced;
    FanCurveSet m_slots[3];
    bool m_fansAvailable = false;
    bool m_tuningSupported = false;
    bool m_tuningEnabled = false;
    QMap<QString, PowerLimit> m_limits;          // for the current power source
    QMap<QString, PowerLimit> m_ranges[2];       // last seen on AC, on battery (persistent)
    bool m_onBattery = false;

    bool m_synced = false;
    bool m_firstSync = true;
    bool m_busy = false;
    bool m_pendingApply = false;
    bool m_pendingSync = false;
    int m_lastMode = -1;
    int m_revision = 0;
    QVariantList m_lastPresets;
    QString m_hardwareState;
    QString m_hwmonRoot = QStringLiteral("/sys/class/hwmon");

    bool m_autoSwitch = false;
    int m_modeOnAc = Balanced;
    int m_modeOnBattery = Silent;
};

#endif // MODECONTROLLER_H
