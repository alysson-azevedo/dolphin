/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panels/ai/aiagentrunner.h"
#include "panels/ai/aiagentadapter.h"
#include "panels/ai/aiagenttypes.h"
#include "testenvironment.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

namespace
{

QString createTempFile(const QString &baseDir, const QString &relativePath, const QByteArray &content = "test")
{
    const QString fullPath = QDir(baseDir).filePath(relativePath);
    QDir().mkpath(QFileInfo(fullPath).path());
    QFile f(fullPath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(content);
        f.close();
    }
    return QFileInfo(fullPath).canonicalFilePath();
}

class MockScriptAdapter : public AiAgentAdapter
{
public:
    MockScriptAdapter(QString program, QStringList fixedArgs, bool resumeSupported = true)
        : m_program(std::move(program))
        , m_fixedArgs(std::move(fixedArgs))
        , m_resumeSupported(resumeSupported)
    {
    }

    QString id() const override
    {
        return QStringLiteral("mock");
    }

    QString displayName() const override
    {
        return QStringLiteral("Mock Agent");
    }

    QString executableName() const override
    {
        return m_program;
    }

    bool supportsStreaming() const override
    {
        return true;
    }

    bool supportsSessionResume() const override
    {
        return m_resumeSupported;
    }

    bool supportsJsonSchema() const override
    {
        return true;
    }

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override
    {
        lastRequest = request;
        AiAgentInvocation inv;
        inv.program = m_program;
        inv.arguments = m_fixedArgs;
        inv.stdinData = stdinData;
        return inv;
    }

    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override
    {
        const QByteArray trimmed = line.trimmed();
        if (trimmed.isEmpty()) {
            return std::nullopt;
        }

        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            return std::nullopt;
        }

        const QJsonObject obj = doc.object();
        const QString kind = obj.value(QLatin1String("kind")).toString();
        AiStreamEvent ev;
        ev.sessionId = obj.value(QLatin1String("session_id")).toString();

        if (kind == QLatin1String("session")) {
            ev.type = AiStreamEvent::Type::SessionId;
            return ev;
        }
        if (kind == QLatin1String("progress")) {
            ev.type = AiStreamEvent::Type::Progress;
            ev.text = obj.value(QLatin1String("text")).toString();
            return ev;
        }
        if (kind == QLatin1String("partial")) {
            ev.type = AiStreamEvent::Type::PartialText;
            ev.text = obj.value(QLatin1String("text")).toString();
            return ev;
        }
        if (kind == QLatin1String("final")) {
            ev.type = AiStreamEvent::Type::FinalResult;
            ev.text = obj.value(QLatin1String("text")).toString();
            ev.hasStructuredResult = true;
            return ev;
        }
        if (kind == QLatin1String("error")) {
            ev.type = AiStreamEvent::Type::Error;
            ev.text = obj.value(QLatin1String("text")).toString();
            return ev;
        }

        return std::nullopt;
    }

    QByteArray stdinData;
    mutable AiSearchRequest lastRequest;

private:
    QString m_program;
    QStringList m_fixedArgs;
    bool m_resumeSupported = true;
};

} // namespace

class AiAgentRunnerTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        TestEnvironment::isolate();
    }

private Q_SLOTS:
    void initTestCase();
    void testChunkedNdjsonStreamingAndResult();
    void testStdinDataAndWorkingDirectory();
    void testMultiTurnSessionContinuityAndReset();
    void testRejectOverlappingRun();
    void testCancelRunningProcess();
    void testFailureNonZeroExitAndMissingExecutable();
    void testTimeoutKillsHungProcess();
    void testUnstructuredTextFallbackAndTrailingLine();

private:
    QString m_pythonExe;
};

void AiAgentRunnerTest::initTestCase()
{
    m_pythonExe = QStandardPaths::findExecutable(QStringLiteral("python3"));
    if (m_pythonExe.isEmpty()) {
        QSKIP("python3 is required to run AiAgentRunnerTest mock agent scripts");
    }
}

