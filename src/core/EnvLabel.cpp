#include "core/EnvLabel.h"

const std::array<EnvLabelInfo, 4> &envLabels()
{
    static const std::array<EnvLabelInfo, 4> table = {{
        {EnvLabel::Local, "local", "Local",
         {"#1f3a27", "#8fd6a2", "#2f5c3c"}, {"#e6f4ea", "#1e6b35", "#9fd0ad"}},
        {EnvLabel::Development, "development", "Development",
         {"#173b39", "#7fd8cf", "#265e5a"}, {"#e3f4f2", "#11625b", "#93cfc8"}},
        {EnvLabel::Staging, "staging", "Staging",
         {"#1c3150", "#9cc2ff", "#2d4b78"}, {"#e6eefb", "#1d4f96", "#a5c0ea"}},
        {EnvLabel::Production, "production", "Production",
         {"#4a1f1f", "#ffa49e", "#733030"}, {"#fdeceb", "#a3221b", "#eeaaa5"}},
    }};
    return table;
}

const EnvLabelInfo &envLabelInfo(EnvLabel label)
{
    return envLabels()[static_cast<size_t>(label)];
}

std::optional<EnvLabel> envLabelFromKey(QStringView key)
{
    for (const auto &info : envLabels())
        if (key == QLatin1String(info.key))
            return info.label;
    return std::nullopt;
}
