/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panels/ai/aiagentadapter.h"
#include "panels/ai/aiagentregistry.h"
#include "panels/ai/aiagenttypes.h"
#include "testenvironment.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

namespace
{

QString createTempFile(const QString &baseDir, const QString &relativePath)
{
    const QString fullPath = QDir(baseDir).filePath(relativePath);
    QDir().mkpath(QFileInfo(fullPath).path());
    QFile f(fullPath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write("test");
        f.close();
    }
    return QFileInfo(fullPath).canonicalFilePath();
}

} // namespace

class AiAgentContractTest : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        TestEnvironment::isolate();
    }

private Q_SLOTS:
    void testJsonSchemaIsValidAndCompact();
    void testPromptBuilderIncludesScopeReadOnlyAndHistory();
    void testParsePureJsonAndDeduplication();
    void testParseMarkdownFencedJson();
    void testParseEmbeddedJsonAndFallbackText();
    void testParsePhase2Actions();
    void testPathValidationRecursiveNonRecursiveTraversalAndSelection();
    void testAdapterInvocationsAndReadOnlyFlags();
    void testCustomCliAdapterPlaceholdersAndStdinFallback();
    void testStreamLineParsing();
    void testRegistryDetectionAndCustomConfig();
};

void AiAgentContractTest::testJsonSchemaIsValidAndCompact()
{
    const QString schema = aiSearchResultJsonSchema();
    QVERIFY(!schema.isEmpty());
    QVERIFY(!schema.contains(QLatin1Char('\n')));

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(schema.toUtf8(), &err);
    QCOMPARE(err.error, QJsonParseError::NoError);
    QVERIFY(doc.isObject());

    const QJsonObject obj = doc.object();
    QCOMPARE(obj.value(QLatin1String("type")).toString(), QStringLiteral("object"));
    const QJsonObject props = obj.value(QLatin1String("properties")).toObject();
    QVERIFY(props.contains(QLatin1String("summary")));
    QVERIFY(props.contains(QLatin1String("matches")));
    QVERIFY(props.contains(QLatin1String("actions")));
}

void AiAgentContractTest::testPromptBuilderIncludesScopeReadOnlyAndHistory()
{
    AiSearchRequest req;
    req.prompt = QStringLiteral("Find all PDF invoices from 2025");
    req.workingDirectory = QStringLiteral("/tmp/docs");
    req.recursive = false;
    req.selectedFiles = {QStringLiteral("/tmp/docs/a.pdf"), QStringLiteral("/tmp/docs/b.pdf")};
    req.conversationHistory = {
        AiConversationTurn{QStringLiteral("List invoices"), QStringLiteral("Found 2 invoices"), 2},
    };

    const QString promptWithHistory = buildAiSearchPrompt(req, true);
    QVERIFY(promptWithHistory.contains(QStringLiteral("READ-ONLY")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("/tmp/docs")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("Current folder only")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("/tmp/docs/a.pdf")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("List invoices")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("Find all PDF invoices from 2025")));
    QVERIFY(promptWithHistory.contains(QStringLiteral("\"actions\": []")));

    const QString promptWithoutHistory = buildAiSearchPrompt(req, false);
    QVERIFY(!promptWithoutHistory.contains(QStringLiteral("List invoices")));
    QVERIFY(promptWithoutHistory.contains(QStringLiteral("Find all PDF invoices from 2025")));
}