void AiAgentRunnerTest::testChunkedNdjsonStreamingAndResult()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString invoicePath = createTempFile(tempDir.path(), QStringLiteral("invoice.pdf"));
    createTempFile(tempDir.path(), QStringLiteral("notes.txt"));

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_stream.py"), QByteArrayLiteral(R"(
import json, sys, time

# Emit session line fragmented across two chunks
s_line = json.dumps({"kind": "session", "session_id": "sess-abc-123"}) + "\n"
sys.stdout.write(s_line[:18])
sys.stdout.flush()
time.sleep(0.03)
sys.stdout.write(s_line[18:])
sys.stdout.flush()

# Emit progress updates fragmented across chunks
p1 = json.dumps({"kind": "progress", "text": "Scanning folder..."}) + "\n"
p2 = json.dumps({"kind": "progress", "text": "Inspecting invoice.pdf"}) + "\n"
sys.stdout.write(p1[:10])
sys.stdout.flush()
time.sleep(0.02)
sys.stdout.write(p1[10:] + p2[:12])
sys.stdout.flush()
time.sleep(0.02)
sys.stdout.write(p2[12:])
sys.stdout.flush()

# Emit partial text (should be superseded by FinalResult)
sys.stdout.write(json.dumps({"kind": "partial", "text": "draft text"}) + "\n")
sys.stdout.flush()

# Emit final structured result without trailing newline to also test EOF flush
final_payload = json.dumps({
    "summary": "Found the 2025 invoice.",
    "matches": [
        {"path": "invoice.pdf", "reason": "Matches invoice criteria"},
        {"path": "does-not-exist.pdf", "reason": "Should be filtered out"}
    ],
    "actions": []
})
sys.stdout.write(json.dumps({"kind": "final", "text": final_payload}))
sys.stdout.flush()
)"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;

    QSignalSpy startedSpy(&runner, &AiAgentRunner::started);
    QSignalSpy progressSpy(&runner, &AiAgentRunner::progressUpdated);
    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);
    QSignalSpy cancelledSpy(&runner, &AiAgentRunner::cancelled);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Find the invoice");
    req.workingDirectory = tempDir.path();
    req.recursive = true;

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(finishedSpy.wait(5000));

    QCOMPARE(startedSpy.count(), 1);
    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(cancelledSpy.count(), 0);
    QCOMPARE(finishedSpy.count(), 1);
    QVERIFY(!runner.isRunning());

    QCOMPARE(progressSpy.count(), 2);
    QCOMPARE(progressSpy.at(0).at(0).toString(), QStringLiteral("Scanning folder..."));
    QCOMPARE(progressSpy.at(1).at(0).toString(), QStringLiteral("Inspecting invoice.pdf"));

    const AiSearchResult result = finishedSpy.at(0).at(0).value<AiSearchResult>();
    QVERIFY(result.isStructured);
    QCOMPARE(result.summary, QStringLiteral("Found the 2025 invoice."));
    QCOMPARE(result.sessionId, QStringLiteral("sess-abc-123"));
    QCOMPARE(result.matches.size(), 1);
    QCOMPARE(result.matches.first().path, invoicePath);

    QCOMPARE(runner.currentSessionId(), QStringLiteral("sess-abc-123"));
    QCOMPARE(runner.conversationHistory().size(), 1);
    QCOMPARE(runner.conversationHistory().first().prompt, QStringLiteral("Find the invoice"));
    QCOMPARE(runner.conversationHistory().first().summary, QStringLiteral("Found the 2025 invoice."));
    QCOMPARE(runner.conversationHistory().first().matchCount, 1);
}

void AiAgentRunnerTest::testStdinDataAndWorkingDirectory()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_stdin.py"), QByteArrayLiteral(R"(
import json, os, sys
stdin_text = sys.stdin.read().strip()
cwd = os.path.realpath(os.getcwd())
payload = json.dumps({
    "summary": f"stdin={stdin_text}|cwd={cwd}",
    "matches": [],
    "actions": []
})
print(json.dumps({"kind": "final", "text": payload}), flush=True)
)"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    adapter.stdinData = QByteArrayLiteral("hello-from-stdin");

    AiAgentRunner runner;
    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Check stdin");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(finishedSpy.wait(5000));
    QCOMPARE(failedSpy.count(), 0);

    const AiSearchResult result = finishedSpy.at(0).at(0).value<AiSearchResult>();
    const QString expectedCwd = QFileInfo(tempDir.path()).canonicalFilePath();
    QCOMPARE(result.summary, QStringLiteral("stdin=hello-from-stdin|cwd=%1").arg(expectedCwd));
}

