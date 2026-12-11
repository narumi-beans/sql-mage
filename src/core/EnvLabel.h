#pragma once

#include <QString>
#include <QStringView>
#include <array>
#include <optional>

enum class EnvLabel { Local, Development, Staging, Production };

struct ChipColors {
    const char *background;
    const char *text;
    const char *border;
};

// One row per label. Every widget that shows a label (tree chip, S3 buttons,
// status bar) reads this table instead of branching on the enum.
struct EnvLabelInfo {
    EnvLabel label;
    const char *key;      // persisted value and QSS property value
    const char *display;  // "Local"
    ChipColors dark;
    ChipColors light;
};

const std::array<EnvLabelInfo, 4> &envLabels();
const EnvLabelInfo &envLabelInfo(EnvLabel label);
std::optional<EnvLabel> envLabelFromKey(QStringView key);
