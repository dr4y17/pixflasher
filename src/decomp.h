#pragma once
#include <stdint.h>
#include <stddef.h>

enum { IMG_RAW, IMG_GZ, IMG_XZ, IMG_ZIP };

typedef struct {
    int64_t (*read)(void *ctx, void *buf, int64_t n);
    int     (*seek)(void *ctx, uint64_t off);
    void *ctx;
} DReader;

typedef int (*DSink)(void *ctx, const uint8_t *p, size_t n);

typedef struct {
    int kind;
    uint64_t fileSize;
    uint64_t outSize;
    int outExact;
    uint64_t dataOff;
    uint64_t packSize;
    int zipMethod;
    uint32_t zipCrc;
    char zipName[260];
} ImgInfo;

enum { DE_OK = 0, DE_ERR = 1, DE_CANCEL = 2, DE_SINK = 3 };

void     crc_init(void);
uint32_t crc32_update(uint32_t c, const void *p, size_t n);
uint64_t crc64_update(uint64_t c, const void *p, size_t n);

int img_probe(DReader *r, uint64_t fileSize, ImgInfo *out, char *err);
int img_decode(DReader *r, const ImgInfo *ii, DSink sink, void *sctx,
               volatile long *cancel, volatile uint64_t *consumed, char *err);
