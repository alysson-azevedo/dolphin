/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagentrunner.h"
#include "aipaneldebug.h"

#include <KLocalizedString>

#include <QDir>
#include <QtConcurrentRun>

#include <algorithm>

namespace
{
constexpr int kCancelKillDelayMs = 2000;
constexpr int kDestructorWaitMs = 500;
constexpr int kMaxFallbackDetailsChars = 2000;
constexpr int kMaxLoggedArgChars = 160;

QStringList summarizeArgumentsForLog(const QStringList &args)
{
    QStringList out;
    out.reserve(args.size());
    for (const QString &arg : args) {
        if (arg.size() > kMaxLoggedArgChars) {
            out.append(arg.left(kMaxLoggedArgChars) + QStringLiteral("…(%1 chars)").arg(arg.size()));
        } else {
            out.append(arg);
        }
    }
    return out;
}
} // namespace

AiAgentRunner::AiAgentRunner(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<AiSearchResult>("AiSearchResult");

    m_timeoutTimer.setSingleShot(true);
    connect(&m_timeoutTimer, &QTimer::timeout, this, &AiAgentRunner::onTimeout);

    m_killTimer.setSingleShot(true);
    connect(&m_killTimer, &QTimer::timeout, this, &AiAgentRunner::onKillTimeout);

    connect(&m_contactSheetWatcher, &QFutureWatcher<AiContactSheetGenerator::Result>::finished, this, &AiAgentRunner::onContactSheetsReady);
}

AiAgentRunner::~AiAgentRunner()
{
    m_timeoutTimer.stop();
    m_killTimer.stop();

    if (m_contactSheetCancelFlag) {
        m_contactSheetCancelFlag->store(true, std::memory_order_relaxed);
    }
    m_contactSheetWatcher.disconnect(this);
    if (m_contactSheetWatcher.isRunning()) {
        m_contactSheetWatcher.waitForFinished();
    }
    m_pendingContactSheetTempDir.reset();
    clearContactSheetCache();

    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->terminate();
            if (!m_process->waitForFinished(kDestructorWaitMs)) {
                m_process->kill();
                m_process->waitForFinished(kDestructorWaitMs);
            }
        }
        delete m_process;
        m_process = nullptr;
    }
}

bool AiAgentRunner::isRunning() const
{
    return m_running;
}

void AiAgentRunner::setTimeoutMs(int timeoutMs)
{
    m_timeoutMs = std::max(0, timeoutMs);
}

int AiAgentRunner::timeoutMs() const
{
    return m_timeoutMs;
}

void AiAgentRunner::setContactSheetsEnabled(bool enabled)
{
    m_contactSheetsEnabled = enabled;
    if (!enabled) {
        clearContactSheetCache();
    }
}

bool AiAgentRunner::contactSheetsEnabled() const
{
    return m_contactSheetsEnabled;
}

