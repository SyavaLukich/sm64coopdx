#pragma once
/* Stub для harness/fanalyzer: packet.c нужны только декларации zlib
 * (реальный заголовок есть в системном include обычного окружения). */
typedef unsigned char Bytef;
typedef unsigned long uLong;
typedef unsigned long uLongf;
#define Z_OK 0
#define Z_BEST_COMPRESSION 9
int compress2(Bytef* dest, uLongf* destLen, const Bytef* source, uLong sourceLen, int level);
int uncompress(Bytef* dest, uLongf* destLen, const Bytef* source, uLong sourceLen);
uLongf compressBound(uLong sourceLen);