void AiAgentRunnerTest::testMultiTurnSessionContinuityAndReset()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString fileA = createTempFile(tempDir.path(), QStringLiteral("a.txt"));

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_multiturn.py"), QByteArrayLiteral(R"(
import json, sys
print(json.dumps({"kind": "session", "session_id": "sess-turn-42"}), flush=True)
payload = json.dumps({
    "summary": "Matched a.txt",
    "matches": [{"path": "a.txt", "reason": "relevant"}],
    "actions": []
})
print(json.dumps({"kind": "final", "text": payload}), flush=True)
)"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath}, true);
    AiAgentRunner runner;
    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);

    // Turn 1
    AiSearchRequest req1;
    req1.prompt = QStringLiteral("First question");
    req1.workingDirectory = tempDir.path();
    QVERIFY(runner.startSearch(&adapter, req1));
    QVERIFY(finishedSpy.wait(5000));

    QVERIFY(adapter.lastRequest.sessionId.isEmpty());
    QVERIFY(adapter.lastRequest.conversationHistory.isEmpty());
    QCOMPARE(runner.currentSessionId(), QStringLiteral("sess-turn-42"));
    QCOMPARE(runner.conversationHistory().size(), 1);
    QCOMPARE(finishedSpy.at(0).at(0).value<AiSearchResult>().matches.first().path, fileA);

    // Turn 2: runner injects sessionId and conversationHistory automatically
    finishedSpy.clear();
    AiSearchRequest req2;
    req2.prompt = QStringLiteral("Follow-up question");
    req2.workingDirectory = tempDir.path();
    QVERIFY(runner.startSearch(&adapter, req2));
    QVERIFY(finishedSpy.wait(5000));

    QCOMPARE(adapter.lastRequest.sessionId, QStringLiteral("sess-turn-42"));
    QCOMPARE(adapter.lastRequest.conversationHistory.size(), 1);
    QCOMPARE(adapter.lastRequest.conversationHistory.first().prompt, QStringLiteral("First question"));
    QCOMPARE(adapter.lastRequest.conversationHistory.first().matchCount, 1);
    QCOMPARE(runner.conversationHistory().size(), 2);

    // Reset session
    runner.resetSession();
    QVERIFY(runner.currentSessionId().isEmpty());
    QVERIFY(runner.conversationHistory().isEmpty());

    // Turn 3 after reset: fresh session
    finishedSpy.clear();
    AiSearchRequest req3;
    req3.prompt = QStringLiteral("Fresh question");
    req3.workingDirectory = tempDir.path();
    QVERIFY(runner.startSearch(&adapter, req3));
    QVERIFY(finishedSpy.wait(5000));

    QVERIFY(adapter.lastRequest.sessionId.isEmpty());
    QVERIFY(adapter.lastRequest.conversationHistory.isEmpty());
    QCOMPARE(runner.conversationHistory().size(), 1);
}

void AiAgentRunnerTest::testRejectOverlappingRun()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_sleep.py"), QByteArrayLiteral("import time\ntime.sleep(30)\n"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;

    QSignalSpy startedSpy(&runner, &AiAgentRunner::started);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);
    QSignalSpy cancelledSpy(&runner, &AiAgentRunner::cancelled);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Long task");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(startedSpy.wait(5000));
    QVERIFY(runner.isRunning());

    // Second concurrent startSearch must be rejected cleanly
    QVERIFY(!runner.startSearch(&adapter, req));
    QCOMPARE(failedSpy.count(), 0);

    runner.cancel();
    QVERIFY(cancelledSpy.wait(5000));
    QVERIFY(!runner.isRunning());
    QCOMPARE(failedSpy.count(), 0);
}

