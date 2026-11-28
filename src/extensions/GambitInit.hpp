#pragma once

// Which init file Gambit sessions load (plan/gambit-scheme.md, phase 4 "Init file").
//
// Default: init.scm in QStandardPaths::AppConfigLocation. The app sets organization and
// application name to "Zinc" (src/main.cpp), so on Linux that is ~/.config/Zinc/Zinc/init.scm
// (verified by tests/extensions/test_gambit_init.cpp: Qt appends <org>/<app> to the generic
// config folder when both names are set). ZINC_GAMBIT_INIT replaces the path; ZINC_GAMBIT_NO_INIT=1
// disables init (empty path). The file need not exist: the helper treats a missing file as
// success with no output.

#include <QString>

namespace zinc::extensions {

// Pure resolution. `envInit` and `envNoInit` are the variables' values (empty when unset),
// `appConfigDir` is the application config folder (empty when unknown).
QString resolveGambitInitPath(const QString& envInit, const QString& envNoInit,
                              const QString& appConfigDir);

// resolveGambitInitPath() with the process environment and QStandardPaths.
QString gambitInitPath();

}  // namespace zinc::extensions
