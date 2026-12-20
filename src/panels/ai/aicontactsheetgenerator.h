/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef AICONTACTSHEETGENERATOR_H
#define AICONTACTSHEETGENERATOR_H

#include "aiagenttypes.h"

#include <QString>
#include <QStringList>

#include <atomic>

/**
 * @brief Generates compact labeled thumbnail contact sheets for photo folders.
 *
 * Grouping 25 downscaled thumbnails per JPEG sheet (~150 KB each) lets
 * multimodal CLI agents scan hundreds of photos quickly without reading raw
 * multi-megabyte originals or fanning out large subagent workflows.
 */
class AiContactSheetGenerator
{
public:
    struct Options {
        int minImages = 4;
        int maxImages = 1000;
        int columns = 5;
        int rows = 5;
        int tileWidth = 240;
        int thumbHeight = 180;
        int labelHeight = 30;
        int spacing = 8;
        int jpegQuality = 80;
    };

    struct Result {
        QString outputDir;
        QStringList sheetFiles;
        QString manifestFile;
        int indexedImageCount = 0;
        int totalImageCount = 0;
        bool cancelled = false;

        bool isValid() const
        {
            return !cancelled && !sheetFiles.isEmpty() && !manifestFile.isEmpty();
        }
    };

    /**
     * @brief Returns true if the file path has a supported image extension.
     */
    static bool isSupportedImageFile(const QString &filePath);

    /**
     * @brief Discovers image files in the request scope (workingDirectory / selectedFiles).
     */
    static QStringList collectImages(const AiSearchRequest &request, const std::atomic<bool> *cancelFlag = nullptr);

    /**
     * @brief Generates contact sheets and manifest.tsv inside @p outputDir.
     *
     * Never writes anything inside @p request.workingDirectory.
     */
    static Result generate(const AiSearchRequest &request, const QString &outputDir, const Options &options, const std::atomic<bool> *cancelFlag = nullptr);

    static Result generate(const AiSearchRequest &request, const QString &outputDir, const std::atomic<bool> *cancelFlag = nullptr);
};

#endif // AICONTACTSHEETGENERATOR_H
