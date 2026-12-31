/* CBMC-модель network_forget_all_reliable (packet_reliable.c).
 *
 * История: в фазе 0 модель демонстрировала baseline-баг #1 —
 * функция удаляла remove_node_from_list(head) вместо (node),
 * из-за чего keepSending-пакеты терялись, а обычные оставались
 * (контрпример при keep={T,F,F}). Баг исправлен в фазе 1
 * (remove_node_from_list(node)), модель обновлена под исправленный
 * алгоритм и теперь должна показать VERIFICATION SUCCESSFUL.
 * Живая регрессия на тот же баг — в harness_reliable.c
 * (test_forget_all_keep_mix), она гоняется всегда.
 *
 * Модель абстрагирует список до членства (alive[]) и next-указателей,
 * сохраняя семантику удаления: remove снимает именно текущий узел.
 * Утверждение: после forget_all выживают ровно узлы с
 * keepSendingAfterDisconnect == true.
 * Ожидается: VERIFICATION SUCCESSFUL.
 */
#include <stdbool.h>

int main(void) {
    bool keep0, keep1, keep2;
    /* CBMC допускает для nondet-_Bool байтовое представление помимо
     * 0/1 (в контрпримере keep0 был байтом 0x80), а alive[] получает
     * канонические true/false — прямое == на bool их не сравнивает.
     * В настоящем C _Bool может хранить только 0/1, поэтому
     * ограничиваем вход каноническими значениями. */
    __CPROVER_assume(keep0 == 0 || keep0 == 1);
    __CPROVER_assume(keep1 == 0 || keep1 == 1);
    __CPROVER_assume(keep2 == 0 || keep2 == 1);
    bool keeps[3];
    keeps[0] = keep0; keeps[1] = keep1; keeps[2] = keep2;

    int next_[3];
    next_[0] = 1; next_[1] = 2; next_[2] = -1;
    bool alive[3];
    alive[0] = true; alive[1] = true; alive[2] = true;
    int head = 0;

    int node = head;
    while (node != -1) {
        int nxt = next_[node];
        if (!keeps[node]) {
            /* remove_node_from_list(node) */
            alive[node] = false;
            if (head == node) { head = next_[node]; }
        }
        node = nxt;
    }

    for (int i = 0; i < 3; i++) {
        __CPROVER_assert(alive[i] == keeps[i],
                         "survivors after forget_all == keepSendingAfterDisconnect set");
    }
    return 0;
}
