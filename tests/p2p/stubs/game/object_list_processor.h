#ifndef P2P_TEST_OBJECT_LIST_PROCESSOR_H
#define P2P_TEST_OBJECT_LIST_PROCESSOR_H
/* В реальной игре gCurrentObject объявлен в object_list_processor.h;
 * sync_object.c использует его без локального extern в sync_object_forget. */

struct Object;

extern struct Object* gCurrentObject;

#endif
