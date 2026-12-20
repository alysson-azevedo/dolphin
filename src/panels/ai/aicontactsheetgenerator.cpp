/*
 * SPDX-FileCopyrightText: 2026 Dolphin Contributors
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "aicontactsheetgenerator.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QSet>
#include <QTextStream>

#include <algorithm>

namespace
{

bool isCancelled(const std::atomic<bool> *cancelFlag)
{
    return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
}

bool shouldSkipDirectoryName(const QString &name)
{
    if (name.isEmpty() || name.startsWith(QLatin1Char('.'))) {
        return true;
    }
    return name == QLatin1String("node_modules") || name == QLatin1String("build") || name == QLatin1String("__pycache__");
}

void collectImagesRecursive(const QString &dirPath, bool recursive, QStringList &outImages, QSet<QString> &visitedDirs, const std::atomic<bool> *cancelFlag)
{
    if (isCancelled(cancelFlag)) {
        return;
    }

    const QFileInfo dirInfo(dirPath);
    const QString canonicalDir = dirInfo.canonicalFilePath().isEmpty() ? dirInfo.absoluteFilePath() : dirInfo.canonicalFilePath();
    if (visitedDirs.contains(canonicalDir)) {
        return;
    }
    visitedDirs.insert(canonicalDir);

    QDir dir(dirPath);
    const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::Readable, QDir::Name);
    for (const QFileInfo &entry : entries) {
        if (isCancelled(cancelFlag)) {
            return;
        }
        if (entry.isDir()) {
            if (recursive && !entry.isSymLink() && !shouldSkipDirectoryName(entry.fileName())) {
                collectImagesRecursive(entry.absoluteFilePath(), true, outImages, visitedDirs, cancelFlag);
            }
        } else if (entry.isFile() && AiContactSheetGenerator::isSupportedImageFile(entry.fileName())) {
            outImages.append(entry.absoluteFilePath());
        }
    }
}

QImage loadScaledThumbnail(const QString &filePath, int maxWidth, int maxHeight)
{
    QImageReader reader(filePath);
    reader.setAutoTransform(true);

    const QSize originalSize = reader.size();
    if (originalSize.isValid() && !originalSize.isEmpty()) {
        QSize targetSize = originalSize.scaled(maxWidth, maxHeight, Qt::KeepAspectRatio);
        if (targetSize.width() > 0 && targetSize.height() > 0 && (targetSize.width() < originalSize.width() || targetSize.height() < originalSize.height())) {
            reader.setScaledSize(targetSize);
        }
    }

    QImage image = reader.read();
    if (image.isNull()) {
        return {};
    }

    if (image.width() > maxWidth || image.height() > maxHeight) {
        image = image.scaled(maxWidth, maxHeight, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    return image;
}

} // namespace

bool AiContactSheetGenerator::isSupportedImageFile(const QString &filePath)
{
    static const QSet<QString> kSupportedExtensions = {
        QStringLiteral("jpg"),
        QStringLiteral("jpeg"),
        QStringLiteral("png"),
        QStringLiteral("webp"),
        QStringLiteral("bmp"),
        QStringLiteral("gif"),
        QStringLiteral("tif"),
        QStringLiteral("tiff"),
        QStringLiteral("avif"),
        QStringLiteral("heic"),
        QStringLiteral("heif"),
    };

    const QString ext = QFileInfo(filePath).suffix().toLower();
    return kSupportedExtensions.contains(ext);
}

QStringList AiContactSheetGenerator::collectImages(const AiSearchRequest &request, const std::atomic<bool> *cancelFlag)
{
    QStringList images;

    if (!request.selectedFiles.isEmpty()) {
        QSet<QString> seen;
        const QDir baseDir(request.workingDirectory);
        for (const QString &rawSelected : request.selectedFiles) {
            if (isCancelled(cancelFlag)) {
                return {};
            }
            QString candidate = rawSelected.trimmed();
            if (candidate.isEmpty()) {
                continue;
            }
            QFileInfo info(candidate);
            if (info.isRelative() && !request.workingDirectory.isEmpty()) {
                info = QFileInfo(baseDir.filePath(candidate));
            }
            if (!info.exists() || !info.isFile() || !isSupportedImageFile(info.fileName())) {
                continue;
            }
            const QString canonical = info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
            if (!seen.contains(canonical)) {
                seen.insert(canonical);
                images.append(canonical);
            }
        }
        std::sort(images.begin(), images.end());
        return images;
    }

    if (request.workingDirectory.isEmpty() || !QDir(request.workingDirectory).exists()) {
        return {};
    }

    QSet<QString> visitedDirs;
    collectImagesRecursive(request.workingDirectory, request.recursive, images, visitedDirs, cancelFlag);
    if (isCancelled(cancelFlag)) {
        return {};
    }

    std::sort(images.begin(), images.end());
    return images;
}

AiContactSheetGenerator::Result AiContactSheetGenerator::generate(const AiSearchRequest &request, const QString &outputDir, const std::atomic<bool> *cancelFlag)
{
    return generate(request, outputDir, Options{}, cancelFlag);
}

AiContactSheetGenerator::Result
AiContactSheetGenerator::generate(const AiSearchRequest &request, const QString &outputDir, const Options &options, const std::atomic<bool> *cancelFlag)
{
    Result result;
    result.outputDir = outputDir;

    if (outputDir.isEmpty() || options.columns <= 0 || options.rows <= 0) {
        return result;
    }

    const QStringList allImages = collectImages(request, cancelFlag);
    if (isCancelled(cancelFlag)) {
        result.cancelled = true;
        return result;
    }

    result.totalImageCount = allImages.size();
    if (allImages.size() < options.minImages) {
        return result;
    }

    QDir outDir(outputDir);
    if (!outDir.exists() && !outDir.mkpath(QStringLiteral("."))) {
        return result;
    }

    const int countToIndex = std::min(static_cast<int>(allImages.size()), std::max(1, options.maxImages));
    const int perSheet = options.columns * options.rows;
    const int tileHeight = options.thumbHeight + options.labelHeight;
    const int sheetWidth = options.columns * options.tileWidth + (options.columns + 1) * options.spacing;

    const QDir workDir(request.workingDirectory);
    QStringList manifestLines;
    manifestLines.reserve(countToIndex + 1);
    manifestLines << QStringLiteral("#id\trelative_path");

    QFont labelFont;
    labelFont.setPixelSize(13);
    labelFont.setBold(true);

    int indexed = 0;
    int sheetNumber = 0;

    for (int offset = 0; offset < countToIndex; offset += perSheet) {
        if (isCancelled(cancelFlag)) {
            result.cancelled = true;
            return result;
        }

        const int batchSize = std::min(perSheet, countToIndex - offset);
        const int actualRows = (batchSize + options.columns - 1) / options.columns;
        const int sheetHeight = actualRows * tileHeight + (actualRows + 1) * options.spacing;

        QImage sheet(sheetWidth, sheetHeight, QImage::Format_RGB32);
        sheet.fill(QColor(30, 32, 36));

        QPainter painter(&sheet);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.setFont(labelFont);
        const QFontMetrics fm(labelFont);

        bool drewAnyTile = false;

        for (int i = 0; i < batchSize; ++i) {
            if (isCancelled(cancelFlag)) {
                painter.end();
                result.cancelled = true;
                return result;
            }

            const QString &imagePath = allImages.at(offset + i);
            const QImage thumb = loadScaledThumbnail(imagePath, options.tileWidth - 4, options.thumbHeight - 4);
            if (thumb.isNull()) {
                continue;
            }

            ++indexed;
            const QString tileId = QStringLiteral("#%1").arg(indexed, 3, 10, QLatin1Char('0'));
            const QString relPath = request.workingDirectory.isEmpty() ? imagePath : workDir.relativeFilePath(imagePath);
            manifestLines << QStringLiteral("%1\t%2").arg(tileId, relPath);

            const int col = i % options.columns;
            const int row = i / options.columns;
            const int tileX = options.spacing + col * (options.tileWidth + options.spacing);
            const int tileY = options.spacing + row * (tileHeight + options.spacing);

            // Tile background
            painter.fillRect(tileX, tileY, options.tileWidth, tileHeight, QColor(44, 47, 53));

            // Centered thumbnail inside image area
            const int drawX = tileX + (options.tileWidth - thumb.width()) / 2;
            const int drawY = tileY + (options.thumbHeight - thumb.height()) / 2;
            painter.drawImage(drawX, drawY, thumb);

            // Label bar at bottom of tile
            const QRect labelRect(tileX, tileY + options.thumbHeight, options.tileWidth, options.labelHeight);
            painter.fillRect(labelRect, QColor(18, 20, 24));
            painter.setPen(QColor(245, 247, 250));

            const QString rawLabel = QStringLiteral("%1 %2").arg(tileId, QFileInfo(imagePath).fileName());
            const QString elided = fm.elidedText(rawLabel, Qt::ElideMiddle, options.tileWidth - 10);
            painter.drawText(labelRect.adjusted(5, 0, -5, 0), Qt::AlignVCenter | Qt::AlignLeft, elided);

            // Subtle tile border
            painter.setPen(QColor(72, 76, 84));
            painter.drawRect(tileX, tileY, options.tileWidth - 1, tileHeight - 1);
            drewAnyTile = true;
        }

        painter.end();

        if (!drewAnyTile) {
            continue;
        }

        ++sheetNumber;
        const QString sheetPath = outDir.filePath(QStringLiteral("sheet_%1.jpg").arg(sheetNumber, 3, 10, QLatin1Char('0')));
        if (sheet.save(sheetPath, "JPEG", options.jpegQuality)) {
            result.sheetFiles.append(sheetPath);
        }
    }

    if (result.sheetFiles.isEmpty() || indexed == 0) {
        return result;
    }

    const QString manifestPath = outDir.filePath(QStringLiteral("manifest.tsv"));
    QFile manifestFile(manifestPath);
    if (!manifestFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        result.sheetFiles.clear();
        return result;
    }

    QTextStream stream(&manifestFile);
    for (const QString &line : manifestLines) {
        stream << line << QLatin1Char('\n');
    }
    manifestFile.close();

    result.manifestFile = manifestPath;
    result.indexedImageCount = indexed;
    return result;
}
