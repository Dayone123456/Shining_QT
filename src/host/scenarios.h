#pragma once

#include <QString>
#include <QStringList>

#include "test_report.h"

namespace uitest {

/// 测试场景执行器
class ScenarioRunner
{
public:
    struct Context
    {
        QString pluginDir;
        int     iterations = 20;
        bool    verbose    = false;
    };

    /// 所有可用场景名
    static QStringList scenarioNames();

    /// 执行单个场景
    static ScenarioResult run(const QString& name, const Context& ctx);
};

} // namespace uitest
