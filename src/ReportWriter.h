#pragma once

#include <QString>

#include "PageScenario.h"

namespace report {

bool writeJson(const QString &path, const scenario::RunReport &rep);
bool writeMarkdown(const QString &path, const scenario::RunReport &rep);
QString buildMarkdown(const scenario::RunReport &rep);

} // namespace report