void AiAgentRunnerTest::testCancelRunningProcess()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_cancel.py"), QByteArrayLiteral(R"(
import json, sys, time
print(json.dumps({"kind": "progress", "text": "Working..."}), flush=True)
time.sleep(30)
)"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;

    QSignalSpy progressSpy(&runner, &AiAgentRunner::progressUpdated);
    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);
    QSignalSpy cancelledSpy(&runner, &AiAgentRunner::cancelled);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Long search");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(progressSpy.wait(5000));
    QVERIFY(runner.isRunning());

    runner.cancel();
    QVERIFY(cancelledSpy.wait(5000));

    QCOMPARE(cancelledSpy.count(), 1);
    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(finishedSpy.count(), 0);
    QVERIFY(!runner.isRunning());
}

void AiAgentRunnerTest::testFailureNonZeroExitAndMissingExecutable()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_fail.py"), QByteArrayLiteral(R"(
import sys
sys.stderr.write("Authentication failed: invalid token\n")
sys.stderr.flush()
sys.exit(2)
)"));

    MockScriptAdapter failAdapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;

    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);
    QSignalSpy cancelledSpy(&runner, &AiAgentRunner::cancelled);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Trigger failure");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&failAdapter, req));
    QVERIFY(failedSpy.wait(5000));

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(cancelledSpy.count(), 0);
    QVERIFY(!runner.isRunning());

    const QString errorMsg = failedSpy.at(0).at(0).toString();
    const QString details = failedSpy.at(0).at(1).toString();
    QVERIFY(errorMsg.contains(QLatin1String("2")));
    QVERIFY(details.contains(QLatin1String("Authentication failed: invalid token")));

    // Missing executable
    failedSpy.clear();
    MockScriptAdapter missingAdapter(QStringLiteral("/nonexistent/dolphin-ai-agent-binary-does-not-exist"), {});
    QVERIFY(runner.startSearch(&missingAdapter, req));
    QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 5000);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(cancelledSpy.count(), 0);
    QVERIFY(!runner.isRunning());
}

void AiAgentRunnerTest::testTimeoutKillsHungProcess()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_hang.py"), QByteArrayLiteral("import time\ntime.sleep(30)\n"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;
    runner.setTimeoutMs(300);
    QCOMPARE(runner.timeoutMs(), 300);

    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);
    QSignalSpy cancelledSpy(&runner, &AiAgentRunner::cancelled);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Hung search");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(failedSpy.wait(5000));

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(cancelledSpy.count(), 0);
    QVERIFY(!runner.isRunning());
    QVERIFY(failedSpy.at(0).at(0).toString().contains(QLatin1String("timed out"), Qt::CaseInsensitive));
}

void AiAgentRunnerTest::testUnstructuredTextFallbackAndTrailingLine()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString scriptPath = createTempFile(tempDir.path(), QStringLiteral("mock_plain.py"), QByteArrayLiteral(R"(
import sys
sys.stdout.write("I could not find any matching files in this directory.")
sys.stdout.flush()
)"));

    MockScriptAdapter adapter(m_pythonExe, {QStringLiteral("-u"), scriptPath});
    AiAgentRunner runner;

    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);
    QSignalSpy failedSpy(&runner, &AiAgentRunner::failed);

    AiSearchRequest req;
    req.prompt = QStringLiteral("Plain fallback");
    req.workingDirectory = tempDir.path();

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(finishedSpy.wait(5000));

    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(finishedSpy.count(), 1);
    const AiSearchResult result = finishedSpy.at(0).at(0).value<AiSearchResult>();
    QVERIFY(!result.isStructured);
    QVERIFY(result.matches.isEmpty());
    QVERIFY(result.summary.contains(QLatin1String("I could not find any matching files")));
    QVERIFY(result.rawText.contains(QLatin1String("I could not find any matching files")));
}

QTEST_MAIN(AiAgentRunnerTest)

#include "aiagentrunnertest.moc"
