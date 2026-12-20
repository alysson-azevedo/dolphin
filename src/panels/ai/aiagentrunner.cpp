/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagentrunner.h"

#include <KLocalizedString>

#include <QDir>

#include <algorithm>

namespace
{
constexpr int kCancelKillDelayMs = 2000;
constexpr int kDestructorWaitMs = 500;
constexpr int kMaxFallbackDetailsChars = 2000;
} // namespace

AiAgentRunner::AiAgentRunner(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<AiSearchResult>("AiSearchResult");

    m_timeoutTimer.setSingleShot(true);
    connect(&m_timeoutTimer, &QTimer::timeout, this, &AiAgentRunner::onTimeout);

    m_killTimer.setSingleShot(true);
    connect(&m_killTimer, &QTimer::timeout, this, &AiAgentRunner::onKillTimeout);
}

AiAgentRunner::~AiAgentRunner()
{
    m_timeoutTimer.stop();
    m_killTimer.stop();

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

    const AiAgentInvocation invocation = adapter->buildInvocation(effectiveRequest);
    if (invocation.program.trimmed().isEmpty()) {
        Q_EMIT failed(i18n("No AI agent executable configured."), QString());
        return false;
    }

    m_running = true;
    m_cancelled = false;
    m_timedOut = false;
    m_activeAdapter = adapter;
    m_activeRequest = effectiveRequest;
    m_activeProgram = invocation.program;
    m_activeStdinData = invocation.stdinData;

    m_stdoutBuffer.clear();
    m_rawStdout.clear();
    m_stderrBuffer.clear();
    m_accumulatedPartialText.clear();
    m_finalResultText.clear();
    m_hasFinalResult = false;
    m_streamErrorMessage.clear();

    m_process = new QProcess(this);
    if (!effectiveRequest.workingDirectory.isEmpty() && QDir(effectiveRequest.workingDirectory).exists()) {
        m_process->setWorkingDirectory(effectiveRequest.workingDirectory);
    }

    connect(m_process, &QProcess::started, this, &AiAgentRunner::onProcessStarted);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &AiAgentRunner::onReadyReadStandardOutput);
    connect(m_process, &QProcess::readyReadStandardError, this, &AiAgentRunner::onReadyReadStandardError);
    connect(m_process, &QProcess::errorOccurred, this, &AiAgentRunner::onProcessErrorOccurred);
    connect(m_process, &QProcess::finished, this, &AiAgentRunner::onProcessFinished);

    if (m_timeoutMs > 0) {
        m_timeoutTimer.start(m_timeoutMs);
    }

    m_process->start(invocation.program, invocation.arguments);
    return true;
}

void AiAgentRunner::cancel()
{
    if (!m_running || m_cancelled) {
        return;
    }

    m_cancelled = true;
    m_timeoutTimer.stop();

    if (m_process && m_process->state() != QProcess::NotRunning) {
        m_process->terminate();
        m_killTimer.start(kCancelKillDelayMs);
    }
}

void AiAgentRunner::resetSession()
{
    m_currentSessionId.clear();
    m_conversationHistory.clear();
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
        Q_EMIT cancelled();
        return;
    }

    if (wasTimedOut) {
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
        Q_EMIT failed(errorMessage, details);
        return;
    }

    if (!streamErrorMessage.isEmpty() && !hasFinalResult) {
        const QString details = stderrText.isEmpty() ? streamErrorMessage : stderrText;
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

    const std::optional<AiStreamEvent> maybeEvent = m_activeAdapter->parseStreamLine(line);
    if (!maybeEvent.has_value()) {
        return;
    }

    const AiStreamEvent &event = *maybeEvent;
    if (!event.sessionId.isEmpty()) {
        m_currentSessionId = event.sessionId;
    }

    switch (event.type) {
    case AiStreamEvent::Type::SessionId:
        break;
    case AiStreamEvent::Type::Progress:
        if (!event.text.isEmpty() && !m_cancelled && !m_timedOut) {
            Q_EMIT progressUpdated(event.text);
        }
        break;
    case AiStreamEvent::Type::PartialText:
        if (!event.text.isEmpty()) {
            m_accumulatedPartialText.append(event.text);
        }
        break;
    case AiStreamEvent::Type::FinalResult:
        m_hasFinalResult = true;
        m_finalResultText = event.text;
        break;
    case AiStreamEvent::Type::Error:
        if (!event.text.isEmpty()) {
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
