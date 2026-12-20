/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagentadapter.h"

#include <KShell>

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStandardPaths>

#include <utility>

namespace
{

QString defaultExecutableLookup(const QString &name)
{
    const QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }

    if (trimmed.contains(QLatin1Char('/')) || trimmed.contains(QLatin1Char('\\'))) {
        const QFileInfo info(trimmed);
        if (info.exists() && info.isFile() && info.isExecutable()) {
            return info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
        }
        return {};
    }

    return QStandardPaths::findExecutable(trimmed);
}

bool textLooksLikeStructuredJson(const QString &text)
{
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return false;
    }

    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
    if (error.error == QJsonParseError::NoError && doc.isObject()) {
        const QJsonObject obj = doc.object();
        return obj.contains(QLatin1String("summary")) || obj.contains(QLatin1String("matches")) || obj.contains(QLatin1String("actions"));
    }
    return false;
}

std::optional<AiStreamEvent> parseClaudeStyleStreamLine(const QByteArray &line)
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = QString::fromUtf8(trimmed);
        return event;
    }

    const QJsonObject obj = doc.object();
    const QString type = obj.value(QLatin1String("type")).toString();
    const QString sessionId =
        obj.contains(QLatin1String("session_id")) ? obj.value(QLatin1String("session_id")).toString() : obj.value(QLatin1String("sessionId")).toString();

    if (type == QLatin1String("system")) {
        if (!sessionId.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::SessionId;
            event.sessionId = sessionId;
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("assistant")) {
        const QJsonObject message = obj.value(QLatin1String("message")).toObject();
        const QJsonArray content = message.value(QLatin1String("content")).toArray();
        QStringList textParts;
        QString toolProgress;
        for (const QJsonValue &blockVal : content) {
            const QJsonObject block = blockVal.toObject();
            const QString blockType = block.value(QLatin1String("type")).toString();
            if (blockType == QLatin1String("text")) {
                const QString text = block.value(QLatin1String("text")).toString();
                if (!text.isEmpty()) {
                    textParts.append(text);
                }
            } else if (blockType == QLatin1String("tool_use")) {
                const QString toolName = block.value(QLatin1String("name")).toString();
                if (!toolName.isEmpty()) {
                    toolProgress = QStringLiteral("Using tool: %1").arg(toolName);
                }
            }
        }

        if (!textParts.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::PartialText;
            event.text = textParts.join(QLatin1Char('\n'));
            event.sessionId = sessionId;
            event.hasStructuredResult = textLooksLikeStructuredJson(event.text);
            return event;
        }
        if (!toolProgress.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::Progress;
            event.text = toolProgress;
            event.sessionId = sessionId;
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("stream_event") || type == QLatin1String("content_block_delta")) {
        const QJsonObject inner = obj.contains(QLatin1String("event")) ? obj.value(QLatin1String("event")).toObject() : obj;
        const QJsonObject delta = inner.value(QLatin1String("delta")).toObject();
        const QString deltaText = delta.value(QLatin1String("text")).toString();
        if (!deltaText.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::PartialText;
            event.text = deltaText;
            event.sessionId = sessionId;
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("result")) {
        const bool isError = obj.value(QLatin1String("is_error")).toBool(false);
        AiStreamEvent event;
        event.sessionId = sessionId;
        if (isError) {
            event.type = AiStreamEvent::Type::Error;
            event.text = obj.value(QLatin1String("result")).toString();
            if (event.text.isEmpty()) {
                event.text = obj.value(QLatin1String("error")).toString();
            }
            return event;
        }

        event.type = AiStreamEvent::Type::FinalResult;
        if (obj.value(QLatin1String("structured_output")).isObject()) {
            event.text = QString::fromUtf8(QJsonDocument(obj.value(QLatin1String("structured_output")).toObject()).toJson(QJsonDocument::Compact));
            event.hasStructuredResult = true;
        } else {
            event.text = obj.value(QLatin1String("result")).toString();
            event.hasStructuredResult = textLooksLikeStructuredJson(event.text);
        }
        return event;
    }

    if (type == QLatin1String("error")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Error;
        event.sessionId = sessionId;
        if (obj.value(QLatin1String("error")).isObject()) {
            event.text = obj.value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
        } else {
            event.text = obj.value(QLatin1String("message")).toString();
            if (event.text.isEmpty()) {
                event.text = obj.value(QLatin1String("error")).toString();
            }
        }
        return event;
    }

    if (!sessionId.isEmpty()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::SessionId;
        event.sessionId = sessionId;
        return event;
    }

    return std::nullopt;
}

} // namespace

AiAgentAdapter::AiAgentAdapter(ExecutableResolver resolver)
    : m_resolver(std::move(resolver))
{
}

AiAgentAdapter::~AiAgentAdapter() = default;

QString AiAgentAdapter::resolveExecutable(const QString &name) const
{
    if (name.trimmed().isEmpty()) {
        return {};
    }
    if (m_resolver) {
        return m_resolver(name);
    }
    return defaultExecutableLookup(name);
}

QString AiAgentAdapter::resolvedExecutablePath() const
{
    if (!m_detected) {
        m_cachedExecutablePath = resolveExecutable(executableName());
        m_detected = true;
    }
    return m_cachedExecutablePath;
}

bool AiAgentAdapter::isAvailable() const
{
    return !resolvedExecutablePath().isEmpty();
}

void AiAgentAdapter::redetect()
{
    m_cachedExecutablePath = resolveExecutable(executableName());
    m_detected = true;
}

QString AiAgentAdapter::programForInvocation() const
{
    const QString resolved = resolvedExecutablePath();
    return resolved.isEmpty() ? executableName() : resolved;
}

// --- AgyAgentAdapter ---

AgyAgentAdapter::AgyAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

QString AgyAgentAdapter::id() const
{
    return QStringLiteral("agy");
}

QString AgyAgentAdapter::displayName() const
{
    return QStringLiteral("Antigravity (agy)");
}

QString AgyAgentAdapter::executableName() const
{
    return QStringLiteral("agy");
}

bool AgyAgentAdapter::supportsStreaming() const
{
    return true;
}

bool AgyAgentAdapter::supportsSessionResume() const
{
    return true;
}

bool AgyAgentAdapter::supportsJsonSchema() const
{
    return true;
}

AiAgentInvocation AgyAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();
    invocation.arguments = {
        QStringLiteral("--output-format"),
        QStringLiteral("stream-json"),
        QStringLiteral("--mode"),
        QStringLiteral("plan"),
        QStringLiteral("--sandbox"),
        QStringLiteral("--dangerously-skip-permissions"),
        QStringLiteral("--json-schema"),
        aiSearchResultJsonSchema(),
    };
    if (!request.contactSheetsDir.isEmpty()) {
        invocation.arguments << QStringLiteral("--add-dir") << request.contactSheetsDir;
    }
    if (!request.sessionId.isEmpty()) {
        invocation.arguments << QStringLiteral("--resume") << request.sessionId;
    }
    invocation.arguments << QStringLiteral("--print=%1").arg(buildAiSearchPrompt(request, request.sessionId.isEmpty()));
    return invocation;
}