void AiAgentContractTest::testParsePureJsonAndDeduplication()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const QString fileA = createTempFile(tempDir.path(), QStringLiteral("invoice.pdf"));
    const QString fileB = createTempFile(tempDir.path(), QStringLiteral("sub/report.txt"));

    AiSearchRequest req;
    req.workingDirectory = tempDir.path();
    req.recursive = true;

    const QString rawJson = QStringLiteral(R"({
        "summary": "Found two matching files.",
        "session_id": "sess-123",
        "matches": [
            { "path": "invoice.pdf", "reason": "Matches invoice" },
            { "path": "./invoice.pdf", "reason": "Duplicate relative" },
            { "path": "%1", "reason": "Duplicate absolute" },
            { "path": "sub/report.txt", "reason": "Matches report" },
            { "path": "does_not_exist.txt", "reason": "Missing file" }
        ],
        "actions": []
    })")
                                .arg(fileA);

    const AiSearchResult result = parseAiSearchResult(rawJson, req);
    QVERIFY(result.isStructured);
    QCOMPARE(result.summary, QStringLiteral("Found two matching files."));
    QCOMPARE(result.sessionId, QStringLiteral("sess-123"));
    QCOMPARE(result.matches.size(), 2);

    QCOMPARE(result.matches.at(0).path, fileA);
    QCOMPARE(result.matches.at(0).url, QUrl::fromLocalFile(fileA));
    QCOMPARE(result.matches.at(0).reason, QStringLiteral("Matches invoice"));

    QCOMPARE(result.matches.at(1).path, fileB);
    QCOMPARE(result.matches.at(1).url, QUrl::fromLocalFile(fileB));
    QCOMPARE(result.matches.at(1).reason, QStringLiteral("Matches report"));
}

void AiAgentContractTest::testParseMarkdownFencedJson()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString fileA = createTempFile(tempDir.path(), QStringLiteral("notes.md"));

    AiSearchRequest req;
    req.workingDirectory = tempDir.path();

    const QString output = QStringLiteral(
        "Here are the search results:\n\n"
        "```json\n"
        "{\n"
        "  \"summary\": \"Located notes\",\n"
        "  \"matches\": [{ \"path\": \"notes.md\", \"reason\": \"Markdown notes\" }],\n"
        "  \"actions\": []\n"
        "}\n"
        "```\n"
        "Let me know if you need anything else.");

    const AiSearchResult result = parseAiSearchResult(output, req);
    QVERIFY(result.isStructured);
    QCOMPARE(result.summary, QStringLiteral("Located notes"));
    QCOMPARE(result.matches.size(), 1);
    QCOMPARE(result.matches.at(0).path, fileA);
}

void AiAgentContractTest::testParseEmbeddedJsonAndFallbackText()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString fileA = createTempFile(tempDir.path(), QStringLiteral("alpha.txt"));

    AiSearchRequest req;
    req.workingDirectory = tempDir.path();

    // Embedded JSON without markdown fences
    const QString embedded = QStringLiteral(
        "Thinking... example {\"foo\": 1} done.\n"
        "{\"summary\": \"Embedded result\", \"matches\": [{\"path\": \"alpha.txt\", \"reason\": \"Found it\"}], \"actions\": []}");
    const AiSearchResult parsed = parseAiSearchResult(embedded, req);
    QVERIFY(parsed.isStructured);
    QCOMPARE(parsed.summary, QStringLiteral("Embedded result"));
    QCOMPARE(parsed.matches.size(), 1);
    QCOMPARE(parsed.matches.at(0).path, fileA);

    // Invalid / plain text fallback
    const QString plain = QStringLiteral("Sorry, I could not find any matching files.");
    const AiSearchResult fallback = parseAiSearchResult(plain, req);
    QVERIFY(!fallback.isStructured);
    QCOMPARE(fallback.summary, plain);
    QCOMPARE(fallback.rawText, plain);
    QVERIFY(fallback.matches.isEmpty());
}