bool AiAgentRunner::startSearch(const AiAgentAdapter *adapter, const AiSearchRequest &request)
{
    if (m_running) {
        return false;
    }

    if (!adapter) {
        Q_EMIT failed(i18n("No AI agent adapter selected."), QString());
        return false;
    }

    AiSearchRequest effectiveRequest = request;
    if (adapter->supportsSessionResume() && effectiveRequest.sessionId.isEmpty() && !m_currentSessionId.isEmpty()) {
        effectiveRequest.sessionId = m_currentSessionId;
    }
    if (effectiveRequest.conversationHistory.isEmpty() && !m_conversationHistory.isEmpty()) {
        effectiveRequest.conversationHistory = m_conversationHistory;
    }

    // Validate executable before doing any background work without double-invoking buildInvocation()
    if (adapter->executableName().trimmed().isEmpty() && adapter->resolvedExecutablePath().trimmed().isEmpty()) {
        qCWarning(DolphinAiDebug) << "Rejected search: no executable configured for adapter" << adapter->id();
        Q_EMIT failed(i18n("No AI agent executable configured."), QString());
        return false;
    }

    m_running = true;
    m_cancelled = false;
    m_timedOut = false;
    m_generatingContactSheets = false;
    m_activeAdapter = adapter;
    m_activeRequest = effectiveRequest;
    m_activeProgram.clear();
    m_activeStdinData.clear();
    m_runElapsedTimer.start();

    m_stdoutBuffer.clear();
    m_rawStdout.clear();
    m_stderrBuffer.clear();
    m_accumulatedPartialText.clear();
    m_finalResultText.clear();
    m_hasFinalResult = false;
    m_streamErrorMessage.clear();

    qCInfo(DolphinAiDebug) << "Starting AI search:"
                           << "agent=" << adapter->id() << "dir=" << effectiveRequest.workingDirectory << "recursive=" << effectiveRequest.recursive
                           << "selected=" << effectiveRequest.selectedFiles.size() << "resume=" << !effectiveRequest.sessionId.isEmpty()
                           << "prompt=" << effectiveRequest.prompt.left(120);

    if (m_timeoutMs > 0) {
        m_timeoutTimer.start(m_timeoutMs);
    }

    const bool canGenerateSheets = m_contactSheetsEnabled && !effectiveRequest.workingDirectory.isEmpty() && QDir(effectiveRequest.workingDirectory).exists()
        && effectiveRequest.contactSheetFiles.isEmpty();

    if (canGenerateSheets && matchesContactSheetCache(effectiveRequest)) {
        applyContactSheetResultToActiveRequest(m_cachedContactSheetResult);
        if (m_cachedContactSheetResult.isValid()) {
            qCInfo(DolphinAiDebug) << "Reusing cached contact sheets:" << m_cachedContactSheetResult.sheetFiles.size() << "sheets ("
                                   << m_cachedContactSheetResult.indexedImageCount << "photos) in" << m_cachedContactSheetResult.outputDir;
        }
        launchProcess();
        return true;
    }

    if (canGenerateSheets) {
        auto tempDir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/dolphin-ai-sheets-XXXXXX"));
        if (tempDir->isValid()) {
            m_pendingContactSheetTempDir = std::move(tempDir);
            m_contactSheetCancelFlag = std::make_shared<std::atomic<bool>>(false);
            m_generatingContactSheets = true;
            m_contactSheetElapsedTimer.start();

            const AiSearchRequest requestCopy = effectiveRequest;
            const QString outDir = m_pendingContactSheetTempDir->path();
            const std::shared_ptr<std::atomic<bool>> cancelFlag = m_contactSheetCancelFlag;
            m_contactSheetWatcher.setFuture(QtConcurrent::run([requestCopy, outDir, cancelFlag]() {
                return AiContactSheetGenerator::generate(requestCopy, outDir, cancelFlag.get());
            }));
            return true;
        }
    }

    launchProcess();
    return true;
}

