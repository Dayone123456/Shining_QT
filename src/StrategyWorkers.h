#pragma once

#include <QStringList>
#include "PageScenario.h"

int runStrategyWorkers(QStringList arguments, const QString &jsonPath, const QString &markdownPath, bool controlOnly, scenario::PageKind kind, int timeoutMs);