std::optional<AiStreamEvent> AgyAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = QString::fromUtf8(trimmed);
        return event;
    }

    const QJsonObject obj = doc.object();
    if (!obj.contains(QLatin1String("event"))) {
        return parseClaudeStyleStreamLine(trimmed);
    }

    const QString eventType = obj.value(QLatin1String("event")).toString();
    QString conversationId = obj.value(QLatin1String("conversation_id")).toString();

    if (eventType == QLatin1String("init")) {
        if (!conversationId.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::SessionId;
            event.sessionId = conversationId;
            return event;
        }
        return std::nullopt;
    }

    if (eventType == QLatin1String("step_update")) {
        const QJsonObject step = obj.value(QLatin1String("step_update")).toObject();
        if (conversationId.isEmpty()) {
            conversationId = step.value(QLatin1String("conversation_id")).toString();
        }
        const QString stepType = step.value(QLatin1String("step_type")).toString();
        const QString state = step.value(QLatin1String("state")).toString();

        if (stepType == QLatin1String("agent_response")) {
            const QString delta = step.value(QLatin1String("text_delta")).toString();
            if (!delta.isEmpty()) {
                AiStreamEvent event;
                event.type = AiStreamEvent::Type::PartialText;
                event.text = delta;
                event.sessionId = conversationId;
                event.hasStructuredResult = textLooksLikeStructuredJson(delta);
                return event;
            }
            return std::nullopt;
        }

        if ((stepType == QLatin1String("tool") || stepType == QLatin1String("subagent")) && state == QLatin1String("ACTIVE")) {
            const QString toolName = step.value(QLatin1String("tool_name")).toString();
            const QString detail = !step.value(QLatin1String("tool_summary")).toString().isEmpty()
                ? step.value(QLatin1String("tool_summary")).toString()
                : (!step.value(QLatin1String("title")).toString().isEmpty() ? step.value(QLatin1String("title")).toString()
                                                                            : step.value(QLatin1String("summary")).toString());
            if (!toolName.isEmpty()) {
                AiStreamEvent event;
                event.type = AiStreamEvent::Type::Progress;
                event.text = detail.isEmpty() ? QStringLiteral("Using tool: %1").arg(toolName) : QStringLiteral("Using tool: %1 (%2)").arg(toolName, detail);
                event.sessionId = conversationId;
                return event;
            }
        }

        return std::nullopt;
    }

    if (eventType == QLatin1String("result")) {
        const QJsonObject resultObj = obj.value(QLatin1String("result")).toObject();
        if (conversationId.isEmpty()) {
            conversationId = resultObj.value(QLatin1String("conversation_id")).toString();
        }
        const QString status = resultObj.value(QLatin1String("status")).toString().toUpper();
        if (status == QLatin1String("ERROR") || status == QLatin1String("FAILED")) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::Error;
            event.sessionId = conversationId;
            event.text = resultObj.value(QLatin1String("error")).toString();
            if (event.text.isEmpty()) {
                event.text = resultObj.value(QLatin1String("message")).toString();
            }
            if (event.text.isEmpty()) {
                event.text = resultObj.value(QLatin1String("response")).toString();
            }
            return event;
        }

        if (resultObj.value(QLatin1String("structured_output")).isObject()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::FinalResult;
            event.sessionId = conversationId;
            event.text = QString::fromUtf8(QJsonDocument(resultObj.value(QLatin1String("structured_output")).toObject()).toJson(QJsonDocument::Compact));
            event.hasStructuredResult = true;
            return event;
        }

        const QString responseText = resultObj.value(QLatin1String("response")).toString();
        if (!responseText.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::FinalResult;
            event.sessionId = conversationId;
            event.text = responseText;
            event.hasStructuredResult = textLooksLikeStructuredJson(responseText);
            return event;
        }

        const QJsonArray deniedActions = resultObj.value(QLatin1String("denied_actions")).toArray();
        if (!deniedActions.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::Error;
            event.sessionId = conversationId;
            event.text = QStringLiteral("AI agent could not run required inspection tools because permissions were denied in headless mode.");
            return event;
        }

        return std::nullopt;
    }

    if (eventType == QLatin1String("error")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Error;
        event.sessionId = conversationId;
        if (obj.value(QLatin1String("error")).isObject()) {
            event.text = obj.value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
        } else {
            event.text = obj.value(QLatin1String("message")).toString();
            if (event.text.isEmpty()) {
                event.text = obj.value(QLatin1String("error")).toString();
            }
        }
        return event;
    }

    if (!conversationId.isEmpty()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::SessionId;
        event.sessionId = conversationId;
        return event;
    }

    return std::nullopt;
}

