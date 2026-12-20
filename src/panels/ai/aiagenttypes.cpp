/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aiagenttypes.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

namespace
{

QString canonicalDirectoryPath(const QString &dirPath)
{
    if (dirPath.isEmpty()) {
        return {};
    }
    const QFileInfo info(dirPath);
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty()) {
        return canonical;
    }
    return QDir::cleanPath(info.absoluteFilePath());
}

QString resolveAndCanonicalizeExistingPath(const QString &rawPath, const QString &workingDirectory)
{
    QString candidate = rawPath.trimmed();
    if (candidate.isEmpty()) {
        return {};
    }

    if (candidate.startsWith(QLatin1String("file://"))) {
        const QUrl fileUrl(candidate);
        if (fileUrl.isLocalFile()) {
            candidate = fileUrl.toLocalFile();
        }
    }

    const QFileInfo initialInfo(candidate);
    if (initialInfo.isRelative()) {
        if (workingDirectory.isEmpty()) {
            return {};
        }
        candidate = QDir(workingDirectory).filePath(candidate);
    }

    const QFileInfo resolvedInfo(candidate);
    if (!resolvedInfo.exists()) {
        return {};
    }

    return resolvedInfo.canonicalFilePath();
}

bool isPathWithinDirectory(const QString &canonicalPath, const QString &canonicalDir, bool recursive)
{
    if (canonicalPath.isEmpty() || canonicalDir.isEmpty()) {
        return false;
    }

    if (canonicalPath == canonicalDir) {
        return false;
    }

    const bool isRoot = (canonicalDir == QLatin1String("/"));
    const QString prefix = isRoot ? canonicalDir : (canonicalDir + QLatin1Char('/'));
    if (!canonicalPath.startsWith(prefix)) {
        return false;
    }

    if (!recursive) {
        const QString parentPath = QDir::cleanPath(QFileInfo(canonicalPath).path());
        return parentPath == canonicalDir;
    }

    return true;
}

bool looksLikeSearchResultObject(const QJsonObject &obj)
{
    return obj.contains(QLatin1String("summary")) || obj.contains(QLatin1String("matches")) || obj.contains(QLatin1String("actions"));
}

bool tryParseJsonObject(const QString &text, QJsonObject &outObject)
{
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(text.trimmed().toUtf8(), &error);
    if (error.error == QJsonParseError::NoError && doc.isObject()) {
        outObject = doc.object();
        return true;
    }
    return false;
}

bool extractJsonObjectFromText(const QString &rawOutput, QJsonObject &outObject)
{
    // 1. Direct JSON document.
    if (tryParseJsonObject(rawOutput, outObject)) {
        return true;
    }

    // 2. Markdown code fences (prefer the last valid fenced JSON object).
    static const QRegularExpression fenceRegex(QStringLiteral("```(?:json)?\\s*\\n([\\s\\S]*?)```"), QRegularExpression::CaseInsensitiveOption);
    QRegularExpressionMatchIterator it = fenceRegex.globalMatch(rawOutput);
    QStringList fencedBlocks;
    while (it.hasNext()) {
        fencedBlocks.append(it.next().captured(1));
    }
    for (int i = fencedBlocks.size() - 1; i >= 0; --i) {
        QJsonObject candidate;
        if (tryParseJsonObject(fencedBlocks.at(i), candidate)) {
            outObject = candidate;
            return true;
        }
    }

    // 3. Scan for balanced top-level or embedded '{ ... }' objects, picking the last valid one.
    QList<QJsonObject> validObjects;
    const qsizetype len = rawOutput.size();
    bool inString = false;
    bool escaped = false;
    int depth = 0;
    qsizetype startPos = -1;

    for (qsizetype i = 0; i < len; ++i) {
        const QChar ch = rawOutput.at(i);
        if (inString) {
            if (escaped) {
                escaped = false;
            } else if (ch == QLatin1Char('\\')) {
                escaped = true;
            } else if (ch == QLatin1Char('"')) {
                inString = false;
            }
            continue;
        }

        if (ch == QLatin1Char('"')) {
            inString = true;
        } else if (ch == QLatin1Char('{')) {
            if (depth == 0) {
                startPos = i;
            }
            ++depth;
        } else if (ch == QLatin1Char('}')) {
            if (depth > 0) {
                --depth;
                if (depth == 0 && startPos >= 0) {
                    QJsonObject candidate;
                    if (tryParseJsonObject(rawOutput.mid(startPos, i - startPos + 1), candidate)) {
                        validObjects.append(candidate);
                    }
                    startPos = -1;
                }
            }
        }
    }

    for (int i = validObjects.size() - 1; i >= 0; --i) {
        if (looksLikeSearchResultObject(validObjects.at(i))) {
            outObject = validObjects.at(i);
            return true;
        }
    }
    if (!validObjects.isEmpty()) {
        outObject = validObjects.last();
        return true;
    }

    return false;
}

} // namespace

