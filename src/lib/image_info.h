#pragma once
#include <string>
#include "short_types.h"

using namespace std;

struct OCRResult {
    const string path;
    const float confidence;

    constexpr OCRResult(string& pPath, float pConfidence)
        : path(pPath), confidence(pConfidence) {}
};

struct ImageInfo {
    const string path;
    const string format;
    const uint32 width;
    const uint32 height;
    const uint32 fileSize;
    const Sha256 sha256;
    const Blob imageEmbedding;
    const Blob textEmbedding;
    const uint32 dateCreated;
    const uint32 dateModified;

    constexpr ImageInfo(
        const string& pPath,
        const string& pFormat,
        uint32 pWidth,
        uint32 pHeight,
        uint32 pFileSize,
        const Sha256& pSha256,
        const Blob& pImageEmbedding,
        const Blob& pTextEmbedding,
        uint32 pDateCreated,
        uint32 pDateModified
    ) : path(pPath),
        format(pFormat),
        width(pWidth),
        height(pHeight),
        fileSize(pFileSize),
        sha256(*pSha256),
        imageEmbedding(pImageEmbedding),
        textEmbedding(pTextEmbedding),
        dateCreated(pDateCreated),
        dateModified(pDateModified) {}
    
};