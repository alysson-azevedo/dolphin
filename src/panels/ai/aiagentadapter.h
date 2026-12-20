/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIAGENTADAPTER_H
#define AIAGENTADAPTER_H

#include "aiagenttypes.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

/**
 * @brief A single parsed event emitted from an AI agent CLI stream.
 */
struct AiStreamEvent {
    enum class Type {
        Progress,
        SessionId,
        PartialText,
        FinalResult,
        Error,
    };

    Type type = Type::Progress;
    QString text;
    QString sessionId;
    bool hasStructuredResult = false;
};

/**
 * @brief Process launch specification built by an AiAgentAdapter.
 */
struct AiAgentInvocation {
    QString program;
    QStringList arguments;
    QByteArray stdinData;
};

/**
 * @brief Abstract interface for a headless CLI AI agent backend.
 */
class AiAgentAdapter
{
public:
    using ExecutableResolver = std::function<QString(const QString &)>;

    explicit AiAgentAdapter(ExecutableResolver resolver = {});
    virtual ~AiAgentAdapter();

    virtual QString id() const = 0;
    virtual QString displayName() const = 0;
    virtual QString executableName() const = 0;

    virtual QString resolvedExecutablePath() const;
    virtual bool isAvailable() const;
    virtual void redetect();

    virtual bool supportsStreaming() const = 0;
    virtual bool supportsSessionResume() const = 0;
    virtual bool supportsJsonSchema() const = 0;

    virtual AiAgentInvocation buildInvocation(const AiSearchRequest &request) const = 0;
    virtual std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const = 0;

protected:
    QString resolveExecutable(const QString &name) const;
    QString programForInvocation() const;

private:
    ExecutableResolver m_resolver;
    mutable QString m_cachedExecutablePath;
    mutable bool m_detected = false;
};

class AgyAgentAdapter : public AiAgentAdapter
{
public:
    explicit AgyAgentAdapter(ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;
};

class ClaudeAgentAdapter : public AiAgentAdapter
{
public:
    explicit ClaudeAgentAdapter(ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;
};

class CodexAgentAdapter : public AiAgentAdapter
{
public:
    explicit CodexAgentAdapter(ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;
};

class GeminiAgentAdapter : public AiAgentAdapter
{
public:
    explicit GeminiAgentAdapter(ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;
};

class OpenCodeAgentAdapter : public AiAgentAdapter
{
public:
    explicit OpenCodeAgentAdapter(ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;
};

class CustomCliAgentAdapter : public AiAgentAdapter
{
public:
    explicit CustomCliAgentAdapter(ExecutableResolver resolver = {});
    CustomCliAgentAdapter(QString command, QString argsTemplate, ExecutableResolver resolver = {});

    QString id() const override;
    QString displayName() const override;
    QString executableName() const override;

    bool supportsStreaming() const override;
    bool supportsSessionResume() const override;
    bool supportsJsonSchema() const override;

    void setCommand(const QString &command);
    QString command() const;

    void setArgsTemplate(const QString &argsTemplate);
    QString argsTemplate() const;

    AiAgentInvocation buildInvocation(const AiSearchRequest &request) const override;
    std::optional<AiStreamEvent> parseStreamLine(const QByteArray &line) const override;

private:
    QString m_command;
    QString m_argsTemplate;
};

#endif // AIAGENTADAPTER_H
