/* CBMC-модель бага network_forget_all_reliable (baseline-баг #1).
 *
 * Настоящий код (packet_reliable.c):
 *   void network_forget_all_reliable(void) {
 *       node = head;
 *       while (node != NULL) {
 *           next = node->next;
 *           if (!node->p.keepSendingAfterDisconnect) {
 *               remove_node_from_list(head);   // <-- head, а не node!
 *           }
 *           node = next;
 *       }
 *   }
 *
 * Модель абстрагирует список до членства (alive[]) и next-указателей,
 * сохраняя ровно эту семантику удаления: remove всегда снимает head.
 * Утверждение: после forget_all выживают ровно узлы с
 * keepSendingAfterDisconnect == true.
 *
 * Контрпример при keep = {true, false, false}: удаляются head(A),
 * затем head(B); остаётся C, хотя C не-keep, а A потерян.
 * Ожидается: VERIFICATION FAILED (контрпример = демонстрация бага).
 * После исправления в фазе 3 (remove_node_from_list(node)) модель
 * должна показать VERIFICATION SUCCESSFUL — run.sh трактует это
 * как XPASS и попросит перенести проверку в harness_reliable.c.
 */
#include <stdbool.h>

int main(void) {
    bool keep0, keep1, keep2;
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
            /* remove_node_from_list(head): head уходит, остальные остаются */
            int h = head;
            head = next_[h];
            alive[h] = false;
        }
        node = nxt;
    }

    for (int i = 0; i < 3; i++) {
        __CPROVER_assert(alive[i] == keeps[i],
                         "survivors after forget_all == keepSendingAfterDisconnect set");
    }
    return 0;
}