void AiAgentRunner::onContactSheetsReady()
{
    if (!m_generatingContactSheets) {
        return;
    }

    m_generatingContactSheets = false;
    const AiContactSheetGenerator::Result sheetResult = m_contactSheetWatcher.result();

    if (m_cancelled) {
        qCInfo(DolphinAiDebug) << "AI search cancelled during contact sheet generation";
        m_pendingContactSheetTempDir.reset();
        cleanupRun();
        Q_EMIT cancelled();
        return;
    }

    if (m_timedOut) {
        qCWarning(DolphinAiDebug) << "AI search timed out during contact sheet generation after" << m_timeoutMs << "ms";
        m_pendingContactSheetTempDir.reset();
        const int timeoutMs = m_timeoutMs;
        cleanupRun();
        Q_EMIT failed(i18n("AI agent timed out after %1 ms.", timeoutMs), i18n("Preparing photo contact sheets did not finish within %1 ms.", timeoutMs));
        return;
    }

    // Cache result (positive or negative) for multi-turn refinements in the same scope
    m_hasContactSheetCache = true;
    m_cachedContactSheetDirKey = m_activeRequest.workingDirectory;
    m_cachedContactSheetRecursive = m_activeRequest.recursive;
    m_cachedContactSheetSelectedFiles = m_activeRequest.selectedFiles;
    m_cachedContactSheetResult = sheetResult;

    if (sheetResult.isValid()) {
        m_cachedContactSheetTempDir = std::move(m_pendingContactSheetTempDir);
        applyContactSheetResultToActiveRequest(sheetResult);
        qCInfo(DolphinAiDebug) << "Prepared contact sheets:" << sheetResult.sheetFiles.size() << "sheets (" << sheetResult.indexedImageCount << "/"
                               << sheetResult.totalImageCount << "photos) in" << m_contactSheetElapsedTimer.elapsed() << "ms at" << sheetResult.outputDir;
        Q_EMIT progressUpdated(i18np("Prepared 1 contact sheet (%2 photos). Starting agent...",
                                     "Prepared %1 contact sheets (%2 photos). Starting agent...",
                                     sheetResult.sheetFiles.size(),
                                     sheetResult.indexedImageCount));
    } else {
        qCInfo(DolphinAiDebug) << "Contact sheets skipped (" << sheetResult.totalImageCount << "images found in" << m_contactSheetElapsedTimer.elapsed()
                               << "ms)";
        m_cachedContactSheetTempDir.reset();
        m_pendingContactSheetTempDir.reset();
    }

    launchProcess();
}

void AiAgentRunner::launchProcess()
{
    if (!m_running || !m_activeAdapter) {
        return;
    }

    const AiAgentInvocation invocation = m_activeAdapter->buildInvocation(m_activeRequest);
    if (invocation.program.trimmed().isEmpty()) {
        qCWarning(DolphinAiDebug) << "Failed to launch AI agent: empty program from adapter" << m_activeAdapter->id();
        cleanupRun();
        Q_EMIT failed(i18n("No AI agent executable configured."), QString());
        return;
    }

    m_activeProgram = invocation.program;
    m_activeStdinData = invocation.stdinData;

    qCInfo(DolphinAiDebug) << "Launching agent process:" << invocation.program << summarizeArgumentsForLog(invocation.arguments);
    qCDebug(DolphinAiDebug) << "Full agent arguments:" << invocation.arguments;

    m_process = new QProcess(this);
    if (!m_activeRequest.workingDirectory.isEmpty() && QDir(m_activeRequest.workingDirectory).exists()) {
        m_process->setWorkingDirectory(m_activeRequest.workingDirectory);
    }

    connect(m_process, &QProcess::started, this, &AiAgentRunner::onProcessStarted);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &AiAgentRunner::onReadyReadStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError, this, &AiAgentRunner::onReadyReadStandardError);
    connect(m_process, &QProcess::errorOccurred, this, &AiAgentRunner::onProcessErrorOccurred);
    connect(m_process, &QProcess::finished, this, &AiAgentRunner::onProcessFinished);

    m_process->start(invocation.program, invocation.arguments);
}

void AiAgentRunner::applyContactSheetResultToActiveRequest(const AiContactSheetGenerator::Result &result)
{
    if (!result.isValid()) {
        return;
    }
    m_activeRequest.contactSheetsDir = result.outputDir;
    m_activeRequest.contactSheetFiles = result.sheetFiles;
    m_activeRequest.contactSheetManifestFile = result.manifestFile;
    m_activeRequest.contactSheetImageCount = result.indexedImageCount;
    m_activeRequest.totalImageCount = result.totalImageCount;
}

