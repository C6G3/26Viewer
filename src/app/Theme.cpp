#include "Theme.hpp"

#include <QApplication>
#include <QFontDatabase>
#include <QSettings>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleHints>

namespace viewer::app {

namespace {

constexpr auto kSettingsKey = "appearance/theme";

} // namespace

QFont monospaceFont()
{
    static const QFont font = [] {
        QFont found = QFontDatabase::systemFont(QFontDatabase::FixedFont);
        for (const char* family : {"Cascadia Mono", "Consolas"})
            if (QFontDatabase::hasFamily(QLatin1String(family))) {
                found.setFamily(QLatin1String(family));
                break;
            }
        found.setStyleHint(QFont::Monospace);
        return found;
    }();
    return font;
}

ThemeManager::ThemeManager(QObject* parent) : QObject(parent)
{
    const QString saved = QSettings().value(kSettingsKey, "system").toString();
    m_mode = saved == "light" ? Mode::Light : saved == "dark" ? Mode::Dark : Mode::System;

    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this] { emit appearanceChanged(isDark()); });
    apply();
}

bool ThemeManager::isDark() const
{
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
}

void ThemeManager::setMode(Mode mode, bool persist)
{
    if (mode == m_mode)
        return;
    m_mode = mode;
    if (persist)
        QSettings().setValue(kSettingsKey, mode == Mode::Light ? "light" : mode == Mode::Dark ? "dark" : "system");
    apply();
}

void ThemeManager::apply()
{
    auto* hints = QGuiApplication::styleHints();
    switch (m_mode) {
    case Mode::System: hints->unsetColorScheme(); break;
    case Mode::Light: hints->setColorScheme(Qt::ColorScheme::Light); break;
    case Mode::Dark: hints->setColorScheme(Qt::ColorScheme::Dark); break;
    }

    // The legacy "windowsvista" style (Windows 10) has no dark palette; Fusion
    // does. Windows 11 uses the "windows11" style which handles both.
    if (auto* app = qobject_cast<QApplication*>(QCoreApplication::instance())) {
        const QString current = app->style()->name().toLower();
        if (isDark() && current == "windowsvista")
            app->setStyle(QStyleFactory::create("Fusion"));
    }
    emit appearanceChanged(isDark());
}

} // namespace viewer::app