AiPlannedAction::Type aiPlannedActionTypeFromString(const QString &typeName, bool *ok)
{
    const QString normalized = typeName.trimmed().toLower();
    if (ok) {
        *ok = true;
    }
    if (normalized == QLatin1String("mkdir")) {
        return AiPlannedAction::Type::Mkdir;
    }
    if (normalized == QLatin1String("move")) {
        return AiPlannedAction::Type::Move;
    }
    if (normalized == QLatin1String("copy")) {
        return AiPlannedAction::Type::Copy;
    }
    if (normalized == QLatin1String("rename")) {
        return AiPlannedAction::Type::Rename;
    }
    if (ok) {
        *ok = false;
    }
    return AiPlannedAction::Type::Move;
}

QString aiPlannedActionTypeToString(AiPlannedAction::Type type)
{
    switch (type) {
    case AiPlannedAction::Type::Mkdir:
        return QStringLiteral("mkdir");
    case AiPlannedAction::Type::Move:
        return QStringLiteral("move");
    case AiPlannedAction::Type::Copy:
        return QStringLiteral("copy");
    case AiPlannedAction::Type::Rename:
        return QStringLiteral("rename");
    }
    return QStringLiteral("move");
}

QString aiSearchResultJsonSchema()
{
    const QJsonObject matchProperties{
        {QStringLiteral("path"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("reason"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
    };
    const QJsonObject matchSchema{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("additionalProperties"), false},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("path"), QStringLiteral("reason")}},
        {QStringLiteral("properties"), matchProperties},
    };

    const QJsonObject actionProperties{
        {QStringLiteral("type"),
         QJsonObject{
             {QStringLiteral("type"), QStringLiteral("string")},
             {QStringLiteral("enum"), QJsonArray{QStringLiteral("mkdir"), QStringLiteral("move"), QStringLiteral("copy"), QStringLiteral("rename")}},
         }},
        {QStringLiteral("source"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("destination"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("reason"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
    };
    const QJsonObject actionSchema{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("additionalProperties"), false},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("type"), QStringLiteral("source"), QStringLiteral("destination"), QStringLiteral("reason")}},
        {QStringLiteral("properties"), actionProperties},
    };

    const QJsonObject rootSchema{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("additionalProperties"), false},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("summary"), QStringLiteral("matches"), QStringLiteral("actions")}},
        {QStringLiteral("properties"),
         QJsonObject{
             {QStringLiteral("summary"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
             {QStringLiteral("matches"),
              QJsonObject{
                  {QStringLiteral("type"), QStringLiteral("array")},
                  {QStringLiteral("items"), matchSchema},
              }},
             {QStringLiteral("actions"),
              QJsonObject{
                  {QStringLiteral("type"), QStringLiteral("array")},
                  {QStringLiteral("items"), actionSchema},
              }},
         }},
    };

    return QString::fromUtf8(QJsonDocument(rootSchema).toJson(QJsonDocument::Compact));
}