bool AiAgentRunner::matchesContactSheetCache(const AiSearchRequest &request) const
{
    if (!m_hasContactSheetCache) {
        return false;
    }
    if (m_cachedContactSheetDirKey != request.workingDirectory || m_cachedContactSheetRecursive != request.recursive
        || m_cachedContactSheetSelectedFiles != request.selectedFiles) {
        return false;
    }
    if (m_cachedContactSheetResult.isValid() && (!m_cachedContactSheetTempDir || !QDir(m_cachedContactSheetTempDir->path()).exists())) {
        return false;
    }
    return true;
}

void AiAgentRunner::clearContactSheetCache()
{
    m_hasContactSheetCache = false;
    m_cachedContactSheetDirKey.clear();
    m_cachedContactSheetRecursive = true;
    m_cachedContactSheetSelectedFiles.clear();
    m_cachedContactSheetResult = {};
    m_cachedContactSheetTempDir.reset();
}

void AiAgentRunner::cancel()
{
    if (!m_running || m_cancelled) {
        return;
    }

    m_cancelled = true;
    m_timeoutTimer.stop();

    if (m_generatingContactSheets && m_contactSheetCancelFlag) {
        m_contactSheetCancelFlag->store(true, std::memory_order_relaxed);
        return;
    }

    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        m_killTimer.start(kCancelKillDelayMs);
    }
}

void AiAgentRunner::resetSession()
{
    m_currentSessionId.clear();
    m_conversationHistory.clear();
    clearContactSheetCache();
}

QString AiAgentRunner::currentSessionId() const
{
    return m_currentSessionId;
}

QList<AiConversationTurn> AiAgentRunner::conversationHistory() const
{
    return m_conversationHistory;
}

void AiAgentRunner::onProcessStarted()
{
    if (!m_process) {
        return;
    }

    if (m_cancelled || m_timedOut) {
        m_process->terminate();
        if (!m_killTimer.isActive()) {
            m_killTimer.start(kCancelKillDelayMs);
        }
        return;
    }

    if (!m_activeStdinData.isEmpty()) {
        m_process->write(m_activeStdinData);
    }
    m_process->closeWriteChannel();

    qCInfo(DolphinAiDebug) << "Agent process started, pid=" << m_process->processId();
    Q_EMIT started();
}

void AiAgentRunner::onReadyReadStandardOutput()
{
    if (!m_process) {
        return;
    }

    const QByteArray chunk = m_process->readAllStandardOutput();
    if (chunk.isEmpty()) {
        return;
    }

    m_rawStdout.append(chunk);
    m_stdoutBuffer.append(chunk);

    int newlineIdx = m_stdoutBuffer.indexOf('\n');
    while (newlineIdx >= 0) {
        QByteArray line = m_stdoutBuffer.left(newlineIdx);
        m_stdoutBuffer.remove(0, newlineIdx + 1);
        if (line.endsWith('\r')) {
            line.chop(1);
        }
        processStdoutLine(line);
        newlineIdx = m_stdoutBuffer.indexOf('\n');
    }
}

void AiAgentRunner::onReadyReadStandardError()
{
    if (!m_process) {
        return;
    }

    const QByteArray chunk = m_process->readAllStandardError();
    if (!chunk.isEmpty()) {
        m_stderrBuffer.append(chunk);
        qCDebug(DolphinAiDebug) << "Agent stderr:" << QString::fromUtf8(chunk).trimmed();
    }
}

void AiAgentRunner::onProcessErrorOccurred(QProcess::ProcessError error)
{
    // FailedToStart does not emit QProcess::finished(), so handle termination here.
    // Other errors (e.g. Crashed) will still emit QProcess::finished().
    if (error != QProcess::FailedToStart) {
        return;
    }

    const bool wasCancelled = m_cancelled;
    const QString program = m_activeProgram;
    const QString errorString = m_process ? m_process->errorString() : QString();

    cleanupRun();

    if (wasCancelled) {
        Q_EMIT cancelled();
    } else {
        Q_EMIT failed(i18n("Failed to start AI agent '%1'.", program), errorString);
    }
}