// --- ClaudeAgentAdapter ---

ClaudeAgentAdapter::ClaudeAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

QString ClaudeAgentAdapter::id() const
{
    return QStringLiteral("claude");
}

QString ClaudeAgentAdapter::displayName() const
{
    return QStringLiteral("Claude Code");
}

QString ClaudeAgentAdapter::executableName() const
{
    return QStringLiteral("claude");
}

bool ClaudeAgentAdapter::supportsStreaming() const
{
    return true;
}

bool ClaudeAgentAdapter::supportsSessionResume() const
{
    return true;
}

bool ClaudeAgentAdapter::supportsJsonSchema() const
{
    return true;
}

AiAgentInvocation ClaudeAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();
    invocation.arguments = {
        QStringLiteral("-p"),
        QStringLiteral("--output-format"),
        QStringLiteral("stream-json"),
        QStringLiteral("--verbose"),
        QStringLiteral("--permission-mode"),
        QStringLiteral("plan"),
        QStringLiteral("--json-schema"),
        aiSearchResultJsonSchema(),
    };
    if (!request.contactSheetsDir.isEmpty()) {
        invocation.arguments << QStringLiteral("--add-dir") << request.contactSheetsDir;
    }
    if (!request.sessionId.isEmpty()) {
        invocation.arguments << QStringLiteral("--resume") << request.sessionId;
    }
    invocation.arguments << buildAiSearchPrompt(request, request.sessionId.isEmpty());
    return invocation;
}

