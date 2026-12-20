/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AIAGENTTYPES_H
#define AIAGENTTYPES_H

#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

/**
 * @brief Summary of a previous turn in an AI search conversation.
 *
 * Used as condensed context when an agent CLI does not support native session
 * resumption (e.g. via --resume).
 */
struct AiConversationTurn {
    QString prompt;
    QString summary;
    int matchCount = 0;
};

/**
 * @brief Input parameters for an AI-assisted search request.
 */
struct AiSearchRequest {
    QString prompt;
    QString workingDirectory;
    bool recursive = true;
    QStringList selectedFiles;
    QString sessionId;
    QList<AiConversationTurn> conversationHistory;

    // Optional pre-generated photo contact sheets (stored outside workingDirectory, e.g. /tmp)
    QString contactSheetsDir;
    QStringList contactSheetFiles;
    QString contactSheetManifestFile;
    int contactSheetImageCount = 0;
    int totalImageCount = 0;
};

/**
 * @brief A validated filesystem item returned by an AI search.
 */
struct AiSearchMatch {
    QString path;
    QUrl url;
    QString reason;
};

/**
 * @brief A planned filesystem action proposed by the AI (reserved for Phase 2).
 */
struct AiPlannedAction {
    enum class Type {
        Mkdir,
        Move,
        Copy,
        Rename,
    };

    Type type = Type::Move;
    QString source;
    QString destination;
    QString reason;
};

/**
 * @brief Structured result parsed from an AI agent's output.
 */
struct AiSearchResult {
    QString summary;
    QList<AiSearchMatch> matches;
    QList<AiPlannedAction> actions;
    QString sessionId;
    QString rawText;
    bool isStructured = false;
};

/**
 * @brief Returns the compact JSON Schema string describing AiSearchResult.
 */
QString aiSearchResultJsonSchema();

/**
 * @brief Builds the full instruction + user prompt for an AI search request.
 *
 * @param request The search request containing directory, scope, selection, and prompt.
 * @param includeHistory When true, includes condensed conversationHistory in the prompt
 *        (useful when the agent does not support native session resumption).
 */
QString buildAiSearchPrompt(const AiSearchRequest &request, bool includeHistory = true);

/**
 * @brief Parses raw AI output into a validated AiSearchResult.
 *
 * Accepts raw JSON, JSON inside markdown code fences, or the last valid JSON
 * object embedded in text. Resolves relative paths against
 * request.workingDirectory, canonicalizes and deduplicates matches, checks
 * existence on disk, and enforces scope (selectedFiles, workingDirectory,
 * and recursive flag).
 */
AiSearchResult parseAiSearchResult(const QString &rawOutput, const AiSearchRequest &request);

/**
 * @brief Parses an action type string ("mkdir", "move", "copy", "rename").
 */
AiPlannedAction::Type aiPlannedActionTypeFromString(const QString &typeName, bool *ok = nullptr);

/**
 * @brief Converts an AiPlannedAction::Type to its lowercase contract string.
 */
QString aiPlannedActionTypeToString(AiPlannedAction::Type type);

#endif // AIAGENTTYPES_H
