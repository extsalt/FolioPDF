#pragma once

#include <QColor>
#include <QString>
#include <QWidget>

namespace folio::ui {

struct ThemeColors {
    bool   isDark = true;
    QColor windowBg;
    QColor sidebarBg;
    QColor cardBg;
    QColor cardHoverBg;
    QColor cardSelectedBg;
    QColor inputBg;
    QColor border;
    QColor borderStrong;
    QColor accent;
    QColor accentSoft;
    QColor textPrimary;
    QColor textSecondary;
    QColor textMuted;
    QColor starGold;
    QColor badgeBg;
    QColor badgeText;
    QColor progressTrack;
};

const ThemeColors& currentTheme();
void setDarkTheme(bool dark);
QString buildAppStyleSheet(const ThemeColors& t);
void applyNativeTitleBarTheme(QWidget* window, bool dark);

QString formatFileSize(uint64_t bytes);
QString formatTimestamp(int64_t unixUtc);

} // namespace folio::ui
