#pragma once

#include <QString>
#include <QVector>

namespace uitest {

/// 单项检查结果
struct Check
{
    QString name;
    bool    passed = false;
    QString detail;
};

/// 单个场景的结果
struct ScenarioResult
{
    QString        name;
    QString        title;
    bool           passed = false;
    qint64         durationMs = 0;
    QVector<Check> checks;
    QString        summary;
};

/// 测试汇总报告
class TestReport
{
public:
    void add(const ScenarioResult& result);

    bool allPassed() const;
    int  totalChecks() const;
    int  failedChecks() const;

    const QVector<ScenarioResult>& results() const { return m_results; }

    bool writeJson(const QString& path) const;
    bool writeMarkdown(const QString& path) const;

    void printToConsole() const;

private:
    QVector<ScenarioResult> m_results;
};

} // namespace uitest
