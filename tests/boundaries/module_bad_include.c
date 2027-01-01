/* A module must leave threads to the port. */
#include <pthread.h>

void module_bad(void);
void module_bad(void) { (void)pthread_self(); }
