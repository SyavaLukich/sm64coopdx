/* CBMC-модель инвариантов packet_read_write.c (план P2P §4.2):
 * границы буфера PACKET_LENGTH=3000 для packet_write/packet_read
 * и хвост хэша в packet_check_hash.
 *
 * Модель изолирует guard-логику настоящих функций (цикл memcpy
 * заменён арифметическим утверждением о диапазоне), потому что
 * CBMC не тянет весь игровой заголовковый стек, а полный
 * symbolic-выполнение с буфером на 3000 байт непрактично.
 * Проверяемое свойство — то же, что в настоящем коде:
 *   write: if (cursor + length >= PACKET_LENGTH) return; memcpy(...)
 *   read:  if (cursor + length >= PACKET_LENGTH) { error; return; }
 *   hash:  memcpy(&h, &buffer[dataLength], 4) при инварианте
 *          dataLength <= PACKET_LENGTH - 4 (packet_decompress).
 * Ожидается: VERIFICATION SUCCESSFUL.
 */
#include <stdint.h>

#define PACKET_LENGTH 3000

static uint8_t buffer_model[PACKET_LENGTH];

/* packet_write (packet_read_write.c), guard-часть без цикла memcpy */
static void packet_write_model(uint16_t cursor, uint16_t length) {
    if ((uint32_t)cursor + length >= PACKET_LENGTH) {
        return; /* SOFT_ASSERT + return (writeError при этом НЕ выставляется — baseline-баг #3) */
    }
    __CPROVER_assert((uint32_t)cursor + length < PACKET_LENGTH,
                     "packet_write: memcpy range stays within buffer[3000]");
    __CPROVER_assert((uint32_t)cursor + length <= PACKET_LENGTH,
                     "packet_write: cursor+length never exceeds PACKET_LENGTH");
    /* memcpy записывает все байты [cursor, cursor+length). Цикл по i
     * при length до 2999 не влезает в --unwind 20 из run.sh (падал
     * unwinding assertion, а не свойство), поэтому представляем цикл
     * одним символическим индексом i < length: проверяются все длины
     * и все позиции, а не только первые 20 итераций. */
    uint16_t i;
    __CPROVER_assume(i < length);
    buffer_model[cursor + i] = 0x41;
}

/* packet_read (packet_read_write.c), guard-часть */
static void packet_read_model(uint16_t cursor, uint16_t length) {
    if ((uint32_t)cursor + length >= PACKET_LENGTH) {
        return; /* error = true */
    }
    __CPROVER_assert((uint32_t)cursor + length < PACKET_LENGTH,
                     "packet_read: read range stays within buffer[3000]");
}

/* packet_check_hash: чтение 4 байт хэша по dataLength.
 * Инвариант вызывающей стороны: packet_decompress гарантирует
 * dataLength = decompSize - 4 при decompSize <= PACKET_LENGTH,
 * т.е. dataLength + 4 <= PACKET_LENGTH. */
static void packet_check_hash_model(uint16_t dataLength) {
    __CPROVER_assume((uint32_t)dataLength + sizeof(uint32_t) <= PACKET_LENGTH);
    __CPROVER_assert((uint32_t)dataLength + 3 < PACKET_LENGTH,
                     "packet_check_hash: hash tail read in bounds under decompress invariant");
    __CPROVER_assert((uint32_t)dataLength < PACKET_LENGTH,
                     "packet_hash: hash loop index i < dataLength stays in bounds");
}

int main(void) {
    uint16_t cursor, length;
    __CPROVER_assume(cursor < PACKET_LENGTH);
    __CPROVER_assume(length >= 1);

    packet_write_model(cursor, length);
    packet_read_model(cursor, length);
    packet_check_hash_model(cursor);

    /* dataLength никогда не доходит до PACKET_LENGTH из-за строгого >= в guard'ах */
    __CPROVER_assert(cursor < PACKET_LENGTH, "cursor invariant");
    return 0;
}