void AiAgentRunner::onProcessFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
    // Drain any buffered output emitted just before process exit.
    onReadyReadStandardOutput();
    onReadyReadStandardError();

    if (!m_stdoutBuffer.isEmpty()) {
        QByteArray trailing = m_stdoutBuffer;
        m_stdoutBuffer.clear();
        if (trailing.endsWith('\r')) {
            trailing.chop(1);
        }
        processStdoutLine(trailing);
    }

    const bool wasCancelled = m_cancelled;
    const bool wasTimedOut = m_timedOut;
    const AiSearchRequest completedRequest = m_activeRequest;
    const QByteArray rawStdout = m_rawStdout;
    const QString stderrText = QString::fromUtf8(m_stderrBuffer).trimmed();
    const QString accumulatedPartialText = m_accumulatedPartialText;
    const QString finalResultText = m_finalResultText;
    const bool hasFinalResult = m_hasFinalResult;
    const QString streamErrorMessage = m_streamErrorMessage;

    cleanupRun();

    if (wasCancelled) {
        qCInfo(DolphinAiDebug) << "AI search cancelled after" << m_runElapsedTimer.elapsed() << "ms";
        Q_EMIT cancelled();
        return;
    }

    if (wasTimedOut) {
        qCWarning(DolphinAiDebug) << "AI search timed out after" << m_timeoutMs << "ms";
        const QString details = stderrText.isEmpty() ? i18n("The AI agent process did not finish within %1 ms and was terminated.", m_timeoutMs) : stderrText;
        Q_EMIT failed(i18n("AI agent timed out after %1 ms.", m_timeoutMs), details);
        return;
    }

    if (exitStatus != QProcess::NormalExit || exitCode != 0) {
        QString errorMessage;
        if (!streamErrorMessage.isEmpty()) {
            errorMessage = streamErrorMessage;
        } else if (exitStatus != QProcess::NormalExit) {
            errorMessage = i18n("AI agent process crashed.");
        } else {
            errorMessage = i18n("AI agent exited with code %1.", exitCode);
        }

        const QString details = buildErrorDetails(exitCode, exitStatus, stderrText, rawStdout);
        qCWarning(DolphinAiDebug) << "AI search failed in" << m_runElapsedTimer.elapsed() << "ms:" << errorMessage << details.left(300);
        Q_EMIT failed(errorMessage, details);
        return;
    }

    if (!streamErrorMessage.isEmpty() && !hasFinalResult) {
        const QString details = stderrText.isEmpty() ? streamErrorMessage : stderrText;
        qCWarning(DolphinAiDebug) << "AI search reported stream error in" << m_runElapsedTimer.elapsed() << "ms:" << streamErrorMessage;
        Q_EMIT failed(streamErrorMessage, details);
        return;
    }

    QString finalRawText;
    if (hasFinalResult && !finalResultText.isEmpty()) {
        finalRawText = finalResultText;
    } else if (!accumulatedPartialText.isEmpty()) {
        finalRawText = accumulatedPartialText;
    } else {
        finalRawText = QString::fromUtf8(rawStdout);
    }

    AiSearchResult result = parseAiSearchResult(finalRawText, completedRequest);
    if (result.sessionId.isEmpty() && !m_currentSessionId.isEmpty()) {
        result.sessionId = m_currentSessionId;
    } else if (!result.sessionId.isEmpty()) {
        m_currentSessionId = result.sessionId;
    }

    qCInfo(DolphinAiDebug) << "AI search finished in" << m_runElapsedTimer.elapsed() << "ms:"
                           << "structured=" << result.isStructured << "matches=" << result.matches.size() << "sessionId=" << result.sessionId
                           << "summary=" << result.summary.left(160);

    m_conversationHistory.append(AiConversationTurn{
        completedRequest.prompt,
        result.summary,
        static_cast<int>(result.matches.size()),
    });

    Q_EMIT finished(result);
}

