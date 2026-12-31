/* CBMC-модель выборов хоста (фаза 8, packet_host_migration.c).
 *
 * Проверяемые свойства:
 *  1. Выборы детерминированы: победитель — единственный минимум
 *     globalIndex среди подключённых (игроки индексируются своим
 *     globalIndex, он уникален на игрока). Все пиры с одинаковым
 *     множеством connected выбирают одного и того же.
 *  2. Стабильность: пока жив исходный хост (global 0), выборы
 *     возвращают 0 — самопроизвольной миграции нет.
 *  3. Конвергенция приёма объявлений: применение двух конкурирующих
 *     объявлений (epoch, global) в любом порядке даёт один итог
 *     (порядок предпочтения total: сначала epoch, затем меньший
 *     global). Это та же логика, что host_migration_acceptable.
 *
 * Ожидается: VERIFICATION SUCCESSFUL.
 */
#include <stdbool.h>
#include <stdint.h>

#define UNKNOWN_GLOBAL_INDEX ((uint8_t)-1)

/* Зеркало election-цикла из network_host_migration_on_host_lost:
 * минимум globalIndex среди connected-индексов. */
static uint8_t elect_host(const bool connected[16]) {
    uint8_t best = UNKNOWN_GLOBAL_INDEX;
    for (int g = 0; g < 16; g++) {
        if (!connected[g]) { continue; }
        if (best == UNKNOWN_GLOBAL_INDEX || (uint8_t)g < best) {
            best = (uint8_t)g;
        }
    }
    return best;
}

/* Зеркало host_migration_acceptable + применения объявления. */
struct HostState {
    uint32_t epoch;
    uint8_t hostGlobal;
};

static struct HostState apply_claim(struct HostState s, uint32_t epoch, uint8_t global) {
    if (epoch > s.epoch || (epoch == s.epoch && global < s.hostGlobal)) {
        s.epoch = epoch;
        s.hostGlobal = global;
    }
    return s;
}

int main(void) {
    bool connected[16];
    for (int g = 0; g < 16; g++) {
        /* CBMC допускает nondet-_Bool байтом не 0/1 — канонизируем
         * (в настоящем C _Bool хранит только 0/1). */
        __CPROVER_assume(connected[g] == 0 || connected[g] == 1);
    }

    uint8_t winner = elect_host(connected);

    /* 1: если есть хоть один подключённый — победитель жив и минимален */
    bool anyConnected = false;
    for (int g = 0; g < 16; g++) {
        if (connected[g]) { anyConnected = true; }
    }
    if (anyConnected) {
        __CPROVER_assert(winner != UNKNOWN_GLOBAL_INDEX, "election picks someone when peers are alive");
        __CPROVER_assert(connected[winner], "elected host is connected");
        for (int g = 0; g < 16; g++) {
            if (connected[g]) {
                __CPROVER_assert(winner <= (uint8_t)g, "elected host has the smallest globalIndex");
            }
        }
    } else {
        __CPROVER_assert(winner == UNKNOWN_GLOBAL_INDEX, "no connected peers -> no winner");
    }

    /* 1b: детерминированность — повторный вызов на том же входе равен */
    __CPROVER_assert(elect_host(connected) == winner, "election is a pure function of the connected set");

    /* 2: живой исходный хост (global 0) всегда переизбирается */
    if (connected[0]) {
        __CPROVER_assert(winner == 0, "live original host stays host (no gratuitous migration)");
    }

    /* 3: конвергенция — два объявления в разном порядке дают один итог */
    uint32_t epochA, epochB;
    uint8_t globalA, globalB;
    __CPROVER_assume(epochA <= 3 && epochB <= 3);
    __CPROVER_assume(globalA < 16 && globalB < 16);

    struct HostState init = { 0, 0 }; /* эпоха 0, (мёртвый) хост global 0 */
    struct HostState ab = apply_claim(apply_claim(init, epochA, globalA), epochB, globalB);
    struct HostState ba = apply_claim(apply_claim(init, epochB, globalB), epochA, globalA);
    __CPROVER_assert(ab.hostGlobal == ba.hostGlobal && ab.epoch == ba.epoch,
                     "competing announcements converge to the same host in any order");

    return 0;
}