std::optional<AiStreamEvent> ClaudeAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    return parseClaudeStyleStreamLine(line);
}

// --- CodexAgentAdapter ---

CodexAgentAdapter::CodexAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

QString CodexAgentAdapter::id() const
{
    return QStringLiteral("codex");
}

QString CodexAgentAdapter::displayName() const
{
    return QStringLiteral("Codex CLI");
}

QString CodexAgentAdapter::executableName() const
{
    return QStringLiteral("codex");
}

bool CodexAgentAdapter::supportsStreaming() const
{
    return true;
}

bool CodexAgentAdapter::supportsSessionResume() const
{
    return false;
}

bool CodexAgentAdapter::supportsJsonSchema() const
{
    return false;
}

AiAgentInvocation CodexAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();
    invocation.arguments = {
        QStringLiteral("exec"),
        QStringLiteral("--json"),
        QStringLiteral("--sandbox"),
        QStringLiteral("read-only"),
        QStringLiteral("--skip-git-repo-check"),
    };
    if (!request.contactSheetsDir.isEmpty()) {
        invocation.arguments << QStringLiteral("--add-dir") << request.contactSheetsDir;
    }
    invocation.arguments << buildAiSearchPrompt(request, true);
    return invocation;
}

std::optional<AiStreamEvent> CodexAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = QString::fromUtf8(trimmed);
        return event;
    }

    const QJsonObject obj = doc.object();
    const QString type = obj.value(QLatin1String("type")).toString();

    if (type == QLatin1String("thread.started")) {
        const QString threadId = obj.value(QLatin1String("thread_id")).toString();
        if (!threadId.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::SessionId;
            event.sessionId = threadId;
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("item.completed")) {
        const QJsonObject item = obj.value(QLatin1String("item")).toObject();
        const QString itemType = item.value(QLatin1String("type")).toString();
        if (itemType == QLatin1String("agent_message") || itemType == QLatin1String("message")) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::FinalResult;
            event.text = item.value(QLatin1String("text")).toString();
            event.hasStructuredResult = textLooksLikeStructuredJson(event.text);
            return event;
        }

        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = item.value(QLatin1String("command")).toString();
        if (event.text.isEmpty()) {
            event.text = item.value(QLatin1String("text")).toString();
        }
        if (event.text.isEmpty()) {
            event.text = itemType;
        }
        return event;
    }

    if (type == QLatin1String("item.started") || type == QLatin1String("turn.started")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = type;
        return event;
    }

    if (type == QLatin1String("error") || type == QLatin1String("turn.failed")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Error;
        if (obj.value(QLatin1String("error")).isObject()) {
            event.text = obj.value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
        } else {
            event.text = obj.value(QLatin1String("message")).toString();
        }
        return event;
    }

    return std::nullopt;
}

// --- GeminiAgentAdapter ---

GeminiAgentAdapter::GeminiAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

QString GeminiAgentAdapter::id() const
{
    return QStringLiteral("gemini");
}

QString GeminiAgentAdapter::displayName() const
{
    return QStringLiteral("Gemini CLI");
}

QString GeminiAgentAdapter::executableName() const
{
    return QStringLiteral("gemini");
}

bool GeminiAgentAdapter::supportsStreaming() const
{
    return true;
}

