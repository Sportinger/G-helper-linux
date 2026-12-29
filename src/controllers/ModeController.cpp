#include "ModeController.h"
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QUuid>
#include <algorithm>
#include <memory>

namespace {

const QString CUSTOM = QStringLiteral("custom");
const QString FIRMWARE = QStringLiteral("firmware");   // fan preset: no curve, the laptop decides
const QString SETTINGS_KEY = QStringLiteral("Modes/state");

struct LimitInfo {
    const char *attribute;
    const char *name;
    const char *unit;
};

// In display order. The CPU limits must not decrease from one to the next.
const LimitInfo CPU_LIMITS[] = {
    {"ppt_pl1_spl", QT_TRANSLATE_NOOP("ModeController", "CPU sustained"), "W"},
    {"ppt_pl2_sppt", QT_TRANSLATE_NOOP("ModeController", "CPU boost"), "W"},
    {"ppt_pl3_fppt", QT_TRANSLATE_NOOP("ModeController", "CPU peak"), "W"},
};
const LimitInfo OTHER_LIMITS[] = {
    {"nv_tgp", QT_TRANSLATE_NOOP("ModeController", "GPU power"), "W"},
    {"nv_dynamic_boost", QT_TRANSLATE_NOOP("ModeController", "GPU dynamic boost"), "W"},
    {"nv_temp_target", QT_TRANSLATE_NOOP("ModeController", "GPU temperature limit"), "°C"},
};

QList<LimitInfo> allLimits()
{
    QList<LimitInfo> list;
    for (const LimitInfo &l : CPU_LIMITS) list << l;
    for (const LimitInfo &l : OTHER_LIMITS) list << l;
    return list;
}

QString newId()
{
    return QStringLiteral("user-") + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
}

QJsonArray curveToJson(const FanCurve &curve)
{
    QJsonArray a;
    for (const FanPoint &p : curve)
        a << QJsonArray{p.temp, p.pwm};
    return a;
}

FanCurve curveFromJson(const QJsonArray &a)
{
    FanCurve curve;
    for (const QJsonValue &v : a) {
        const QJsonArray p = v.toArray();
        curve << FanPoint{qBound(0, p.at(0).toInt(), 255), qBound(0, p.at(1).toInt(), 255)};
    }
    return curve;
}

QJsonObject limitsToJson(const QMap<QString, int> &limits)
{
    QJsonObject o;
    for (auto it = limits.begin(); it != limits.end(); ++it)
        o[it.key()] = it.value();
    return o;
}

QMap<QString, int> limitsFromJson(const QJsonObject &o)
{
    QMap<QString, int> limits;
    for (auto it = o.begin(); it != o.end(); ++it)
        limits[it.key()] = it.value().toInt();
    return limits;
}

}