void AiAgentContractTest::testParsePhase2Actions()
{
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    AiSearchRequest req;
    req.workingDirectory = tempDir.path();

    const QString json = QStringLiteral(R"({
        "summary": "Planned organization",
        "matches": [],
        "actions": [
            { "type": "mkdir", "source": "", "destination": "Invoices/2025", "reason": "Create year folder" },
            { "type": "move", "source": "inv1.pdf", "destination": "Invoices/2025/inv1.pdf", "reason": "Group invoice" },
            { "type": "copy", "source": "a.txt", "destination": "backup/a.txt", "reason": "Backup" },
            { "type": "rename", "source": "old.txt", "destination": "new.txt", "reason": "Clarify name" },
            { "type": "delete", "source": "bad.txt", "destination": "", "reason": "Unsupported action must be ignored" }
        ]
    })");

    const AiSearchResult result = parseAiSearchResult(json, req);
    QVERIFY(result.isStructured);
    QCOMPARE(result.actions.size(), 4);
    QCOMPARE(result.actions.at(0).type, AiPlannedAction::Type::Mkdir);
    QCOMPARE(result.actions.at(0).destination, QStringLiteral("Invoices/2025"));
    QCOMPARE(result.actions.at(1).type, AiPlannedAction::Type::Move);
    QCOMPARE(result.actions.at(1).source, QStringLiteral("inv1.pdf"));
    QCOMPARE(result.actions.at(2).type, AiPlannedAction::Type::Copy);
    QCOMPARE(result.actions.at(3).type, AiPlannedAction::Type::Rename);
}

void AiAgentContractTest::testPathValidationRecursiveNonRecursiveTraversalAndSelection()
{
    QTemporaryDir outerDir;
    QVERIFY(outerDir.isValid());

    const QString workDir = QDir(outerDir.path()).filePath(QStringLiteral("workspace"));
    QVERIFY(QDir().mkpath(workDir));

    const QString outsideFile = createTempFile(outerDir.path(), QStringLiteral("secret.txt"));
    const QString directFile = createTempFile(workDir, QStringLiteral("direct.txt"));
    const QString nestedFile = createTempFile(workDir, QStringLiteral("nested/deep.txt"));
    const QString otherDirectFile = createTempFile(workDir, QStringLiteral("other.txt"));

    const QString payload = QStringLiteral(R"({
        "summary": "Scope check",
        "matches": [
            { "path": "direct.txt", "reason": "Direct" },
            { "path": "nested/deep.txt", "reason": "Nested" },
            { "path": "other.txt", "reason": "Other direct" },
            { "path": "../secret.txt", "reason": "Traversal attempt" },
            { "path": "%1", "reason": "Absolute outside" }
        ],
        "actions": []
    })")
                                .arg(outsideFile);

    // 1. Recursive mode: accepts direct + nested, rejects traversal & outside
    {
        AiSearchRequest req;
        req.workingDirectory = workDir;
        req.recursive = true;

        const AiSearchResult res = parseAiSearchResult(payload, req);
        QCOMPARE(res.matches.size(), 3);
        const QStringList paths = {res.matches.at(0).path, res.matches.at(1).path, res.matches.at(2).path};
        QVERIFY(paths.contains(directFile));
        QVERIFY(paths.contains(nestedFile));
        QVERIFY(paths.contains(otherDirectFile));
        QVERIFY(!paths.contains(outsideFile));
    }

    // 2. Non-recursive mode: rejects nested/deep.txt and outside
    {
        AiSearchRequest req;
        req.workingDirectory = workDir;
        req.recursive = false;

        const AiSearchResult res = parseAiSearchResult(payload, req);
        QCOMPARE(res.matches.size(), 2);
        const QStringList paths = {res.matches.at(0).path, res.matches.at(1).path};
        QVERIFY(paths.contains(directFile));
        QVERIFY(paths.contains(otherDirectFile));
        QVERIFY(!paths.contains(nestedFile));
        QVERIFY(!paths.contains(outsideFile));
    }

    // 3. Selected files restriction: accepts ONLY selectedFiles
    {
        AiSearchRequest req;
        req.workingDirectory = workDir;
        req.recursive = true;
        req.selectedFiles = {QStringLiteral("nested/deep.txt")};

        const AiSearchResult res = parseAiSearchResult(payload, req);
        QCOMPARE(res.matches.size(), 1);
        QCOMPARE(res.matches.at(0).path, nestedFile);
    }
}

