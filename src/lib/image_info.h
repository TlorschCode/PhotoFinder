#pragma once

#include <string>
#include "short_types.h"


struct OCRResult {
    const std::string path;
    const float confidence;

    constexpr OCRResult(std::string& pPath, float pConfidence)
        : path(pPath), confidence(pConfidence) {}
};

struct ImageInfo {
    std::string path;
    std::string format;
    uint32 width;
    uint32 height;
    uint32 fileSize;
    Blob imageEmbedding;
    Hash imageHash;
    Blob textEmbedding;
    Hash textHash;
    uint32 createdTime;
    uint32 modifiedTime;

    ImageInfo() = default;

    constexpr ImageInfo(
        const std::string& pPath,
        uint32 pWidth,
        uint32 pHeight,
        uint32 pFileSize,
        const std::string& pFormat,
        const Blob& pImageEmbedding,
        const Hash& pImageHash,
        const Blob& pTextEmbedding,
        const Hash& pTextHash,
        uint32 pCreatedTime,
        uint32 pModifiedTime
    ) : path(pPath),
        width(pWidth),
        height(pHeight),
        fileSize(pFileSize),
        format(pFormat),
        imageEmbedding(pImageEmbedding),
        imageHash(pImageHash),
        textEmbedding(pTextEmbedding),
        textHash(pTextHash),
        createdTime(pCreatedTime),
        modifiedTime(pModifiedTime) {}
    
};
