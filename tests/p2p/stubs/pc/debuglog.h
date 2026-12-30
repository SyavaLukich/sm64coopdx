#ifndef P2P_TEST_DEBUGLOG_H
#define P2P_TEST_DEBUGLOG_H
/* Замена src/pc/debuglog.h: логи в harness'ах молчат
 * (иначе каждый тест засорял бы вывод). SOFT_ASSERT из network.h
 * использует LOG_ERROR — no-op здесь безопасен. */
#define LOG_DEBUG(...)   do { } while (0)
#define LOG_INFO(...)    do { } while (0)
#define LOG_ERROR(...)   do { } while (0)
#define LOG_CONSOLE(...) do { } while (0)
#endif