void AiAgentContractTest::testAdapterInvocationsAndReadOnlyFlags()
{
    auto fakeResolver = [](const QString &name) {
        return QStringLiteral("/usr/local/bin/") + name;
    };

    AiSearchRequest req;
    req.prompt = QStringLiteral("Find CMake files");
    req.workingDirectory = QStringLiteral("/tmp/project");
    req.sessionId = QStringLiteral("session-42");

    // agy
    {
        AgyAgentAdapter adapter(fakeResolver);
        QVERIFY(adapter.isAvailable());
        QVERIFY(adapter.supportsStreaming());
        QVERIFY(adapter.supportsSessionResume());
        QVERIFY(adapter.supportsJsonSchema());

        const AiAgentInvocation inv = adapter.buildInvocation(req);
        QCOMPARE(inv.program, QStringLiteral("/usr/local/bin/agy"));
        QVERIFY(inv.arguments.contains(QStringLiteral("--output-format")));
        QVERIFY(inv.arguments.contains(QStringLiteral("stream-json")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--mode")));
        QVERIFY(inv.arguments.contains(QStringLiteral("plan")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--sandbox")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--dangerously-skip-permissions")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--json-schema")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--resume")));
        QVERIFY(inv.arguments.contains(QStringLiteral("session-42")));
        QVERIFY(inv.arguments.last().startsWith(QStringLiteral("--print=")));
        QVERIFY(inv.arguments.last().contains(QStringLiteral("Find CMake files")));
    }

    // claude
    {
        ClaudeAgentAdapter adapter(fakeResolver);
        const AiAgentInvocation inv = adapter.buildInvocation(req);
        QCOMPARE(inv.program, QStringLiteral("/usr/local/bin/claude"));
        QVERIFY(inv.arguments.contains(QStringLiteral("-p")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--output-format")));
        QVERIFY(inv.arguments.contains(QStringLiteral("stream-json")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--verbose")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--permission-mode")));
        QVERIFY(inv.arguments.contains(QStringLiteral("plan")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--json-schema")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--resume")));
        QVERIFY(inv.arguments.contains(QStringLiteral("session-42")));
    }

    // codex
    {
        CodexAgentAdapter adapter(fakeResolver);
        const AiAgentInvocation inv = adapter.buildInvocation(req);
        QCOMPARE(inv.program, QStringLiteral("/usr/local/bin/codex"));
        QCOMPARE(inv.arguments.at(0), QStringLiteral("exec"));
        QVERIFY(inv.arguments.contains(QStringLiteral("--json")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--sandbox")));
        QVERIFY(inv.arguments.contains(QStringLiteral("read-only")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--skip-git-repo-check")));
    }

    // gemini
    {
        GeminiAgentAdapter adapter(fakeResolver);
        const AiAgentInvocation inv = adapter.buildInvocation(req);
        QCOMPARE(inv.program, QStringLiteral("/usr/local/bin/gemini"));
        QVERIFY(inv.arguments.contains(QStringLiteral("-p")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--output-format")));
        QVERIFY(inv.arguments.contains(QStringLiteral("stream-json")));
    }

    // opencode
    {
        OpenCodeAgentAdapter adapter(fakeResolver);
        const AiAgentInvocation inv = adapter.buildInvocation(req);
        QCOMPARE(inv.program, QStringLiteral("/usr/local/bin/opencode"));
        QCOMPARE(inv.arguments.at(0), QStringLiteral("run"));
        QVERIFY(inv.arguments.contains(QStringLiteral("--format")));
        QVERIFY(inv.arguments.contains(QStringLiteral("json")));
        QVERIFY(inv.arguments.contains(QStringLiteral("--session")));
        QVERIFY(inv.arguments.contains(QStringLiteral("session-42")));
    }
}

void AiAgentContractTest::testCustomCliAdapterPlaceholdersAndStdinFallback()
{
    auto fakeResolver = [](const QString &name) {
        return name == QLatin1String("my-agent") ? QStringLiteral("/opt/bin/my-agent") : QString();
    };

    AiSearchRequest req;
    req.prompt = QStringLiteral("Find \"quoted\" files");
    req.workingDirectory = QStringLiteral("/home/user/my docs");

    CustomCliAgentAdapter adapter(QStringLiteral("my-agent"), QStringLiteral("--dir {cwd} --query {prompt}"), fakeResolver);
    QVERIFY(adapter.isAvailable());
    QCOMPARE(adapter.resolvedExecutablePath(), QStringLiteral("/opt/bin/my-agent"));

    const AiAgentInvocation inv = adapter.buildInvocation(req);
    QCOMPARE(inv.program, QStringLiteral("/opt/bin/my-agent"));
    QCOMPARE(inv.arguments.size(), 4);
    QCOMPARE(inv.arguments.at(0), QStringLiteral("--dir"));
    QCOMPARE(inv.arguments.at(1), QStringLiteral("/home/user/my docs"));
    QCOMPARE(inv.arguments.at(2), QStringLiteral("--query"));
    QVERIFY(inv.arguments.at(3).contains(QStringLiteral("Find \"quoted\" files")));
    QVERIFY(inv.stdinData.isEmpty());

    // Without {prompt} placeholder, prompt is passed via stdinData
    adapter.setArgsTemplate(QStringLiteral("--dir {cwd}"));
    const AiAgentInvocation stdinInv = adapter.buildInvocation(req);
    QCOMPARE(stdinInv.arguments, QStringList({QStringLiteral("--dir"), QStringLiteral("/home/user/my docs")}));
    QVERIFY(QString::fromUtf8(stdinInv.stdinData).contains(QStringLiteral("Find \"quoted\" files")));
}

void AiAgentContractTest::testStreamLineParsing()
{
    // Real agy NDJSON events (captured from agy --output-format stream-json)
    {
        AgyAgentAdapter adapter;
        const auto initEvent =
            adapter.parseStreamLine(R"({"event":"init","conversation_id":"3ae307b6-3916-4000-a7ca-7721e9885500","init":{"cwd":"/tmp/test"}})");
        QVERIFY(initEvent.has_value());
        QCOMPARE(initEvent->type, AiStreamEvent::Type::SessionId);
        QCOMPARE(initEvent->sessionId, QStringLiteral("3ae307b6-3916-4000-a7ca-7721e9885500"));

        const auto toolActiveEvent = adapter.parseStreamLine(
            R"({"event":"step_update","step_update":{"conversation_id":"3ae307b6-3916-4000-a7ca-7721e9885500","step_index":2,"state":"ACTIVE","step_type":"tool","tool_name":"run_command","tool_info":{"name":"run_command"}}})");
        QVERIFY(toolActiveEvent.has_value());
        QCOMPARE(toolActiveEvent->type, AiStreamEvent::Type::Progress);
        QVERIFY(toolActiveEvent->text.contains(QStringLiteral("run_command")));
        QCOMPARE(toolActiveEvent->sessionId, QStringLiteral("3ae307b6-3916-4000-a7ca-7721e9885500"));

        const auto toolDoneEvent = adapter.parseStreamLine(
            R"({"event":"step_update","step_update":{"conversation_id":"3ae307b6-3916-4000-a7ca-7721e9885500","step_index":2,"state":"DONE","step_type":"tool","tool_name":"run_command"}})");
        QVERIFY(!toolDoneEvent.has_value());

        const auto deltaEvent = adapter.parseStreamLine(
            R"({"event":"step_update","step_update":{"conversation_id":"3ae307b6-3916-4000-a7ca-7721e9885500","step_index":7,"state":"DONE","step_type":"agent_response","text_delta":"{\"actions\":[],\"matches\":[],\"summary\":\"Found 2 cat photos\"}\n"}})");
        QVERIFY(deltaEvent.has_value());
        QCOMPARE(deltaEvent->type, AiStreamEvent::Type::PartialText);
        QVERIFY(deltaEvent->hasStructuredResult);

        const auto resultEvent = adapter.parseStreamLine(
            R"({"event":"result","result":{"conversation_id":"3ae307b6-3916-4000-a7ca-7721e9885500","status":"SUCCESS","response":"{\"actions\":[],\"matches\":[],\"summary\":\"Found 2 cat photos\"}\n","structured_output":{"actions":[],"matches":[],"summary":"Found 2 cat photos"}}})");
        QVERIFY(resultEvent.has_value());
        QCOMPARE(resultEvent->type, AiStreamEvent::Type::FinalResult);
        QVERIFY(resultEvent->hasStructuredResult);
        QCOMPARE(resultEvent->sessionId, QStringLiteral("3ae307b6-3916-4000-a7ca-7721e9885500"));
        QVERIFY(resultEvent->text.contains(QStringLiteral("Found 2 cat photos")));

        const auto deniedEvent = adapter.parseStreamLine(
            R"({"event":"result","result":{"conversation_id":"d6260e1b-2b17-445d-b88e-dd39c75bf705","status":"SUCCESS","response":"","denied_actions":[{"action":"command","display_name":"Bash"}]}})");
        QVERIFY(deniedEvent.has_value());
        QCOMPARE(deniedEvent->type, AiStreamEvent::Type::Error);
        QVERIFY(deniedEvent->text.contains(QStringLiteral("denied")));
    }

    // Claude stream-json events (and Agy fallback)
    {
        ClaudeAgentAdapter adapter;
        const auto sysEvent = adapter.parseStreamLine(R"({"type":"system","subtype":"init","session_id":"abc-123"})");
        QVERIFY(sysEvent.has_value());
        QCOMPARE(sysEvent->type, AiStreamEvent::Type::SessionId);
        QCOMPARE(sysEvent->sessionId, QStringLiteral("abc-123"));

        const auto toolEvent =
            adapter.parseStreamLine(R"({"type":"assistant","session_id":"abc-123","message":{"content":[{"type":"tool_use","name":"find_by_name"}]}})");
        QVERIFY(toolEvent.has_value());
        QCOMPARE(toolEvent->type, AiStreamEvent::Type::Progress);
        QVERIFY(toolEvent->text.contains(QStringLiteral("find_by_name")));

        const auto finalEvent = adapter.parseStreamLine(
            R"({"type":"result","session_id":"abc-123","is_error":false,"structured_output":{"summary":"Done","matches":[],"actions":[]}})");
        QVERIFY(finalEvent.has_value());
        QCOMPARE(finalEvent->type, AiStreamEvent::Type::FinalResult);
        QVERIFY(finalEvent->hasStructuredResult);
        QCOMPARE(finalEvent->sessionId, QStringLiteral("abc-123"));
        QVERIFY(finalEvent->text.contains(QStringLiteral("\"summary\":\"Done\"")));

        const auto errEvent = adapter.parseStreamLine(R"({"type":"result","is_error":true,"result":"Permission denied"})");
        QVERIFY(errEvent.has_value());
        QCOMPARE(errEvent->type, AiStreamEvent::Type::Error);
        QCOMPARE(errEvent->text, QStringLiteral("Permission denied"));
    }

    // Codex JSONL events
    {
        CodexAgentAdapter adapter;
        const auto threadEvent = adapter.parseStreamLine(R"({"type":"thread.started","thread_id":"thr-9"})");
        QVERIFY(threadEvent.has_value());
        QCOMPARE(threadEvent->type, AiStreamEvent::Type::SessionId);
        QCOMPARE(threadEvent->sessionId, QStringLiteral("thr-9"));

        const auto msgEvent =
            adapter.parseStreamLine(R"({"type":"item.completed","item":{"type":"agent_message","text":"{\"summary\":\"ok\",\"matches\":[],\"actions\":[]}"}})");
        QVERIFY(msgEvent.has_value());
        QCOMPARE(msgEvent->type, AiStreamEvent::Type::FinalResult);
        QVERIFY(msgEvent->hasStructuredResult);
    }

    // Gemini stream-json events
    {
        GeminiAgentAdapter adapter;
        const auto initEvent = adapter.parseStreamLine(R"({"type":"init","session_id":"gem-1"})");
        QVERIFY(initEvent.has_value());
        QCOMPARE(initEvent->type, AiStreamEvent::Type::SessionId);
        QCOMPARE(initEvent->sessionId, QStringLiteral("gem-1"));

        const auto deltaEvent = adapter.parseStreamLine(R"({"type":"message","role":"assistant","content":"hi","delta":true})");
        QVERIFY(deltaEvent.has_value());
        QCOMPARE(deltaEvent->type, AiStreamEvent::Type::PartialText);
        QCOMPARE(deltaEvent->text, QStringLiteral("hi"));
    }

    // OpenCode JSON events
    {
        OpenCodeAgentAdapter adapter;
        const auto textEvent =
            adapter.parseStreamLine(R"({"type":"text","sessionID":"oc-7","part":{"text":"{\"summary\":\"ok\",\"matches\":[],\"actions\":[]}"}})");
        QVERIFY(textEvent.has_value());
        QCOMPARE(textEvent->type, AiStreamEvent::Type::FinalResult);
        QCOMPARE(textEvent->sessionId, QStringLiteral("oc-7"));
        QVERIFY(textEvent->hasStructuredResult);
    }
}

void AiAgentContractTest::testRegistryDetectionAndCustomConfig()
{
    bool claudeInstalled = true;
    auto resolver = [&claudeInstalled](const QString &name) -> QString {
        if (name == QLatin1String("claude") && claudeInstalled) {
            return QStringLiteral("/usr/bin/claude");
        }
        if (name == QLatin1String("codex")) {
            return QStringLiteral("/usr/bin/codex");
        }
        if (name == QLatin1String("custom-tool")) {
            return QStringLiteral("/usr/local/bin/custom-tool");
        }
        return {};
    };

    AiAgentRegistry registry(resolver);
    QCOMPARE(registry.allAdapters().size(), 6);
    QCOMPARE(registry.availableAdapters().size(), 2);
    QVERIFY(registry.defaultAdapter() != nullptr);
    QCOMPARE(registry.defaultAdapter()->id(), QStringLiteral("claude"));
    QVERIFY(registry.adapterById(QStringLiteral("agy")) != nullptr);
    QVERIFY(!registry.adapterById(QStringLiteral("agy"))->isAvailable());

    // Simulate claude being uninstalled and redetecting
    claudeInstalled = false;
    registry.redetect();
    QCOMPARE(registry.availableAdapters().size(), 1);
    QCOMPARE(registry.defaultAdapter()->id(), QStringLiteral("codex"));

    // Configure custom CLI
    registry.setCustomCliConfig(QStringLiteral("custom-tool"), QStringLiteral("{prompt}"));
    QCOMPARE(registry.availableAdapters().size(), 2);
    QVERIFY(registry.customAdapter()->isAvailable());

    // Default $PATH lookup agrees with QStandardPaths::findExecutable
    AiAgentRegistry systemRegistry;
    const QString systemAgy = QStandardPaths::findExecutable(QStringLiteral("agy"));
    AiAgentAdapter *agyAdapter = systemRegistry.adapterById(QStringLiteral("agy"));
    QVERIFY(agyAdapter != nullptr);
    QCOMPARE(agyAdapter->isAvailable(), !systemAgy.isEmpty());
    QCOMPARE(agyAdapter->resolvedExecutablePath(), systemAgy);
}

QTEST_MAIN(AiAgentContractTest)

#include "aiagentcontracttest.moc"
