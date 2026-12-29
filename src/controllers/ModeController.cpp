#include "ModeController.h"
#include "PowerSupply.h"
#include <QDir>
#include <QFileInfo>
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
    for (int mode : {Silent, Balanced, Turbo}) {
        m_modeMap[mode] = {builtinId(mode), builtinId(mode)};
        PowerPreset p;
        p.id = builtinId(mode);
        p.profile = mode;
        m_powerPresets << p;
    }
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
                                            : tr("Choose other fans or another power preset below to create your own combination.");
        default: return QString();
    }
}

// --- Presets ---------------------------------------------------------------------

int ModeController::modeOf(const Selection &sel) const
{
    for (int mode : {m_modeHint, int(Silent), int(Balanced), int(Turbo)}) {
        if (sel.powerId == m_modeMap[mode].powerId && (!m_fansAvailable || sel.fanId == m_modeMap[mode].fanId))
            return mode;
    }
    return Custom;
}

int ModeController::modeOfProfile(int profile) const
{
    for (int mode : {profile, int(Silent), int(Balanced), int(Turbo)}) {
        if (power(m_modeMap[mode].powerId).profile == profile)
            return mode;
    }
    return -1;
}

ModeController::Selection ModeController::selectionOfProfile(int profile) const
{
    const int mode = modeOfProfile(profile);
    if (mode >= 0)
        return m_modeMap[mode];
    const Selection sel{m_sel.fanId, builtinId(profile)};
    return compatible(sel) ? sel : Selection{builtinId(profile), builtinId(profile)};
}

QString ModeController::slotFan(int profile) const
{
    const int mode = modeOfProfile(profile);
    return mode >= 0 ? m_modeMap[mode].fanId : builtinId(profile);
}

ModeController::FanPreset *ModeController::findFan(const QString &id)
{
    if (id == CUSTOM)
        return &m_customFan;
    for (FanPreset &p : m_fanPresets) {
        if (p.id == id)
            return &p;
    }
    return nullptr;
}

ModeController::PowerPreset *ModeController::findPower(const QString &id)
{
    if (id == CUSTOM)
        return &m_customPower;
    for (PowerPreset &p : m_powerPresets) {
        if (p.id == id)
            return &p;
    }
    return nullptr;
}

ModeController::PowerPreset ModeController::power(const QString &id) const
{
    if (const PowerPreset *p = const_cast<ModeController *>(this)->findPower(id))
        return *p;
    return m_powerPresets[Balanced];
}

// asusd only accepts power limits together with a fan curve
bool ModeController::compatible(const Selection &sel) const
{
    const PowerPreset p = power(sel.powerId);
    return !m_fansAvailable || (p.ac.isEmpty() && p.battery.isEmpty()) || curvesFor(sel.fanId, p.profile).enabled;
}

bool ModeController::allCompatible() const
{
    return compatible(m_sel) && (!m_hasLastCustom || compatible(m_lastCustom))
        && compatible(m_modeMap[Silent]) && compatible(m_modeMap[Balanced]) && compatible(m_modeMap[Turbo]);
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
    // Curves set by another program
    if (m_sel.fanId == CUSTOM || (m_hasLastCustom && m_lastCustom.fanId == CUSTOM))
        list << QVariantMap{{"id", CUSTOM}, {"name", tr("Custom")}, {"builtin", true}};
    return list;
}

QVariantList ModeController::powerPresets() const
{
    QVariantList list;
    for (const PowerPreset &p : m_powerPresets) {
        const int mode = builtinMode(p.id);
        list << QVariantMap{{"id", p.id}, {"name", mode >= 0 ? modeName(mode) : p.name}, {"builtin", mode >= 0}};
    }
    if (m_sel.powerId == CUSTOM || (m_hasLastCustom && m_lastCustom.powerId == CUSTOM))
        list << QVariantMap{{"id", CUSTOM}, {"name", tr("Custom")}, {"builtin", true}};
    return list;
}

