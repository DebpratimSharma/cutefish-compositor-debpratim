// Copyright 2026 Reion Wong <reionwong@gmail.com>
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "shell/menubar/menu_bar.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iterator>

#include "base/locale.h"
#include "base/logging.h"
#include "base/settings.h"
#include "cutefish/powerprofiles/power_profiles.h"
#include "cutefish/upower/battery_status.h"
#include "shell/common/file_thread.h"
#include "shell/menubar/clock_format.h"

namespace cutefish::shell {

namespace dbus = base::dbus;

static const base::LogCategory cfMenuBar("cutefish.shell.menubar");

static const char *const kControlKeys[] = {"MenuBar/ShowWiFi", "MenuBar/ShowBattery", "MenuBar/ShowSound",
                                           "MenuBar/ShowBluetooth"};
static constexpr bool kControlDefaults[] = {true, true, true, false};
static const char *const kBackgroundKey = "MenuBar/ShowBackground";
static const char *const kDesktopGradientKey = "MenuBar/DesktopGradient";
static const char *const kControlCenterStyleKey = "ControlCenter/Style";
static const char *const kControlCenterControlsKey = "ControlCenter/Controls";
static const char *const kControlCenterShapesKey = "ControlCenter/Shapes";
static const char *const kGlassStyleKey = "Glass/Style";
static const char *const kGlassBlurKey = "Glass/Blur";

namespace {

const std::vector<std::string> &knownControlIds()
{
    static const std::vector<std::string> kIds = {
            "wifi",          "media",      "ethernet",   "bluetooth",   "dark_mode",  "do_not_disturb",
            "camera",        "microphone", "screenshot", "screen_record", "brightness", "sound",
    };
    return kIds;
}

std::vector<std::string> sanitizeControls(const std::vector<std::string> &input)
{
    const std::vector<std::string> &known = knownControlIds();
    std::vector<std::string> result;
    for (const std::string &id : input) {
        if (std::find(known.begin(), known.end(), id) != known.end()
            && std::find(result.begin(), result.end(), id) == result.end()) {
            result.push_back(id);
        }
    }
    return result;
}

std::vector<std::string> splitControls(const std::string &raw)
{
    std::vector<std::string> parsed;
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t comma = raw.find(',', start);
        const std::string token = raw.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!token.empty())
            parsed.push_back(token);
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return sanitizeControls(parsed);
}

std::string joinControls(const std::vector<std::string> &controls)
{
    std::string out;
    for (size_t i = 0; i < controls.size(); ++i) {
        if (i > 0)
            out += ',';
        out += controls[i];
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> parseShapes(const std::string &raw)
{
    const std::vector<std::string> &known = knownControlIds();
    std::vector<std::pair<std::string, std::string>> result;
    size_t start = 0;
    while (start < raw.size()) {
        const size_t comma = raw.find(',', start);
        const std::string token = raw.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        const size_t colon = token.find(':');
        if (colon != std::string::npos) {
            const std::string id = token.substr(0, colon);
            const std::string shape = token.substr(colon + 1);
            if (std::find(known.begin(), known.end(), id) != known.end() && (shape == "circle" || shape == "pill")) {
                std::erase_if(result, [&id](const auto &pair) { return pair.first == id; });
                result.emplace_back(id, shape);
            }
        }
        if (comma == std::string::npos)
            break;
        start = comma + 1;
    }
    return result;
}

std::string serializeShapes(const std::vector<std::pair<std::string, std::string>> &shapes)
{
    std::string out;
    for (size_t i = 0; i < shapes.size(); ++i) {
        if (i > 0)
            out += ',';
        out += shapes[i].first + ":" + shapes[i].second;
    }
    return out;
}

struct LoadedSettings
{
    std::array<bool, std::size(kControlDefaults)> shown {};
    bool background = false;
    bool desktopGradient = false;
    MenuBar::ControlCenterStyle controlCenterStyle = MenuBar::ControlCenterStyle::MacOS;
    MenuBar::GlassStyle glassStyle = MenuBar::GlassStyle::Native;
    double glassBlur = 0.5;
    std::optional<std::vector<std::string>> controlCenterControls;
    std::vector<std::pair<std::string, std::string>> controlCenterShapes;
};

} // namespace

MenuBar::MenuBar(dbus::Connection *sessionBus, dbus::Connection *systemBus, TaskManager *tasks,
                 std::string settingsPath)
    : m_bus(sessionBus)
    , m_settingsPath(std::move(settingsPath))
    , m_watcher(sessionBus)
    , m_tray(m_watcher, sessionBus, tasks)
    , m_registrar(sessionBus)
    , m_gtkSettings(sessionBus)
    , m_mpris(sessionBus)
    , m_battery(std::make_unique<Battery>(std::make_shared<upower::BatteryStatus>(sessionBus, systemBus),
                                          m_settingsPath))
    , m_brightness(sessionBus)
    , m_powerProfiles(std::make_unique<powerprofiles::PowerProfiles>(systemBus))
    , m_powerActions(sessionBus)
{
    m_battery->followService(sessionBus, [sessionBus, systemBus] {
        return std::make_shared<upower::BatteryStatus>(sessionBus, systemBus);
    });
    m_timeFormat = clock_format::pattern(m_timeLocale, m_twentyFourTime);

    if (m_bus) {
        dbus::MatchRule rule;
        rule.sender = "org.cutefish.Services";
        rule.path = "/org/cutefish/Services/Language";
        rule.interface = "org.cutefish.Services.Language";
        rule.member = "languageChanged";
        m_languageChanged = m_bus->subscribe(rule, [this](const dbus::Message &) { reloadLanguage(); });
    }
    reloadLanguage();

    m_controlsLoad = runOnFileThread(
            [path = m_settingsPath] {
                const base::Settings settings(path);
                LoadedSettings loaded;
                for (int i = 0; i < kControlCount; ++i)
                    loaded.shown[i] = settings.boolValue(kControlKeys[i], kControlDefaults[i]);
                loaded.background = settings.boolValue(kBackgroundKey, false);
                loaded.desktopGradient = settings.boolValue(kDesktopGradientKey, false);
                loaded.controlCenterStyle =
                        controlCenterStyleFromName(settings.stringValue(kControlCenterStyleKey, "macos"))
                                .value_or(ControlCenterStyle::MacOS);
                loaded.glassStyle =
                        glassStyleFromName(settings.stringValue(kGlassStyleKey, "native"))
                                .value_or(GlassStyle::Native);
                const double rawBlur = settings.doubleValue(kGlassBlurKey, 0.5);
                loaded.glassBlur = std::clamp(std::isfinite(rawBlur) ? rawBlur : 0.5, 0.0, 1.0);
                const std::string sentinel = "__unset__";
                const std::string storedControls = settings.stringValue(kControlCenterControlsKey, sentinel);
                if (storedControls != sentinel)
                    loaded.controlCenterControls = splitControls(storedControls);
                loaded.controlCenterShapes = parseShapes(settings.stringValue(kControlCenterShapesKey, ""));
                return loaded;
            },
            [this](LoadedSettings loaded) {
                bool changed = false;
                for (int i = 0; i < kControlCount; ++i) {
                    if (m_controlSet[i] || loaded.shown[i] == m_controlShown[i])
                        continue;
                    m_controlShown[i] = loaded.shown[i];
                    changed = true;
                }
                if (changed)
                    controlsChanged();
                if (!m_backgroundSet && loaded.background != m_backgroundShown) {
                    m_backgroundShown = loaded.background;
                    backgroundChanged();
                }
                if (!m_desktopGradientSet && loaded.desktopGradient != m_desktopGradient) {
                    m_desktopGradient = loaded.desktopGradient;
                    desktopGradientChanged();
                }
                if (!m_controlCenterStyleSet && loaded.controlCenterStyle != m_controlCenterStyle) {
                    m_controlCenterStyle = loaded.controlCenterStyle;
                    controlCenterStyleChanged();
                }
                if (!m_glassStyleSet && loaded.glassStyle != m_glassStyle) {
                    m_glassStyle = loaded.glassStyle;
                    glassStyleChanged();
                }
                if (!m_glassBlurSet && loaded.glassBlur != m_glassBlur) {
                    m_glassBlur = loaded.glassBlur;
                    glassBlurChanged();
                }
                bool controlCenterChanged = false;
                if (!m_controlCenterControlsSet && loaded.controlCenterControls
                    && *loaded.controlCenterControls != m_controlCenterControls) {
                    m_controlCenterControls = *loaded.controlCenterControls;
                    controlCenterChanged = true;
                }
                if (!m_controlCenterShapesSet && loaded.controlCenterShapes != m_controlCenterShapes) {
                    m_controlCenterShapes = std::move(loaded.controlCenterShapes);
                    controlCenterChanged = true;
                }
                if (controlCenterChanged)
                    controlCenterControlsChanged();
            });
}

MenuBar::~MenuBar()
{
    if (m_object && m_bus)
        m_bus->releaseName("org.cutefish.MenuBar");
}

bool MenuBar::registerServices()
{
    if (!m_object) {
        if (!m_bus)
            return false;
        auto object = std::make_unique<dbus::Object>(m_bus, "/MenuBar", "org.cutefish.MenuBar");
        object->addMethod("setBatteryPercentage", [this](bool enabled) { m_battery->setShowPercentage(enabled); },
                          dbus::ArgumentNames{{"batteryPercentage"}, {}});
        object->addMethod(
                "setControlShown",
                [this](const std::string &name, bool shown) {
                    if (const std::optional<Control> control = controlFromName(name))
                        setControlShown(*control, shown);
                },
                dbus::ArgumentNames{{"control", "shown"}, {}});
        object->addMethod("setBackgroundShown", [this](bool shown) { setBackgroundShown(shown); },
                          dbus::ArgumentNames{{"shown"}, {}});
        object->addMethod("setDesktopGradient", [this](bool enabled) { setDesktopGradient(enabled); },
                          dbus::ArgumentNames{{"enabled"}, {}});
        object->addMethod("setControlCenterStyle", [this](const std::string &style) { setControlCenterStyleName(style); },
                          dbus::ArgumentNames{{"style"}, {}});
        object->addMethod("setGlassStyle", [this](const std::string &style) { setGlassStyleName(style); },
                          dbus::ArgumentNames{{"style"}, {}});
        object->addMethod("setGlassBlur", [this](double blur) { setGlassBlur(blur); },
                          dbus::ArgumentNames{{"blur"}, {}});
        object->addMethod("mediaPlayPause", [this] {
            if (auto *player = m_mpris.current())
                player->playPause();
        });
        object->addMethod("mediaPause", [this] {
            if (auto *player = m_mpris.current())
                player->pause();
        });
        object->addMethod("mediaPrevious", [this] {
            if (auto *player = m_mpris.current())
                player->previous();
        });
        object->addMethod("mediaNext", [this] {
            if (auto *player = m_mpris.current())
                player->next();
        });
        object->addMethod("mediaStop", [this] {
            if (auto *player = m_mpris.current())
                player->stop();
        });
        object->addMethod("requestLogout", [this] { m_powerActions.request(PowerActions::Logout); });
        object->addMethod("requestReboot", [this] { m_powerActions.request(PowerActions::Reboot); });
        object->addMethod("requestShutdown", [this] { m_powerActions.request(PowerActions::Shutdown); });
        if (!object->publish() || !m_bus->requestName("org.cutefish.MenuBar", dbus::Connection::DoNotQueue)) {
            CF_WARNING(cfMenuBar) << "Cannot own org.cutefish.MenuBar";
            return false;
        }
        m_object = std::move(object);
    }
    const bool watcher = m_watcher.registerService();
    const bool registrar = m_registrar.registerService();
    const bool gtkSettings = m_gtkSettings.registerService();
    return watcher && registrar && gtkSettings;
}

bool MenuBar::isControlShown(Control control) const
{
    return m_controlShown[int(control)];
}

void MenuBar::setControlShown(Control control, bool shown)
{
    const int index = int(control);
    m_controlSet[index] = true;
    if (shown == m_controlShown[index])
        return;
    m_controlShown[index] = shown;
    writeSettings(m_settingsPath, [key = kControlKeys[index], shown](base::Settings &settings) {
        settings.setValue(key, shown);
    });
    controlsChanged();
}

void MenuBar::setBackgroundShown(bool shown)
{
    m_backgroundSet = true;
    if (shown == m_backgroundShown)
        return;
    m_backgroundShown = shown;
    writeSettings(m_settingsPath, [shown](base::Settings &settings) { settings.setValue(kBackgroundKey, shown); });
    backgroundChanged();
}

void MenuBar::setDesktopGradient(bool enabled)
{
    m_desktopGradientSet = true;
    if (enabled == m_desktopGradient)
        return;
    m_desktopGradient = enabled;
    writeSettings(m_settingsPath,
                  [enabled](base::Settings &settings) { settings.setValue(kDesktopGradientKey, enabled); });
    desktopGradientChanged();
}

void MenuBar::setControlCenterStyle(ControlCenterStyle style)
{
    m_controlCenterStyleSet = true;
    if (style == m_controlCenterStyle)
        return;
    m_controlCenterStyle = style;
    const std::string value = controlCenterStyleName(style);
    writeSettings(m_settingsPath,
                  [value](base::Settings &settings) { settings.setValue(kControlCenterStyleKey, value); });
    controlCenterStyleChanged();
}

void MenuBar::setControlCenterStyleName(const std::string &name)
{
    if (const std::optional<ControlCenterStyle> style = controlCenterStyleFromName(name))
        setControlCenterStyle(*style);
}

std::optional<MenuBar::ControlCenterStyle> MenuBar::controlCenterStyleFromName(const std::string &name)
{
    if (name == "macos" || name == "separate")
        return ControlCenterStyle::MacOS;
    if (name == "cutefish" || name == "stock" || name == "grouped")
        return ControlCenterStyle::Cutefish;
    return std::nullopt;
}

const char *MenuBar::controlCenterStyleName(ControlCenterStyle style)
{
    return style == ControlCenterStyle::Cutefish ? "cutefish" : "macos";
}

void MenuBar::setGlassStyle(GlassStyle style)
{
    m_glassStyleSet = true;
    if (style == m_glassStyle)
        return;
    m_glassStyle = style;
    const std::string value = glassStyleName(style);
    writeSettings(m_settingsPath, [value](base::Settings &settings) { settings.setValue(kGlassStyleKey, value); });
    glassStyleChanged();
}

void MenuBar::setGlassStyleName(const std::string &name)
{
    if (const std::optional<GlassStyle> style = glassStyleFromName(name))
        setGlassStyle(*style);
}

std::optional<MenuBar::GlassStyle> MenuBar::glassStyleFromName(const std::string &name)
{
    if (name == "native" || name == "cutefish" || name == "stock")
        return GlassStyle::Native;
    if (name == "macos" || name == "unified")
        return GlassStyle::MacOS;
    return std::nullopt;
}

const char *MenuBar::glassStyleName(GlassStyle style)
{
    return style == GlassStyle::MacOS ? "macos" : "native";
}

void MenuBar::setGlassBlur(double blur)
{
    m_glassBlurSet = true;
    const double clamped = std::clamp(std::isfinite(blur) ? blur : 0.5, 0.0, 1.0);
    if (clamped == m_glassBlur)
        return;
    m_glassBlur = clamped;
    writeSettings(m_settingsPath, [clamped](base::Settings &settings) { settings.setValue(kGlassBlurKey, clamped); });
    glassBlurChanged();
}

const std::vector<std::string> &MenuBar::defaultControlCenterControls()
{
    return knownControlIds();
}

void MenuBar::setControlCenterControls(std::vector<std::string> controls)
{
    m_controlCenterControlsSet = true;
    controls = sanitizeControls(controls);
    if (controls == m_controlCenterControls)
        return;
    m_controlCenterControls = std::move(controls);
    const std::string joined = joinControls(m_controlCenterControls);
    writeSettings(m_settingsPath,
                  [joined](base::Settings &settings) { settings.setValue(kControlCenterControlsKey, joined); });
    controlCenterControlsChanged();
}

std::string MenuBar::controlCenterShape(const std::string &id) const
{
    for (const auto &[key, shape] : m_controlCenterShapes) {
        if (key == id)
            return shape;
    }
    return {};
}

void MenuBar::setControlCenterShape(const std::string &id, const std::string &shape)
{
    m_controlCenterShapesSet = true;
    const std::vector<std::string> &known = knownControlIds();
    if (std::find(known.begin(), known.end(), id) == known.end())
        return;
    if (!shape.empty() && shape != "circle" && shape != "pill")
        return;
    if (controlCenterShape(id) == shape)
        return;
    std::erase_if(m_controlCenterShapes, [&id](const auto &pair) { return pair.first == id; });
    if (!shape.empty())
        m_controlCenterShapes.emplace_back(id, shape);
    const std::string serialized = serializeShapes(m_controlCenterShapes);
    writeSettings(m_settingsPath,
                  [serialized](base::Settings &settings) { settings.setValue(kControlCenterShapesKey, serialized); });
    controlCenterControlsChanged();
}

std::optional<MenuBar::Control> MenuBar::controlFromName(const std::string &name)
{
    if (name == "wifi")
        return Control::WiFi;
    if (name == "battery")
        return Control::Battery;
    if (name == "sound")
        return Control::Sound;
    if (name == "bluetooth")
        return Control::Bluetooth;
    return std::nullopt;
}

namespace {

struct ClockLocale
{
    std::string name;
    bool twentyFourHour = false;
};

} // namespace

void MenuBar::reloadLanguage()
{
    const std::string services = (std::filesystem::path(m_settingsPath).parent_path() / "services.conf").string();
    m_language = runOnFileThread(
            [services] {
                std::string language = base::Settings(services).stringValue("Language/language");
                if (language.empty())
                    language = base::Locale::systemLanguage();
                base::RegionalPreferences preferences = base::RegionalPreferences::read(services);
                if (preferences.region.empty())
                    preferences.region = base::Locale::systemRegion();
                const base::Locale locale = base::Locale::regional(language, preferences);
                return ClockLocale {locale.formatsId(), locale.usesTwentyFourHourTime()};
            },
            [this](ClockLocale clock) {
                if (clock.name == m_timeLocale && clock.twentyFourHour == m_twentyFourTime)
                    return;
                m_timeLocale = clock.name;
                m_twentyFourTime = clock.twentyFourHour;
                updateTimeFormat();
            });
}

void MenuBar::updateTimeFormat()
{
    m_timeFormat = clock_format::pattern(m_timeLocale, m_twentyFourTime);
    timeFormatChanged();
}

} // namespace cutefish::shell