QString buildAiSearchPrompt(const AiSearchRequest &request, bool includeHistory)
{
    QStringList lines;
    lines << QStringLiteral("You are an AI file search assistant integrated into Dolphin, the KDE file manager.");
    lines << QStringLiteral(
        "STRICT READ-ONLY MODE: Do NOT create, edit, move, copy, rename, or delete any files or directories, and do NOT run any command that modifies the "
        "filesystem.");
    lines << QStringLiteral(
        "EFFICIENCY RULES: Be fast and lightweight. Do NOT call run_workflow, do NOT spawn parallel subagents or batch-scan dozens of full-resolution "
        "images one-by-one. Check filenames, folder names, and metadata first, and inspect images efficiently.");
    lines << QString();

    if (!request.workingDirectory.isEmpty()) {
        lines << QStringLiteral("Active directory: %1").arg(request.workingDirectory);
    }

    if (request.recursive) {
        lines << QStringLiteral("Search scope: Recursive (you may inspect the active directory and its subdirectories).");
    } else {
        lines << QStringLiteral(
            "Search scope: Current folder only (inspect ONLY direct children of the active directory; do NOT include items from subdirectories).");
    }

    if (!request.selectedFiles.isEmpty()) {
        lines << QStringLiteral("Restricted selection: Consider and return ONLY paths from the following selected items:");
        for (const QString &selected : request.selectedFiles) {
            lines << QStringLiteral("  - %1").arg(selected);
        }
    }

    if (!request.contactSheetFiles.isEmpty()) {
        lines << QString();
        lines << QStringLiteral(
            "Pre-generated photo contact sheets (READ-ONLY helper in temporary directory; do NOT return paths from this temporary directory):");
        if (request.totalImageCount > request.contactSheetImageCount) {
            lines << QStringLiteral("  - Indexed %1 of %2 images into %3 labeled 5x5 thumbnail sheets (25 photos per sheet).")
                         .arg(request.contactSheetImageCount)
                         .arg(request.totalImageCount)
                         .arg(request.contactSheetFiles.size());
        } else {
            lines << QStringLiteral("  - Indexed %1 images into %2 labeled 5x5 thumbnail sheets (25 photos per sheet).")
                         .arg(request.contactSheetImageCount)
                         .arg(request.contactSheetFiles.size());
        }
        if (!request.contactSheetManifestFile.isEmpty()) {
            lines << QStringLiteral("  - Tile-ID to original path manifest (TSV: #001<TAB>relative_path): %1").arg(request.contactSheetManifestFile);
        }
        lines << QStringLiteral("  - Contact sheet files:");
        for (const QString &sheetFile : request.contactSheetFiles) {
            lines << QStringLiteral("    * %1").arg(sheetFile);
        }
        lines << QStringLiteral(
            "  - For visual image searches (e.g., finding cats, people, places, food, objects): inspect the contact sheet images directly instead of "
            "opening individual full-resolution photos, read the manifest to map matching tile IDs (#001, #002, ...) to their original paths inside the "
            "active directory, and only open an original photo if a specific tile is ambiguous. Never invoke run_workflow or spawn subagents.");
        lines << QStringLiteral(
            "  - For non-visual queries (code, documents, filenames, dates), you may ignore the contact sheets and inspect the active directory directly.");
    }

    if (includeHistory && !request.conversationHistory.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Previous conversation turns:");
        for (int i = 0; i < request.conversationHistory.size(); ++i) {
            const AiConversationTurn &turn = request.conversationHistory.at(i);
            lines << QStringLiteral("  Turn %1: User asked \"%2\" -> Summary: \"%3\" (%4 matches)")
                         .arg(i + 1)
                         .arg(turn.prompt, turn.summary)
                         .arg(turn.matchCount);
        }
    }

    lines << QString();
    lines << QStringLiteral("Output format requirement:");
    lines << QStringLiteral("Respond ONLY with a valid JSON object matching this exact structure (no extra prose outside the JSON):");
    lines << QStringLiteral(
        R"({ "summary": "brief answer", "matches": [{ "path": "relative/or/absolute/path", "reason": "why it matches" }], "actions": [] })");
    lines << QStringLiteral("Every match path must be an existing file or folder within the allowed scope. Leave \"actions\" as an empty array [].");
    lines << QString();
    lines << QStringLiteral("User request: %1").arg(request.prompt);

    return lines.join(QLatin1Char('\n'));
}

