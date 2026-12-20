/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "panels/ai/aiagentadapter.h"
#include "panels/ai/aiagentrunner.h"
#include "panels/ai/aiagenttypes.h"
#include "panels/ai/aicontactsheetgenerator.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace
{

void createSampleImage(const QString &path, const QColor &color)
{
    QDir().mkpath(QFileInfo(path).path());
    QImage img(64, 48, QImage::Format_RGB32);
    img.fill(color);
    QVERIFY(img.save(path, "PNG"));
}

class CapturingMockAdapter : public AiAgentAdapter
{
public:
    explicit CapturingMockAdapter(const QString &scriptPath)
        : AiAgentAdapter([](const QString &) {
            return QStringLiteral("/usr/bin/python3");
        })
        , m_scriptPath(scriptPath)
    {
    }

    QString id() const override
    {
        return QStringLiteral("mock-sheets");
    }

    QString displayName() const override
    {
        return QStringLiteral("Mock Sheets");
    }

    QString executableName() const override
    {
        return QStringLiteral("python3");
    }

    bool supportsStreaming() const override
    {
        return false;
    }

    bool supportsSessionResume() const override
    {
        return false;
    }

    bool supportsJsonSchema() const override
    {
        return false;
    }

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override
    {
        lastRequests.append(request);
        AiAgentInvocation inv;
        inv.program = QStringLiteral("python3");
        inv.arguments = {m_scriptPath};
        return inv;
    }

    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override
    {
        const QString text = QString::fromUtf8(line).trimmed();
        if (text.isEmpty()) {
            return std::nullopt;
        }
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::FinalResult;
        event.text = text;
        return event;
    }

    mutable QList<AiSearchRequest> lastRequests;

private:
    QString m_scriptPath;
};

} // namespace

class AiContactSheetTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testBelowThresholdSkipsGeneration();
    void testGeneratesMultiSheetAndManifestWithoutTouchingSourceDir();
    void testRespectsRecursiveAndSelectedFilesScope();
    void testCancellationStopsGeneration();
    void testPromptAndAdaptersIncludeContactSheetsAndAddDir();
    void testRunnerCachesAndCleansUpContactSheetsAcrossTurns();
};

void AiContactSheetTest::testBelowThresholdSkipsGeneration()
{
    QTemporaryDir srcDir;
    QTemporaryDir outDir;
    QVERIFY(srcDir.isValid());
    QVERIFY(outDir.isValid());

    createSampleImage(srcDir.filePath(QStringLiteral("a.png")), Qt::red);
    createSampleImage(srcDir.filePath(QStringLiteral("b.png")), Qt::green);

    AiSearchRequest request;
    request.workingDirectory = srcDir.path();
    request.recursive = true;

    const AiContactSheetGenerator::Result result = AiContactSheetGenerator::generate(request, outDir.path());
    QVERIFY(!result.isValid());
    QCOMPARE(result.totalImageCount, 2);
    QVERIFY(result.sheetFiles.isEmpty());
}