ModeController::ModeController(AsusdClient *client, std::function<bool()> readOnBattery, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_readOnBattery(std::move(readOnBattery))
{
    m_onBattery = m_readOnBattery();
    m_customFan.id = CUSTOM;
    m_customPower.id = CUSTOM;
    m_sel = modeSelection(Balanced);
    load();

    // asusd reports a profile switch before it has finished applying it
    m_externalTimer.setSingleShot(true);
    m_externalTimer.setInterval(600);
    connect(&m_externalTimer, &QTimer::timeout, this, &ModeController::requestSync);
    m_sourceTimer.setSingleShot(true);
    connect(&m_sourceTimer, &QTimer::timeout, this, &ModeController::onPowerSourceSettled);

    connect(m_client, &AsusdClient::connectedChanged, this, &ModeController::onConnectedChanged);
    connect(m_client, &AsusdClient::platformProfileChanged, this, &ModeController::onExternalChange);
    connect(m_client, &AsusdClient::powerTuningChanged, this, &ModeController::onExternalChange);

    if (m_client->isConnected())
        onConnectedChanged(true);
}

// --- Names -----------------------------------------------------------------------

QString ModeController::builtinId(int mode)
{
    switch (mode) {
        case Silent: return QStringLiteral("silent");
        case Turbo: return QStringLiteral("turbo");
        default: return QStringLiteral("balanced");
    }
}

int ModeController::builtinMode(const QString &id)
{
    for (int mode : {Silent, Balanced, Turbo}) {
        if (id == builtinId(mode))
            return mode;
    }
    return -1;
}

QString ModeController::modeName(int mode) const
{
    switch (mode) {
        case Silent: return tr("Silent");
        case Balanced: return tr("Balanced");
        case Turbo: return tr("Turbo");
        case Custom: return tr("Custom");
        default: return tr("Unknown");
    }
}

QString ModeController::modeDescription(int mode) const
{
    switch (mode) {
        case Silent: return tr("Quiet fans, low power.");
        case Balanced: return tr("Balanced fans and power for daily use.");
        case Turbo: return tr("Full power, strong cooling.");
        case Custom: return m_hasLastCustom ? tr("Your last own combination of fans and power.")
                                            : tr("Change the fans or the power to create your own mode.");
        default: return QString();
    }
}

// --- Presets ---------------------------------------------------------------------

int ModeController::modeOf(const Selection &sel) const
{
    const int mode = builtinMode(sel.powerId);
    if (mode < 0)
        return Custom;
    return !m_fansAvailable || sel.fanId == sel.powerId ? mode : int(Custom);
}

ModeController::PowerPreset ModeController::power(const QString &id) const
{
    if (id == CUSTOM)
        return m_customPower;
    for (const PowerPreset &p : m_userPower) {
        if (p.id == id)
            return p;
    }
    PowerPreset p;
    p.id = id;
    p.profile = qMax(0, builtinMode(id));
    p.name = modeName(p.profile);
    return p;
}

FanCurveSet ModeController::curvesFor(const QString &fanId, int profile) const
{
    if (fanId == CUSTOM)
        return m_customFan.curves;

    for (const FanPreset &p : m_fanPresets) {
        if (p.id != (fanId == FIRMWARE ? builtinId(profile) : fanId))
            continue;
        FanCurveSet curves = p.curves;
        if (fanId == FIRMWARE) {
            curves.enabled = false;
        } else if (builtinMode(fanId) >= 0 && builtinMode(fanId) != profile) {
            // "Firmware control" would mean the curve of the other profile
            curves.enabled = true;
        }
        return curves;
    }
    return m_slots[profile];
}

FanCurveSet ModeController::shownCurves() const
{
    return curvesFor(m_sel.fanId, power(m_sel.powerId).profile);
}

bool ModeController::slotMatches(const QString &fanId, int profile) const
{
    if (fanId == FIRMWARE)
        return !m_slots[profile].enabled;
    return m_slots[profile] == curvesFor(fanId, profile);
}

QVariantList ModeController::fanPresets() const
{
    QVariantList list;
    for (const FanPreset &p : m_fanPresets) {
        const int mode = builtinMode(p.id);
        list << QVariantMap{{"id", p.id}, {"name", mode >= 0 ? modeName(mode) : p.name}, {"builtin", mode >= 0}};
    }
    list << QVariantMap{{"id", FIRMWARE}, {"name", tr("Automatic")}, {"builtin", true}};
    if (m_sel.fanId == CUSTOM || !m_customFan.curves.cpu.isEmpty())
        list << QVariantMap{{"id", CUSTOM}, {"name", tr("Custom")}, {"builtin", true}};
    return list;
}

QVariantList ModeController::powerPresets() const
{
    QVariantList list;
    for (int mode : {Silent, Balanced, Turbo})
        list << QVariantMap{{"id", builtinId(mode)}, {"name", modeName(mode)}, {"builtin", true}};
    for (const PowerPreset &p : m_userPower)
        list << QVariantMap{{"id", p.id}, {"name", p.name}, {"builtin", false}};
    if (m_sel.powerId == CUSTOM || !m_customPower.ac.isEmpty() || !m_customPower.battery.isEmpty())
        list << QVariantMap{{"id", CUSTOM}, {"name", tr("Custom")}, {"builtin", true}};
    return list;
}

QVariantList ModeController::toPoints(const FanCurve &curve)
{
    QVariantList list;
    for (const FanPoint &p : curve)
        list << QVariantMap{{"temp", p.temp}, {"fan", p.pwm * 100.0 / 255.0}};
    return list;
}

FanCurve ModeController::normalizedCurve(const QVariantList &points)
{
    // asusd rejects curves where temperature or fan speed goes down
    FanCurve curve;
    for (const QVariant &v : points) {
        const QVariantMap p = v.toMap();
        curve << FanPoint{qBound(0, p.value("temp").toInt(), 255),
                          qBound(0, qRound(p.value("fan").toDouble() * 2.55), 255)};
    }
    std::stable_sort(curve.begin(), curve.end(), [](const FanPoint &a, const FanPoint &b) { return a.temp < b.temp; });
    int pwm = 0;
    for (FanPoint &p : curve)
        pwm = p.pwm = qMax(pwm, p.pwm);
    return curve;
}

// --- Limits ------------------------------------------------------------------------

int ModeController::clamped(const QString &attribute, int value) const
{
    const PowerLimit limit = m_limits.value(attribute);
    return limit.adjustable() ? qBound(limit.min, value, limit.max) : value;
}

bool ModeController::limitsMatch(const Limits &wanted) const
{
    if (wanted.isEmpty() || !m_tuningSupported)
        return !m_tuningEnabled;
    if (!m_tuningEnabled)
        return false;
    for (auto it = wanted.begin(); it != wanted.end(); ++it) {
        const PowerLimit limit = m_limits.value(it.key());
        if (limit.adjustable() && limit.value != clamped(it.key(), it.value()))
            return false;
    }
    return true;
}

QVariantList ModeController::limits() const
{
    const Limits wanted = power(m_sel.powerId).limits(m_onBattery);
    QVariantList list;
    for (const LimitInfo &info : allLimits()) {
        const PowerLimit limit = m_limits.value(info.attribute);
        if (!limit.adjustable())
            continue;
        const int value = wanted.contains(info.attribute) ? clamped(info.attribute, wanted.value(info.attribute))
                                                          : limit.value;
        list << QVariantMap{{"attr", info.attribute}, {"name", tr(info.name)},
                            {"unit", QString::fromUtf8(info.unit)},
                            {"value", value}, {"min", limit.min}, {"max", limit.max}};
    }
    return list;
}

// --- User actions --------------------------------------------------------------------

void ModeController::select(const Selection &sel)
{
    if (!m_synced) {
        emit errorOccurred(tr("Modes are not available (asusd not running)"));
        return;
    }

    const PowerPreset p = power(sel.powerId);
    if (m_fansAvailable && !(p.ac.isEmpty() && p.battery.isEmpty()) && !curvesFor(sel.fanId, p.profile).enabled) {
        emit errorOccurred(tr("Own power limits need a fan curve. Choose a fan preset other than Automatic first."));
        notify();   // controls in the UI jump back
        return;
    }

    m_sel = sel;
    if (modeOf(sel) == Custom) {
        m_lastCustom = sel;
        m_hasLastCustom = true;
    }
    save();
    notify();
    requestApply();
}

void ModeController::setMode(int mode)
{
    if (mode == Custom) {
        if (m_hasLastCustom)
            select(m_lastCustom);
    } else if (mode >= Silent && mode <= Turbo) {
        select(modeSelection(mode));
    }
}

void ModeController::setFanPreset(const QString &id)
{
    select({id, m_sel.powerId});
}

void ModeController::setPowerPreset(const QString &id)
{
    select({m_sel.fanId, id});
}

void ModeController::editFanCurve(int fan, const QVariantList &points)
{
    FanCurveSet curves = shownCurves();
    (fan == AsusdClient::FanGpu ? curves.gpu : curves.cpu) = normalizedCurve(points);
    curves.enabled = true;
    m_customFan.curves = curves;
    select({CUSTOM, m_sel.powerId});
}

void ModeController::setLimit(const QString &attribute, int value)
{
    PowerPreset p = power(m_sel.powerId);
    Limits &limits = p.limits(m_onBattery);
    if (limits.isEmpty()) {
        for (auto it = m_limits.cbegin(); it != m_limits.cend(); ++it) {
            if (it.value().adjustable())
                limits[it.key()] = it.value().value;
        }
    }
    limits[attribute] = clamped(attribute, value);

    // Push the neighbours along so sustained <= boost <= peak
    const int count = std::size(CPU_LIMITS);
    for (int i = 0; i < count; ++i) {
        if (attribute != QLatin1String(CPU_LIMITS[i].attribute))
            continue;
        for (int j = i + 1; j < count; ++j) {
            const QString a = CPU_LIMITS[j].attribute;
            if (limits.contains(a))
                limits[a] = clamped(a, qMax(limits[a], limits[attribute]));
        }
        for (int j = 0; j < i; ++j) {
            const QString a = CPU_LIMITS[j].attribute;
            if (limits.contains(a))
                limits[a] = clamped(a, qMin(limits[a], limits[attribute]));
        }
    }

    const PowerPreset previous = m_customPower;
    p.id = CUSTOM;
    p.name.clear();
    m_customPower = p;
    select({m_sel.fanId, CUSTOM});
    if (m_sel.powerId != CUSTOM)   // refused
        m_customPower = previous;
}

void ModeController::setLimitsEnabled(bool enabled)
{
    if (enabled == limitsEnabled())
        return;
    if (enabled) {
        const QVariantList current = limits();
        if (!current.isEmpty()) {
            const QVariantMap first = current.constFirst().toMap();
            setLimit(first.value("attr").toString(), first.value("value").toInt());
        }
        return;
    }

    PowerPreset p = power(m_sel.powerId);
    p.limits(m_onBattery).clear();
    if (p.limits(!m_onBattery).isEmpty()) {
        select({m_sel.fanId, builtinId(p.profile)});
    } else {
        p.id = CUSTOM;
        p.name.clear();
        m_customPower = p;
        select({m_sel.fanId, CUSTOM});
    }
}

bool ModeController::saveFanPreset(const QString &rawName)
{
    const QString name = rawName.simplified().left(24);
    const FanCurveSet curves = shownCurves();
    if (name.isEmpty() || !m_synced)
        return false;
    if (!curves.enabled) {
        emit errorOccurred(tr("There is no fan curve to save"));
        return false;
    }
    if (name.compare(tr("Custom"), Qt::CaseInsensitive) == 0 || name.compare(tr("Automatic"), Qt::CaseInsensitive) == 0) {
        emit errorOccurred(tr("Please choose another name"));
        return false;
    }

    QString id;
    for (FanPreset &p : m_fanPresets) {
        const int mode = builtinMode(p.id);
        if (name.compare(mode >= 0 ? modeName(mode) : p.name, Qt::CaseInsensitive) == 0) {
            p.curves = curves;
            id = p.id;
        }
    }
    if (id.isEmpty()) {
        id = newId();
        m_fanPresets << FanPreset{id, name, curves};
    }
    select({id, m_sel.powerId});
    return true;
}

bool ModeController::savePowerPreset(const QString &rawName)
{
    const QString name = rawName.simplified().left(24);
    if (name.isEmpty() || !m_synced)
        return false;
    for (int mode : {Silent, Balanced, Turbo, Custom}) {
        if (name.compare(modeName(mode), Qt::CaseInsensitive) == 0) {
            emit errorOccurred(tr("Please choose another name"));
            return false;
        }
    }

    PowerPreset p = power(m_sel.powerId);
    p.name = name;
    p.id.clear();
    for (PowerPreset &existing : m_userPower) {
        if (name.compare(existing.name, Qt::CaseInsensitive) == 0) {
            p.id = existing.id;
            existing = p;
        }
    }
    if (p.id.isEmpty()) {
        p.id = newId();
        m_userPower << p;
    }
    select({m_sel.fanId, p.id});
    return true;
}

void ModeController::deleteFanPreset(const QString &id)
{
    if (builtinMode(id) >= 0)
        return;
    for (int i = 0; i < m_fanPresets.size(); ++i) {
        if (m_fanPresets[i].id != id)
            continue;
        // Keep running with the same values, just without the name
        if (m_sel.fanId == id || m_lastCustom.fanId == id) {
            m_customFan.curves = m_fanPresets[i].curves;
            if (m_sel.fanId == id) m_sel.fanId = CUSTOM;
            if (m_lastCustom.fanId == id) m_lastCustom.fanId = CUSTOM;
        }
        m_fanPresets.removeAt(i);
        save();
        notify();
        return;
    }
}

void ModeController::deletePowerPreset(const QString &id)
{
    for (int i = 0; i < m_userPower.size(); ++i) {
        if (m_userPower[i].id != id)
            continue;
        if (m_sel.powerId == id || m_lastCustom.powerId == id) {
            m_customPower = m_userPower[i];
            m_customPower.id = CUSTOM;
            m_customPower.name.clear();
            if (m_sel.powerId == id) m_sel.powerId = CUSTOM;
            if (m_lastCustom.powerId == id) m_lastCustom.powerId = CUSTOM;
        }
        m_userPower.removeAt(i);
        save();
        notify();
        return;
    }
}

void ModeController::resetFanPreset(const QString &id)
{
    const int mode = builtinMode(id);
    if (mode < 0 || !m_synced || !m_fansAvailable)
        return;
    if (m_busy) {
        emit errorOccurred(tr("Please try again in a moment"));
        return;
    }

    // asusd briefly switches to that profile to read its factory curve
    setBusy(true);
    runSteps({
        [this, mode](Done done) { m_client->resetFanCurves(mode, done); },
        [this](Done done) { QTimer::singleShot(m_settleMs / 2, this, [done]() { done(true); }); },
        [this](Done done) { readState(done); },
    }, [this, mode, id](bool ok) {
        if (ok) {
            for (FanPreset &p : m_fanPresets) {
                if (p.id == id)
                    p.curves = m_slots[mode];
            }
            save();
            m_pendingApply = true;
        } else {
            m_pendingSync = true;
        }
        setBusy(false);
        notify();
        next();
    });
}

void ModeController::refresh()
{
    if (m_client->isConnected())
        requestSync();
}

// --- Power source ---------------------------------------------------------------------

void ModeController::setAutoSwitch(bool on)
{
    if (m_autoSwitch == on)
        return;
    m_autoSwitch = on;
    save();
    emit autoSwitchChanged();
    if (on)
        setMode(m_onBattery ? m_modeOnBattery : m_modeOnAc);
}

void ModeController::setModeOnAc(int mode)
{
    if (m_modeOnAc == mode || mode < Silent || mode > Custom)
        return;
    m_modeOnAc = mode;
    save();
    emit autoSwitchChanged();
    if (m_autoSwitch && !m_onBattery)
        setMode(mode);
}

void ModeController::setModeOnBattery(int mode)
{
    if (m_modeOnBattery == mode || mode < Silent || mode > Custom)
        return;
    m_modeOnBattery = mode;
    save();
    emit autoSwitchChanged();
    if (m_autoSwitch && m_onBattery)
        setMode(mode);
}

void ModeController::setOnBattery(bool onBattery)
{
    if (m_onBattery == onBattery)
        return;
    m_onBattery = onBattery;
    m_sourceTimer.start(m_settleMs);   // asusd reacts to the change as well
    notify();
}

void ModeController::onPowerSourceSettled()
{
    if (!m_client->isConnected())
        return;
    if (m_busy) {
        m_sourceTimer.start(m_settleMs);
        return;
    }

    // Limits are stored per power source: bring back what is selected
    setBusy(true);
    readState([this](bool ok) {
        if (ok && !m_pendingApply) {
            const int mode = m_onBattery ? m_modeOnBattery : m_modeOnAc;
            if (m_autoSwitch && mode != Custom)
                m_sel = modeSelection(mode);
            else if (m_autoSwitch && m_hasLastCustom)
                m_sel = m_lastCustom;
            else if (m_hwProfile != power(m_sel.powerId).profile)   // switched by asusd itself
                m_sel = modeSelection(m_hwProfile);
            m_pendingApply = true;
            save();
        }
        setBusy(false);
        notify();
        next();
    });
}

// --- asusd -------------------------------------------------------------------------------

void ModeController::onConnectedChanged(bool connected)
{
    if (connected) {
        m_firstSync = true;
        requestSync();
    } else {
        m_synced = false;
        m_pendingApply = false;
        m_pendingSync = false;
        notify();
    }
}

void ModeController::onExternalChange()
{
    m_externalTimer.start();
}

void ModeController::setBusy(bool busy)
{
    if (m_busy != busy) {
        m_busy = busy;
        emit busyChanged();
    }
}

void ModeController::requestApply()
{
    m_pendingApply = true;
    next();
}

void ModeController::requestSync()
{
    setOnBattery(m_readOnBattery());
    m_pendingSync = true;
    next();
}

void ModeController::next()
{
    if (m_busy || !m_client->isConnected())
        return;
    if (m_pendingApply && m_synced) {
        m_pendingApply = false;
        startApply();
    } else if (m_pendingSync) {
        m_pendingSync = false;
        // The state is in flux right after a power source change
        if (!m_sourceTimer.isActive())
            startSync();
    }
}

void ModeController::runSteps(QList<Step> steps, Done done)
{
    if (steps.isEmpty()) {
        done(true);
        return;
    }
    const Step step = steps.takeFirst();
    step([this, steps, done](bool ok) {
        if (ok)
            runSteps(steps, done);
        else
            done(false);
    });
}

void ModeController::readState(Done done)
{
    QList<Step> steps;
    steps << [this](Done d) {
        m_client->readPlatformProfile([this, d](bool ok, int profile) {
            if (ok) m_hwProfile = profile;
            d(ok);
        });
    };
    for (int profile : {Silent, Balanced, Turbo}) {
        steps << [this, profile](Done d) {
            m_client->readFanCurves(profile, [this, profile, d](bool ok, const FanCurveSet &set) {
                // A laptop without fan curves still has modes
                m_fansAvailable = ok && (profile == Silent || m_fansAvailable);
                m_slots[profile] = ok ? set : FanCurveSet();
                d(true);
            });
        };
    }
    steps << [this](Done d) { readTuning(d); };
    runSteps(steps, done);
}

void ModeController::readTuning(Done done)
{
    QList<Step> steps;
    const QStringList attributes = m_client->armouryAttributes();
    for (const LimitInfo &info : allLimits()) {
        const QString attribute = info.attribute;
        if (!attributes.contains(attribute))
            continue;
        steps << [this, attribute](Done d) {
            m_client->readPowerLimit(attribute, [this, attribute, d](bool ok, const PowerLimit &limit) {
                if (ok) m_limits[attribute] = limit;
                else m_limits.remove(attribute);
                d(true);
            });
        };
    }
    if (steps.isEmpty()) {
        m_tuningSupported = m_tuningEnabled = false;
        m_limits.clear();
        done(true);
        return;
    }
    m_client->readPowerTuning([this, steps, done](bool ok, bool enabled) {
        m_tuningSupported = ok;
        m_tuningEnabled = ok && enabled;
        if (ok) {
            runSteps(steps, done);
        } else {
            m_limits.clear();
            done(true);
        }
    });
}

void ModeController::startSync()
{
    setBusy(true);
    readState([this](bool ok) {
        if (ok) {
            // A newer choice of the user wins over what was read
            if (!m_pendingApply || !m_synced)
                reconcile();
            m_synced = true;
            m_firstSync = false;
        }
        setBusy(false);
        notify();
        next();
    });
}

// Compares asusd's state with the selection and adopts changes made elsewhere
// (Fn+F5, asusctl, ROG Control Center)
void ModeController::reconcile()
{
    if (m_fansAvailable && m_fanPresets.isEmpty()) {
        // First start: the curves stored in asusd become the presets
        for (int mode : {Silent, Balanced, Turbo})
            m_fanPresets << FanPreset{builtinId(mode), QString(), m_slots[mode]};
        save();
    }

    const Selection before = m_sel;
    const bool profileSwitched = m_hwProfile != power(m_sel.powerId).profile;

    if (profileSwitched) {
        m_sel = modeSelection(m_hwProfile);
        if (m_hasSavedSelection) {
            // A complete mode was chosen: also clears leftovers of a custom one
            m_pendingApply = true;
            save();
            return;
        }
    }

    if (!m_fansAvailable) {
        m_sel.fanId = builtinId(m_hwProfile);
    } else if (!slotMatches(m_sel.fanId, m_hwProfile)) {
        QStringList candidates{builtinId(m_hwProfile)};
        for (const FanPreset &p : m_fanPresets)
            candidates << p.id;
        candidates << FIRMWARE;
        QString match;
        for (const QString &id : candidates) {
            if (match.isEmpty() && slotMatches(id, m_hwProfile))
                match = id;
        }
        if (match.isEmpty()) {
            m_customFan.curves = m_slots[m_hwProfile];
            match = CUSTOM;
        }
        m_sel.fanId = match;
    }

    const Limits wanted = power(m_sel.powerId).limits(m_onBattery);
    if (!limitsMatch(wanted)) {
        if (!m_tuningEnabled && m_firstSync && m_hasSavedSelection) {
            // The power source changed while the app wasn't running
            m_pendingApply = true;
        } else if (!m_tuningEnabled) {
            m_sel.powerId = builtinId(m_hwProfile);
        } else {
            QString match;
            for (const PowerPreset &p : m_userPower) {
                if (match.isEmpty() && p.profile == m_hwProfile && !p.limits(m_onBattery).isEmpty()
                    && limitsMatch(p.limits(m_onBattery)))
                    match = p.id;
            }
            if (match.isEmpty()) {
                PowerPreset p = power(m_sel.powerId);
                p.id = CUSTOM;
                p.name.clear();
                p.profile = m_hwProfile;
                p.limits(m_onBattery).clear();
                for (auto it = m_limits.cbegin(); it != m_limits.cend(); ++it) {
                    if (it.value().adjustable())
                        p.limits(m_onBattery)[it.key()] = it.value().value;
                }
                m_customPower = p;
                match = CUSTOM;
            }
            m_sel.powerId = match;
        }
    }

    if (!(m_sel == before) || !m_hasSavedSelection) {
        if (modeOf(m_sel) == Custom) {
            m_lastCustom = m_sel;
            m_hasLastCustom = true;
        }
        save();
        m_hasSavedSelection = true;
    }
}

void ModeController::startApply()
{
    const Selection sel = m_sel;
    const PowerPreset p = power(sel.powerId);
    const int profile = p.profile;

    QList<Step> steps;
    if (m_fansAvailable && !slotMatches(sel.fanId, profile)) {
        // Before the profile switch, so asusd applies the right curve right away
        const FanCurveSet curves = curvesFor(sel.fanId, profile);
        steps << [this, profile, curves](Done d) {
            m_client->writeFanCurves(profile, curves, [this, profile, curves, d](bool ok) {
                if (ok) m_slots[profile] = curves;
                d(ok);
            });
        };
    }
    if (m_hwProfile != profile) {
        steps << [this, profile](Done d) {
            m_client->setPlatformProfile(profile, [this, profile, d](bool ok) {
                if (ok) m_hwProfile = profile;
                d(ok);
            });
        };
        steps << [this](Done d) { QTimer::singleShot(m_settleMs / 4, this, [d]() { d(true); }); };
        steps << [this](Done d) { readTuning(d); };
    }

    const Limits wanted = p.limits(m_onBattery);
    steps << [this, wanted](Done d) {
        if (!m_tuningSupported || limitsMatch(wanted)) {
            d(true);
            return;
        }
        QList<Step> tuning;
        if (m_tuningEnabled == wanted.isEmpty()) {
            tuning << [this, wanted](Done t) { m_client->setPowerTuning(!wanted.isEmpty(), t); };
            tuning << [this](Done t) { readTuning(t); };
        }
        for (const LimitInfo &info : allLimits()) {
            const QString attribute = info.attribute;
            if (!wanted.contains(attribute))
                continue;
            tuning << [this, attribute, value = wanted.value(attribute)](Done t) {
                const PowerLimit limit = m_limits.value(attribute);
                if (!limit.adjustable() || limit.value == clamped(attribute, value)) {
                    t(true);
                    return;
                }
                m_client->setPowerLimit(attribute, clamped(attribute, value), t);
            };
        }
        tuning << [this](Done t) { readTuning(t); };
        runSteps(tuning, d);
    };

    // Inactive slots hold the preset of their own mode
    for (int other : {Silent, Balanced, Turbo}) {
        steps << [this, other, profile](Done d) {
            if (!m_fansAvailable || other == profile || slotMatches(builtinId(other), other)) {
                d(true);
                return;
            }
            const FanCurveSet curves = curvesFor(builtinId(other), other);
            m_client->writeFanCurves(other, curves, [this, other, curves, d](bool ok) {
                if (ok) m_slots[other] = curves;
                d(ok);
            });
        };
    }

    setBusy(true);
    runSteps(steps, [this](bool ok) {
        if (!ok) {
            // The error is already on screen; show what the hardware really does.
            // m_hasSavedSelection = false keeps reconcile() from writing again.
            m_hasSavedSelection = false;
            m_pendingSync = true;
        }
        setBusy(false);
        notify();
        next();
    });
}

// --- Persistence ------------------------------------------------------------------------------

void ModeController::notify()
{
    const QVariantList presets{QVariant(fanPresets()), QVariant(powerPresets())};
    if (presets != m_lastPresets) {
        m_lastPresets = presets;
        emit presetsChanged();
    }
    emit stateChanged();
    const int mode = currentMode();
    if (mode != m_lastMode) {
        m_lastMode = mode;
        emit currentModeChanged(mode);
    }
}

void ModeController::save() const
{
    auto fanJson = [](const FanPreset &p) {
        return QJsonObject{{"id", p.id}, {"name", p.name}, {"cpu", curveToJson(p.curves.cpu)},
                           {"gpu", curveToJson(p.curves.gpu)}, {"enabled", p.curves.enabled}};
    };
    auto powerJson = [](const PowerPreset &p) {
        return QJsonObject{{"id", p.id}, {"name", p.name}, {"profile", p.profile},
                           {"ac", limitsToJson(p.ac)}, {"battery", limitsToJson(p.battery)}};
    };

    QJsonArray fans, powers;
    for (const FanPreset &p : m_fanPresets) fans << fanJson(p);
    for (const PowerPreset &p : m_userPower) powers << powerJson(p);

    QJsonObject o{
        {"version", 1},
        {"fanPresets", fans}, {"powerPresets", powers},
        {"customFan", fanJson(m_customFan)}, {"customPower", powerJson(m_customPower)},
        {"fan", m_sel.fanId}, {"power", m_sel.powerId},
        {"autoSwitch", m_autoSwitch}, {"modeOnAc", m_modeOnAc}, {"modeOnBattery", m_modeOnBattery},
    };
    if (m_hasLastCustom) {
        o["lastCustomFan"] = m_lastCustom.fanId;
        o["lastCustomPower"] = m_lastCustom.powerId;
    }
    QSettings settings("g-helper-linux", "g-helper-linux");
    settings.setValue(SETTINGS_KEY, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

void ModeController::load()
{
    QSettings settings("g-helper-linux", "g-helper-linux");
    const QJsonObject o = QJsonDocument::fromJson(settings.value(SETTINGS_KEY).toString().toUtf8()).object();
    if (o.isEmpty())
        return;

    auto fanFrom = [](const QJsonObject &p) {
        FanPreset preset{p["id"].toString(), p["name"].toString(), {}};
        preset.curves.cpu = curveFromJson(p["cpu"].toArray());
        preset.curves.gpu = curveFromJson(p["gpu"].toArray());
        preset.curves.enabled = p["enabled"].toBool();
        return preset;
    };
    auto powerFrom = [](const QJsonObject &p) {
        PowerPreset preset;
        preset.id = p["id"].toString();
        preset.name = p["name"].toString();
        preset.profile = qBound(int(Silent), p["profile"].toInt(Balanced), int(Turbo));
        preset.ac = limitsFromJson(p["ac"].toObject());
        preset.battery = limitsFromJson(p["battery"].toObject());
        return preset;
    };

    for (const QJsonValue &v : o["fanPresets"].toArray())
        m_fanPresets << fanFrom(v.toObject());
    for (const QJsonValue &v : o["powerPresets"].toArray())
        m_userPower << powerFrom(v.toObject());
    m_customFan = fanFrom(o["customFan"].toObject());
    m_customFan.id = CUSTOM;
    m_customPower = powerFrom(o["customPower"].toObject());
    m_customPower.id = CUSTOM;

    m_autoSwitch = o["autoSwitch"].toBool();
    m_modeOnAc = qBound(int(Silent), o["modeOnAc"].toInt(Balanced), int(Custom));
    m_modeOnBattery = qBound(int(Silent), o["modeOnBattery"].toInt(Silent), int(Custom));

    m_sel = {o["fan"].toString(builtinId(Balanced)), o["power"].toString(builtinId(Balanced))};
    m_hasSavedSelection = true;
    if (o.contains("lastCustomFan")) {
        m_lastCustom = {o["lastCustomFan"].toString(), o["lastCustomPower"].toString()};
        m_hasLastCustom = true;
    }
}