bool GeminiAgentAdapter::supportsSessionResume() const
{
    return false;
}

bool GeminiAgentAdapter::supportsJsonSchema() const
{
    return false;
}

AiAgentInvocation GeminiAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();
    invocation.arguments = {
        QStringLiteral("-p"),
        buildAiSearchPrompt(request, true),
        QStringLiteral("--output-format"),
        QStringLiteral("stream-json"),
    };
    return invocation;
}

std::optional<AiStreamEvent> GeminiAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = QString::fromUtf8(trimmed);
        return event;
    }

    const QJsonObject obj = doc.object();
    const QString type = obj.value(QLatin1String("type")).toString();
    const QString sessionId = obj.value(QLatin1String("session_id")).toString();

    if (type == QLatin1String("init")) {
        if (!sessionId.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::SessionId;
            event.sessionId = sessionId;
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("message")) {
        if (obj.value(QLatin1String("role")).toString() == QLatin1String("assistant")) {
            AiStreamEvent event;
            const bool isDelta = obj.value(QLatin1String("delta")).toBool(false);
            event.type = isDelta ? AiStreamEvent::Type::PartialText : AiStreamEvent::Type::FinalResult;
            event.text = obj.value(QLatin1String("content")).toString();
            event.sessionId = sessionId;
            event.hasStructuredResult = textLooksLikeStructuredJson(event.text);
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("tool_use") || type == QLatin1String("tool_result")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = obj.value(QLatin1String("tool_name")).toString();
        if (event.text.isEmpty()) {
            event.text = type;
        }
        event.sessionId = sessionId;
        return event;
    }

    if (type == QLatin1String("result")) {
        if (obj.value(QLatin1String("status")).toString() == QLatin1String("error")) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::Error;
            event.text = obj.value(QLatin1String("error")).toString();
            event.sessionId = sessionId;
            return event;
        }
        const QString responseText =
            obj.contains(QLatin1String("response")) ? obj.value(QLatin1String("response")).toString() : obj.value(QLatin1String("result")).toString();
        if (!responseText.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::FinalResult;
            event.text = responseText;
            event.sessionId = sessionId;
            event.hasStructuredResult = textLooksLikeStructuredJson(responseText);
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("error")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Error;
        event.text = obj.value(QLatin1String("message")).toString();
        event.sessionId = sessionId;
        return event;
    }

    return std::nullopt;
}

// --- OpenCodeAgentAdapter ---

OpenCodeAgentAdapter::OpenCodeAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

QString OpenCodeAgentAdapter::id() const
{
    return QStringLiteral("opencode");
}

QString OpenCodeAgentAdapter::displayName() const
{
    return QStringLiteral("OpenCode");
}

QString OpenCodeAgentAdapter::executableName() const
{
    return QStringLiteral("opencode");
}

bool OpenCodeAgentAdapter::supportsStreaming() const
{
    return true;
}

bool OpenCodeAgentAdapter::supportsSessionResume() const
{
    return true;
}

bool OpenCodeAgentAdapter::supportsJsonSchema() const
{
    return false;
}

AiAgentInvocation OpenCodeAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();
    invocation.arguments = {
        QStringLiteral("run"),
        QStringLiteral("--format"),
        QStringLiteral("json"),
    };
    if (!request.sessionId.isEmpty()) {
        invocation.arguments << QStringLiteral("--session") << request.sessionId;
    }
    invocation.arguments << buildAiSearchPrompt(request, request.sessionId.isEmpty());
    return invocation;
}