void AiContactSheetTest::testGeneratesMultiSheetAndManifestWithoutTouchingSourceDir()
{
    QTemporaryDir srcDir;
    QTemporaryDir outDir;
    QVERIFY(srcDir.isValid());
    QVERIFY(outDir.isValid());

    for (int i = 1; i <= 7; ++i) {
        const QString sub = (i <= 4) ? QStringLiteral("album1") : QStringLiteral("album2");
        createSampleImage(srcDir.filePath(QStringLiteral("%1/photo_%2.png").arg(sub).arg(i)), QColor(i * 30, 100, 150));
    }
    // Hidden dir image should be skipped
    createSampleImage(srcDir.filePath(QStringLiteral(".hidden/secret.png")), Qt::black);

    AiSearchRequest request;
    request.workingDirectory = srcDir.path();
    request.recursive = true;

    AiContactSheetGenerator::Options opts;
    opts.minImages = 4;
    opts.columns = 2;
    opts.rows = 2; // 4 per sheet -> 2 sheets for 7 images

    const AiContactSheetGenerator::Result result = AiContactSheetGenerator::generate(request, outDir.path(), opts);
    QVERIFY(result.isValid());
    QCOMPARE(result.totalImageCount, 7);
    QCOMPARE(result.indexedImageCount, 7);
    QCOMPARE(result.sheetFiles.size(), 2);

    for (const QString &sheetFile : result.sheetFiles) {
        QVERIFY(QFileInfo::exists(sheetFile));
        const QImage loaded(sheetFile);
        QVERIFY(!loaded.isNull());
        QVERIFY(loaded.width() > 0 && loaded.height() > 0);
    }

    QFile manifest(result.manifestFile);
    QVERIFY(manifest.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString manifestText = QString::fromUtf8(manifest.readAll());
    QVERIFY(manifestText.contains(QStringLiteral("#001\talbum1/photo_1.png")));
    QVERIFY(manifestText.contains(QStringLiteral("#007\talbum2/photo_7.png")));
    QVERIFY(!manifestText.contains(QStringLiteral("secret.png")));

    // Source directory must remain untouched
    QVERIFY(!QFileInfo::exists(srcDir.filePath(QStringLiteral("manifest.tsv"))));
    QVERIFY(!QFileInfo::exists(srcDir.filePath(QStringLiteral("sheet_001.jpg"))));
}

void AiContactSheetTest::testRespectsRecursiveAndSelectedFilesScope()
{
    QTemporaryDir srcDir;
    QTemporaryDir outDir;
    QVERIFY(srcDir.isValid());
    QVERIFY(outDir.isValid());

    const QString top1 = srcDir.filePath(QStringLiteral("top1.png"));
    const QString top2 = srcDir.filePath(QStringLiteral("top2.png"));
    const QString nested1 = srcDir.filePath(QStringLiteral("sub/nested1.png"));
    const QString nested2 = srcDir.filePath(QStringLiteral("sub/nested2.png"));
    createSampleImage(top1, Qt::red);
    createSampleImage(top2, Qt::blue);
    createSampleImage(nested1, Qt::green);
    createSampleImage(nested2, Qt::yellow);

    AiSearchRequest nonRecReq;
    nonRecReq.workingDirectory = srcDir.path();
    nonRecReq.recursive = false;
    const QStringList nonRecImages = AiContactSheetGenerator::collectImages(nonRecReq);
    QCOMPARE(nonRecImages.size(), 2);

    AiSearchRequest selReq;
    selReq.workingDirectory = srcDir.path();
    selReq.recursive = true;
    selReq.selectedFiles = {top1, nested2};
    const QStringList selImages = AiContactSheetGenerator::collectImages(selReq);
    QCOMPARE(selImages.size(), 2);
}

void AiContactSheetTest::testCancellationStopsGeneration()
{
    QTemporaryDir srcDir;
    QTemporaryDir outDir;
    QVERIFY(srcDir.isValid());
    QVERIFY(outDir.isValid());

    for (int i = 0; i < 5; ++i) {
        createSampleImage(srcDir.filePath(QStringLiteral("img_%1.png").arg(i)), Qt::cyan);
    }

    std::atomic<bool> cancelFlag{true};
    AiSearchRequest request;
    request.workingDirectory = srcDir.path();

    const AiContactSheetGenerator::Result result = AiContactSheetGenerator::generate(request, outDir.path(), &cancelFlag);
    QVERIFY(result.cancelled);
    QVERIFY(!result.isValid());
}

void AiContactSheetTest::testPromptAndAdaptersIncludeContactSheetsAndAddDir()
{
    AiSearchRequest req;
    req.prompt = QStringLiteral("fotos de gato");
    req.workingDirectory = QStringLiteral("/tmp/photos");
    req.contactSheetsDir = QStringLiteral("/tmp/dolphin-ai-sheets-abc");
    req.contactSheetFiles = {QStringLiteral("/tmp/dolphin-ai-sheets-abc/sheet_001.jpg")};
    req.contactSheetManifestFile = QStringLiteral("/tmp/dolphin-ai-sheets-abc/manifest.tsv");
    req.contactSheetImageCount = 25;
    req.totalImageCount = 25;

    const QString prompt = buildAiSearchPrompt(req, false);
    QVERIFY(prompt.contains(QStringLiteral("Do NOT call run_workflow")));
    QVERIFY(prompt.contains(QStringLiteral("sheet_001.jpg")));
    QVERIFY(prompt.contains(QStringLiteral("manifest.tsv")));

    const auto resolver = [](const QString &name) {
        return QStringLiteral("/usr/bin/") + name;
    };

    const AgyAgentAdapter agy(resolver);
    const AiAgentInvocation agyInv = agy.buildInvocation(req);
    const int agyAddIdx = agyInv.arguments.indexOf(QStringLiteral("--add-dir"));
    QVERIFY(agyAddIdx >= 0 && agyAddIdx + 1 < agyInv.arguments.size());
    QCOMPARE(agyInv.arguments.at(agyAddIdx + 1), req.contactSheetsDir);

    const ClaudeAgentAdapter claude(resolver);
    const AiAgentInvocation claudeInv = claude.buildInvocation(req);
    const int claudeAddIdx = claudeInv.arguments.indexOf(QStringLiteral("--add-dir"));
    QVERIFY(claudeAddIdx >= 0 && claudeAddIdx + 1 < claudeInv.arguments.size());
    QCOMPARE(claudeInv.arguments.at(claudeAddIdx + 1), req.contactSheetsDir);

    const CodexAgentAdapter codex(resolver);
    const AiAgentInvocation codexInv = codex.buildInvocation(req);
    const int codexAddIdx = codexInv.arguments.indexOf(QStringLiteral("--add-dir"));
    QVERIFY(codexAddIdx >= 0 && codexAddIdx + 1 < codexInv.arguments.size());
    QCOMPARE(codexInv.arguments.at(codexAddIdx + 1), req.contactSheetsDir);
}

void AiContactSheetTest::testRunnerCachesAndCleansUpContactSheetsAcrossTurns()
{
    QTemporaryDir srcDir;
    QTemporaryDir scriptDir;
    QVERIFY(srcDir.isValid());
    QVERIFY(scriptDir.isValid());

    for (int i = 1; i <= 5; ++i) {
        createSampleImage(srcDir.filePath(QStringLiteral("cat_%1.png").arg(i)), Qt::magenta);
    }

    const QString scriptPath = scriptDir.filePath(QStringLiteral("mock.py"));
    QFile scriptFile(scriptPath);
    QVERIFY(scriptFile.open(QIODevice::WriteOnly | QIODevice::Text));
    scriptFile.write("import json\nprint(json.dumps({'summary': 'ok', 'matches': [{'path': 'cat_1.png', 'reason': 'cat'}], 'actions': []}))\n");
    scriptFile.close();

    CapturingMockAdapter adapter(scriptPath);
    AiAgentRunner runner;

    QSignalSpy finishedSpy(&runner, &AiAgentRunner::finished);

    AiSearchRequest req;
    req.prompt = QStringLiteral("fotos de gato");
    req.workingDirectory = srcDir.path();
    req.recursive = true;

    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(finishedSpy.wait(10000));
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(adapter.lastRequests.size(), 1);

    const QString firstSheetsDir = adapter.lastRequests.at(0).contactSheetsDir;
    QVERIFY(!firstSheetsDir.isEmpty());
    QVERIFY(QDir(firstSheetsDir).exists());
    QCOMPARE(adapter.lastRequests.at(0).contactSheetImageCount, 5);
    QCOMPARE(adapter.lastRequests.at(0).contactSheetFiles.size(), 1);

    // Second turn in the same scope must reuse cached contact sheets
    req.prompt = QStringLiteral("dessas, só a primeira");
    QVERIFY(runner.startSearch(&adapter, req));
    QVERIFY(finishedSpy.wait(10000));
    QCOMPARE(finishedSpy.count(), 2);
    QCOMPARE(adapter.lastRequests.size(), 2);
    QCOMPARE(adapter.lastRequests.at(1).contactSheetsDir, firstSheetsDir);

    // Resetting session cleans up the temporary contact sheets directory
    runner.resetSession();
    QVERIFY(!QDir(firstSheetsDir).exists());
}

QTEST_MAIN(AiContactSheetTest)

#include "aicontactsheettest.moc"
