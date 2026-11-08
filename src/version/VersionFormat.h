#pragma once

namespace ayotbi::version::detail {

inline constexpr auto attributes = "assets/*.wav filter=lfs diff=lfs merge=lfs -text\nplugin-states/*.bin filter=lfs diff=lfs merge=lfs -text\nproject.json text eol=lf\n";
inline constexpr auto ignores = "/.local/\n/assets/*\n/plugin-states/*\n/exports/\n.DS_Store\n";

}