AiSearchResult parseAiSearchResult(const QString &rawOutput, const AiSearchRequest &request)
{
    AiSearchResult result;
    result.rawText = rawOutput;
    result.sessionId = request.sessionId;

    QJsonObject rootObject;
    if (!extractJsonObjectFromText(rawOutput, rootObject)) {
        result.isStructured = false;
        result.summary = rawOutput.trimmed();
        return result;
    }

    result.isStructured = true;
    result.summary = rootObject.value(QLatin1String("summary")).toString().trimmed();

    const QString parsedSessionId = rootObject.contains(QLatin1String("sessionId")) ? rootObject.value(QLatin1String("sessionId")).toString().trimmed()
                                                                                    : rootObject.value(QLatin1String("session_id")).toString().trimmed();
    if (!parsedSessionId.isEmpty()) {
        result.sessionId = parsedSessionId;
    }

    const QString canonicalWorkDir = canonicalDirectoryPath(request.workingDirectory);

    QSet<QString> allowedSelectedPaths;
    if (!request.selectedFiles.isEmpty()) {
        for (const QString &selected : request.selectedFiles) {
            const QString canonicalSelected = resolveAndCanonicalizeExistingPath(selected, request.workingDirectory);
            if (!canonicalSelected.isEmpty()) {
                allowedSelectedPaths.insert(canonicalSelected);
            }
        }
    }

    QSet<QString> seenPaths;
    const QJsonArray matchesArray = rootObject.value(QLatin1String("matches")).toArray();
    for (const QJsonValue &entry : matchesArray) {
        QString rawPath;
        QString reason;
        if (entry.isObject()) {
            const QJsonObject matchObj = entry.toObject();
            rawPath = matchObj.value(QLatin1String("path")).toString();
            reason = matchObj.value(QLatin1String("reason")).toString().trimmed();
        } else if (entry.isString()) {
            rawPath = entry.toString();
        } else {
            continue;
        }

        const QString canonicalPath = resolveAndCanonicalizeExistingPath(rawPath, request.workingDirectory);
        if (canonicalPath.isEmpty()) {
            continue;
        }

        if (!request.selectedFiles.isEmpty()) {
            if (!allowedSelectedPaths.contains(canonicalPath)) {
                continue;
            }
        } else if (!canonicalWorkDir.isEmpty()) {
            if (!isPathWithinDirectory(canonicalPath, canonicalWorkDir, request.recursive)) {
                continue;
            }
        }

        if (seenPaths.contains(canonicalPath)) {
            continue;
        }
        seenPaths.insert(canonicalPath);

        AiSearchMatch match;
        match.path = canonicalPath;
        match.url = QUrl::fromLocalFile(canonicalPath);
        match.reason = reason;
        result.matches.append(match);
    }

    const QJsonArray actionsArray = rootObject.value(QLatin1String("actions")).toArray();
    for (const QJsonValue &entry : actionsArray) {
        if (!entry.isObject()) {
            continue;
        }
        const QJsonObject actionObj = entry.toObject();
        bool validType = false;
        const AiPlannedAction::Type actionType = aiPlannedActionTypeFromString(actionObj.value(QLatin1String("type")).toString(), &validType);
        if (!validType) {
            continue;
        }

        AiPlannedAction action;
        action.type = actionType;
        action.source = actionObj.value(QLatin1String("source")).toString().trimmed();
        action.destination = actionObj.value(QLatin1String("destination")).toString().trimmed();
        action.reason = actionObj.value(QLatin1String("reason")).toString().trimmed();
        result.actions.append(action);
    }

    return result;
}