void AiAgentRunner::onTimeout()
{
    if (!m_running || m_cancelled || m_timedOut) {
        return;
    }

    m_timedOut = true;

    if (m_generatingContactSheets && m_contactSheetCancelFlag) {
        m_contactSheetCancelFlag->store(true, std::memory_order_relaxed);
        return;
    }

    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        m_killTimer.start(kCancelKillDelayMs);
    }
}

void AiAgentRunner::onKillTimeout()
{
    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->kill();
    }
}

void AiAgentRunner::processStdoutLine(const QByteArray &line)
{
    if (line.trimmed().isEmpty() || !m_activeAdapter) {
        return;
    }

    qCDebug(DolphinAiDebug) << "Agent stdout:" << QString::fromUtf8(line.left(500));

    const std::optional<AiStreamEvent> maybeEvent = m_activeAdapter->parseStreamLine(line);
    if (!maybeEvent.has_value()) {
        return;
    }

    const AiStreamEvent &event = *maybeEvent;
    if (!event.sessionId.isEmpty()) {
        if (m_currentSessionId != event.sessionId) {
            qCInfo(DolphinAiDebug) << "Agent session ID:" << event.sessionId;
        }
        m_currentSessionId = event.sessionId;
    }

    switch (event.type) {
    case AiStreamEvent::Type::SessionId:
        break;
    case AiStreamEvent::Type::Progress:
        if (!event.text.isEmpty() && !m_cancelled && !m_timedOut) {
            qCInfo(DolphinAiDebug) << "Agent progress:" << event.text;
            Q_EMIT progressUpdated(event.text);
        }
        break;
    case AiStreamEvent::Type::PartialText:
        if (!event.text.isEmpty()) {
            m_accumulatedPartialText.append(event.text);
        }
        break;
    case AiStreamEvent::Type::FinalResult:
        qCInfo(DolphinAiDebug) << "Agent final result event received (structured=" << event.hasStructuredResult << ", chars=" << event.text.size() << ")";
        m_hasFinalResult = true;
        m_finalResultText = event.text;
        break;
    case AiStreamEvent::Type::Error:
        if (!event.text.isEmpty()) {
            qCWarning(DolphinAiDebug) << "Agent stream error event:" << event.text;
            m_streamErrorMessage = event.text;
        }
        break;
    }
}

void AiAgentRunner::cleanupRun()
{
    m_timeoutTimer.stop();
    m_killTimer.stop();

    if (m_process) {
        m_process->disconnect(this);
        m_process->deleteLater();
        m_process = nullptr;
    }

    m_running = false;
    m_cancelled = false;
    m_timedOut = false;
    m_generatingContactSheets = false;
    m_contactSheetCancelFlag.reset();
    m_pendingContactSheetTempDir.reset();
    m_activeAdapter = nullptr;
    m_activeRequest = {};
    m_activeProgram.clear();
    m_activeStdinData.clear();

    m_stdoutBuffer.clear();
    m_rawStdout.clear();
    m_stderrBuffer.clear();
    m_accumulatedPartialText.clear();
    m_finalResultText.clear();
    m_hasFinalResult = false;
    m_streamErrorMessage.clear();
}

QString AiAgentRunner::buildErrorDetails(int exitCode, QProcess::ExitStatus exitStatus, const QString &stderrText, const QByteArray &rawStdout) const
{
    QStringList parts;
    if (exitStatus == QProcess::CrashExit) {
        parts.append(i18n("Process terminated abnormally (exit code %1).", exitCode));
    } else {
        parts.append(i18n("Exit code: %1", exitCode));
    }

    if (!stderrText.isEmpty()) {
        parts.append(stderrText);
    } else {
        const QString stdoutText = QString::fromUtf8(rawStdout).trimmed();
        if (!stdoutText.isEmpty()) {
            parts.append(stdoutText.left(kMaxFallbackDetailsChars));
        }
    }

    return parts.join(QLatin1Char('\n'));
}

#include "moc_aiagentrunner.cpp"