std::optional<AiStreamEvent> OpenCodeAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(trimmed, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = QString::fromUtf8(trimmed);
        return event;
    }

    const QJsonObject obj = doc.object();
    const QString type = obj.value(QLatin1String("type")).toString();
    const QString sessionId =
        obj.contains(QLatin1String("sessionID")) ? obj.value(QLatin1String("sessionID")).toString() : obj.value(QLatin1String("session_id")).toString();

    if (type == QLatin1String("text")) {
        const QJsonObject part = obj.value(QLatin1String("part")).toObject();
        const QString text = part.contains(QLatin1String("text")) ? part.value(QLatin1String("text")).toString() : obj.value(QLatin1String("text")).toString();
        if (!text.isEmpty()) {
            AiStreamEvent event;
            event.type = AiStreamEvent::Type::FinalResult;
            event.text = text;
            event.sessionId = sessionId;
            event.hasStructuredResult = textLooksLikeStructuredJson(text);
            return event;
        }
        return std::nullopt;
    }

    if (type == QLatin1String("step_start") || type == QLatin1String("tool_use") || type == QLatin1String("step_finish")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Progress;
        event.text = type;
        event.sessionId = sessionId;
        return event;
    }

    if (type == QLatin1String("error")) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::Error;
        event.sessionId = sessionId;
        if (obj.value(QLatin1String("error")).isObject()) {
            event.text = obj.value(QLatin1String("error")).toObject().value(QLatin1String("message")).toString();
        } else {
            event.text = obj.value(QLatin1String("message")).toString();
        }
        return event;
    }

    if (!sessionId.isEmpty()) {
        AiStreamEvent event;
        event.type = AiStreamEvent::Type::SessionId;
        event.sessionId = sessionId;
        return event;
    }

    return std::nullopt;
}

// --- CustomCliAgentAdapter ---

CustomCliAgentAdapter::CustomCliAgentAdapter(ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
{
}

CustomCliAgentAdapter::CustomCliAgentAdapter(QString command, QString argsTemplate, ExecutableResolver resolver)
    : AiAgentAdapter(std::move(resolver))
    , m_command(std::move(command))
    , m_argsTemplate(std::move(argsTemplate))
{
}

QString CustomCliAgentAdapter::id() const
{
    return QStringLiteral("custom");
}

QString CustomCliAgentAdapter::displayName() const
{
    return QStringLiteral("Custom CLI");
}

QString CustomCliAgentAdapter::executableName() const
{
    return m_command.trimmed();
}

bool CustomCliAgentAdapter::supportsStreaming() const
{
    return false;
}

bool CustomCliAgentAdapter::supportsSessionResume() const
{
    return false;
}

bool CustomCliAgentAdapter::supportsJsonSchema() const
{
    return false;
}

void CustomCliAgentAdapter::setCommand(const QString &command)
{
    m_command = command;
    redetect();
}

QString CustomCliAgentAdapter::command() const
{
    return m_command;
}

void CustomCliAgentAdapter::setArgsTemplate(const QString &argsTemplate)
{
    m_argsTemplate = argsTemplate;
}

QString CustomCliAgentAdapter::argsTemplate() const
{
    return m_argsTemplate;
}

AiAgentInvocation CustomCliAgentAdapter::buildInvocation(const AiSearchRequest &request) const
{
    AiAgentInvocation invocation;
    invocation.program = programForInvocation();

    const QString fullPrompt = buildAiSearchPrompt(request, true);
    bool promptSubstituted = false;

    KShell::Errors splitError = KShell::NoError;
    const QStringList tokens = KShell::splitArgs(m_argsTemplate, KShell::NoOptions, &splitError);
    if (splitError == KShell::NoError) {
        for (QString token : tokens) {
            if (token.contains(QLatin1String("{prompt}"))) {
                token.replace(QLatin1String("{prompt}"), fullPrompt);
                promptSubstituted = true;
            }
            if (token.contains(QLatin1String("{cwd}"))) {
                token.replace(QLatin1String("{cwd}"), request.workingDirectory);
            }
            invocation.arguments.append(token);
        }
    }

    if (!promptSubstituted) {
        invocation.stdinData = fullPrompt.toUtf8();
    }

    return invocation;
}

std::optional<AiStreamEvent> CustomCliAgentAdapter::parseStreamLine(const QByteArray &line) const
{
    const QByteArray trimmed = line.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }

    const QString text = QString::fromUtf8(trimmed);
    AiStreamEvent event;
    if (textLooksLikeStructuredJson(text)) {
        event.type = AiStreamEvent::Type::FinalResult;
        event.hasStructuredResult = true;
    } else {
        event.type = AiStreamEvent::Type::PartialText;
    }
    event.text = text;
    return event;
}
