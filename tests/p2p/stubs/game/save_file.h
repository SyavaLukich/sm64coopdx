#ifndef P2P_TEST_SAVE_FILE_H
#define P2P_TEST_SAVE_FILE_H
/* Минимальная замена src/game/save_file.h: настоящий тянет area.h из
 * своего каталога (кавычечный инклуд побеждает -I стабов) и дальше
 * весь графический стек. packet_host_migration.c нужны только эти две
 * декларации. */
#include <PR/ultratypes.h>

extern s16 gCurrSaveFileNum;

void save_file_do_save(s32 fileIndex, s8 forceSave);

#endif