QVariantList ModeController::modes() const
{
    QVariantList list;
    for (int mode : {Silent, Balanced, Turbo})
        list << QVariantMap{{"name", modeName(mode)}, {"fan", m_modeMap[mode].fanId}, {"power", m_modeMap[mode].powerId}};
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

int ModeController::clampedTo(const QMap<QString, PowerLimit> &ranges, const QString &attribute, int value)
{
    const PowerLimit limit = ranges.value(attribute);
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

QVariantMap ModeController::powerPresetData(const QString &id, bool battery) const
{
    const PowerPreset p = power(id);
    const Limits &own = p.limits(battery);
    const auto &ranges = m_ranges[battery];
    QVariantList list;
    for (const LimitInfo &info : allLimits()) {
        const QString attribute = info.attribute;
        const PowerLimit range = ranges.value(attribute);
        if (!range.adjustable())
            continue;
        list << QVariantMap{{"attr", attribute}, {"name", tr(info.name)}, {"unit", QString::fromUtf8(info.unit)},
                            {"value", clampedTo(ranges, attribute, own.value(attribute, range.max))},
                            {"min", range.min}, {"max", range.max}};
    }
    return {{"profile", p.profile}, {"builtin", id == CUSTOM || builtinMode(id) >= 0}, {"inUse", id == m_sel.powerId},
            {"limitsEnabled", !own.isEmpty()}, {"limits", list}};
}

QVariantMap ModeController::fanPresetData(const QString &id) const
{
    const FanCurveSet curves = curvesFor(id, qMax(0, builtinMode(id)));
    return {{"cpu", toPoints(curves.cpu)}, {"gpu", toPoints(curves.gpu)}, {"enabled", curves.enabled},
            {"inUse", id == m_sel.fanId}};
}

// --- User actions --------------------------------------------------------------------

void ModeController::select(const Selection &sel)
{
    if (!m_synced) {
        emit errorOccurred(tr("Modes are not available (asusd not running)"));
        return;
    }

    if (!compatible(sel)) {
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
        m_modeHint = mode;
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

void ModeController::checkHardware()
{
    QString state;
    for (const QFileInfo &device : QDir(m_hwmonRoot).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString path = device.filePath();
        if (PowerSupply::readAttribute(path, "name") != QLatin1String("asus_custom_fan_curve"))
            continue;

        const FanCurveSet shown = shownCurves();
        bool same = true;
        int fan = 1;
        for (const FanCurve &curve : {shown.cpu, shown.gpu}) {
            const QString pwm = QStringLiteral("pwm%1_").arg(fan++);
            const bool enabled = PowerSupply::readNumber(path, pwm + "enable", 0) == 1;
            same = same && enabled == shown.enabled;
            for (int i = 0; same && enabled && i < curve.size(); ++i) {
                const QString point = pwm + QStringLiteral("auto_point%1_").arg(i + 1);
                same = PowerSupply::readNumber(path, point + "temp", -1) == curve[i].temp
                    && PowerSupply::readNumber(path, point + "pwm", -1) == curve[i].pwm;
            }
        }
        state = same ? QStringLiteral("active") : QStringLiteral("different");
        break;
    }
    if (m_hardwareState != state) {
        m_hardwareState = state;
        emit hardwareStateChanged();
    }
}

// --- Editor --------------------------------------------------------------------------

// The selection stays the same, but its presets, or those in the slots of the
// other profiles, may have new values
void ModeController::presetEdited()
{
    save();
    notify();
    requestApply();
}

void ModeController::setModeMap(int mode, const Selection &sel)
{
    if (mode < Silent || mode > Turbo || m_modeMap[mode] == sel)
        return;
    if (!compatible(sel)) {
        emit errorOccurred(tr("Own power limits need a fan curve. Choose a fan preset other than Automatic first."));
        notify();
        return;
    }
    const bool active = currentMode() == mode;
    m_modeMap[mode] = sel;
    if (active) {
        m_modeHint = mode;
        m_sel = sel;
    }
    presetEdited();
}

void ModeController::setModeFan(int mode, const QString &fanId)
{
    if (mode >= Silent && mode <= Turbo)
        setModeMap(mode, {fanId, m_modeMap[mode].powerId});
}

void ModeController::setModePower(int mode, const QString &powerId)
{
    if (mode >= Silent && mode <= Turbo)
        setModeMap(mode, {m_modeMap[mode].fanId, powerId});
}

void ModeController::editFanCurve(const QString &id, int fan, const QVariantList &points)
{
    FanPreset *preset = findFan(id);
    if (!preset)
        return;
    (fan == AsusdClient::FanGpu ? preset->curves.gpu : preset->curves.cpu) = normalizedCurve(points);
    preset->curves.enabled = true;
    presetEdited();
}

void ModeController::setPowerProfile(const QString &id, int profile)
{
    PowerPreset *preset = findPower(id);
    if (!preset || id == CUSTOM || builtinMode(id) >= 0 || profile < Silent || profile > Turbo)
        return;
    preset->profile = profile;
    presetEdited();
}

void ModeController::setLimit(const QString &id, bool battery, const QString &attribute, int value)
{
    PowerPreset *preset = findPower(id);
    const auto &ranges = m_ranges[battery];
    if (!preset || !ranges.value(attribute).adjustable())
        return;

    const PowerPreset previous = *preset;
    Limits &limits = preset->limits(battery);
    if (limits.isEmpty()) {
        for (auto it = ranges.cbegin(); it != ranges.cend(); ++it) {
            if (it.value().adjustable())
                limits[it.key()] = it.value().max;
        }
    }
    limits[attribute] = clampedTo(ranges, attribute, value);

    // Push the neighbours along so sustained <= boost <= peak
    const int count = std::size(CPU_LIMITS);
    for (int i = 0; i < count; ++i) {
        if (attribute != QLatin1String(CPU_LIMITS[i].attribute))
            continue;
        for (int j = i + 1; j < count; ++j) {
            const QString a = CPU_LIMITS[j].attribute;
            if (limits.contains(a))
                limits[a] = clampedTo(ranges, a, qMax(limits[a], limits[attribute]));
        }
        for (int j = 0; j < i; ++j) {
            const QString a = CPU_LIMITS[j].attribute;
            if (limits.contains(a))
                limits[a] = clampedTo(ranges, a, qMin(limits[a], limits[attribute]));
        }
    }

    if (!allCompatible()) {
        *preset = previous;
        emit errorOccurred(tr("A mode uses this preset with Automatic fans. Own power limits need a fan curve."));
        notify();
        return;
    }
    presetEdited();
}

void ModeController::setLimitsEnabled(const QString &id, bool battery, bool enabled)
{
    PowerPreset *preset = findPower(id);
    if (!preset || enabled != preset->limits(battery).isEmpty())
        return;
    if (enabled) {
        // Start with the highest values: nothing gets slower by the switch alone
        const auto &ranges = m_ranges[battery];
        for (auto it = ranges.cbegin(); it != ranges.cend(); ++it) {
            if (it.value().adjustable()) {
                setLimit(id, battery, it.key(), it.value().max);
                return;
            }
        }
        notify();
        return;
    }
    preset->limits(battery).clear();
    presetEdited();
}

QString ModeController::checkedName(const QString &rawName, const QVariantList &existing)
{
    const QString name = rawName.simplified().left(24);
    if (name.isEmpty() || !m_synced)
        return QString();
    QStringList taken{tr("Custom"), tr("Automatic")};
    for (const QVariant &p : existing)
        taken << p.toMap().value("name").toString();
    if (taken.contains(name, Qt::CaseInsensitive)) {
        emit errorOccurred(tr("There already is a preset with this name"));
        return QString();
    }
    return name;
}

QString ModeController::createFanPreset(const QString &rawName, const QString &sourceId)
{
    const QString name = checkedName(rawName, fanPresets());
    if (name.isEmpty())
        return QString();
    FanPreset p{newId(), name, curvesFor(sourceId, qMax(0, builtinMode(sourceId)))};
    p.curves.enabled = true;
    m_fanPresets << p;
    presetEdited();
    return p.id;
}

QString ModeController::createPowerPreset(const QString &rawName, const QString &sourceId)
{
    const QString name = checkedName(rawName, powerPresets());
    if (name.isEmpty())
        return QString();
    PowerPreset p = power(sourceId);
    p.id = newId();
    p.name = name;
    m_powerPresets << p;
    presetEdited();
    return p.id;
}

void ModeController::deleteFanPreset(const QString &id)
{
    const FanPreset *preset = findFan(id);
    if (!preset || id == CUSTOM || builtinMode(id) >= 0)
        return;

    const int active = currentMode();
    for (int mode : {Silent, Balanced, Turbo}) {
        if (m_modeMap[mode].fanId == id)
            m_modeMap[mode].fanId = builtinId(mode);
    }
    if (active != Custom)
        m_sel = m_modeMap[active];
    if (m_sel.fanId == id || m_lastCustom.fanId == id) {
        // Keep running with the same values, just without the name
        m_customFan.curves = preset->curves;
        if (m_sel.fanId == id) m_sel.fanId = CUSTOM;
        if (m_lastCustom.fanId == id) m_lastCustom.fanId = CUSTOM;
    }
    m_fanPresets.removeIf([&id](const FanPreset &p) { return p.id == id; });
    presetEdited();
}

void ModeController::deletePowerPreset(const QString &id)
{
    const PowerPreset *preset = findPower(id);
    if (!preset || id == CUSTOM || builtinMode(id) >= 0)
        return;

    const int active = currentMode();
    for (int mode : {Silent, Balanced, Turbo}) {
        if (m_modeMap[mode].powerId == id) {
            m_modeMap[mode].powerId = builtinId(mode);
            if (!compatible(m_modeMap[mode]))
                m_modeMap[mode].fanId = builtinId(mode);
        }
    }
    if (active != Custom)
        m_sel = m_modeMap[active];
    if (m_sel.powerId == id || m_lastCustom.powerId == id) {
        m_customPower = *preset;
        m_customPower.id = CUSTOM;
        m_customPower.name.clear();
        if (m_sel.powerId == id) m_sel.powerId = CUSTOM;
        if (m_lastCustom.powerId == id) m_lastCustom.powerId = CUSTOM;
    }
    m_powerPresets.removeIf([&id](const PowerPreset &p) { return p.id == id; });
    presetEdited();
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

    // The factory curve means firmware control, which rules out own limits
    FanPreset *preset = findFan(id);
    if (!preset)
        return;
    const bool wasEnabled = preset->curves.enabled;
    preset->curves.enabled = false;
    const bool allowed = allCompatible();
    preset->curves.enabled = wasEnabled;
    if (!allowed) {
        emit errorOccurred(tr("A mode uses these fans with own power limits. Turn those off first."));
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
            if (m_autoSwitch && mode != Custom) {
                m_modeHint = mode;
                m_sel = modeSelection(mode);
            }
            else if (m_autoSwitch && m_hasLastCustom)
                m_sel = m_lastCustom;
            else if (m_hwProfile != power(m_sel.powerId).profile)   // switched by asusd itself
                m_sel = selectionOfProfile(m_hwProfile);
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
                if (ok) {
                    m_limits[attribute] = limit;
                    m_ranges[m_onBattery][attribute] = limit;
                }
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
        m_modeHint = qMax(0, modeOfProfile(m_hwProfile));
        m_sel = selectionOfProfile(m_hwProfile);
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
        QStringList candidates{slotFan(m_hwProfile), builtinId(m_hwProfile)};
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
        } else {
            QString match;
            for (const PowerPreset &p : std::as_const(m_powerPresets)) {
                if (match.isEmpty() && p.profile == m_hwProfile && limitsMatch(p.limits(m_onBattery)))
                    match = p.id;
            }
            if (match.isEmpty()) {
                PowerPreset p = power(m_sel.powerId);
                p.id = CUSTOM;
                p.name.clear();
                p.profile = m_hwProfile;
                p.limits(m_onBattery).clear();
                for (auto it = m_limits.cbegin(); m_tuningEnabled && it != m_limits.cend(); ++it) {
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
            if (!m_fansAvailable || other == profile || slotMatches(slotFan(other), other)) {
                d(true);
                return;
            }
            const FanCurveSet curves = curvesFor(slotFan(other), other);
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
    ++m_revision;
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
    for (const PowerPreset &p : m_powerPresets) powers << powerJson(p);

    QJsonArray modes, ranges;
    for (const Selection &sel : m_modeMap)
        modes << QJsonObject{{"fan", sel.fanId}, {"power", sel.powerId}};
    for (const auto &source : m_ranges) {
        QJsonObject r;
        for (auto it = source.cbegin(); it != source.cend(); ++it)
            r[it.key()] = QJsonArray{it.value().min, it.value().max};
        ranges << r;
    }

    QJsonObject o{
        {"version", 2}, {"modes", modes}, {"mode", m_modeHint}, {"ranges", ranges},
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
    for (const QJsonValue &v : o["powerPresets"].toArray()) {
        PowerPreset p = powerFrom(v.toObject());
        const int mode = builtinMode(p.id);
        if (mode >= 0) {
            p.profile = mode;
            m_powerPresets[mode] = p;
        } else {
            m_powerPresets << p;
        }
    }
    const QJsonArray modes = o["modes"].toArray();
    for (int mode : {Silent, Balanced, Turbo}) {
        const QJsonObject m = modes.at(mode).toObject();
        const Selection sel{m["fan"].toString(), m["power"].toString()};
        if ((findFan(sel.fanId) || sel.fanId == FIRMWARE) && findPower(sel.powerId))
            m_modeMap[mode] = sel;
    }
    m_modeHint = qBound(int(Silent), o["mode"].toInt(Balanced), int(Turbo));
    for (int source : {0, 1}) {
        const QJsonObject r = o["ranges"].toArray().at(source).toObject();
        for (auto it = r.begin(); it != r.end(); ++it) {
            const QJsonArray a = it.value().toArray();
            m_ranges[source][it.key()] = PowerLimit{a.at(1).toInt(), a.at(0).toInt(), a.at(1).toInt()};
        }
    }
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
