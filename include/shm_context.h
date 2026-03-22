#ifndef  SHM_CONTEXT_H
#define SHM_CONTEXT_H


/*공유 메모리 용 헤더*/
#include <sys/ipc.h>
#include <sys/shm.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <signal.h>
#include <fcntl.h>

/*문맥 구조체->contetx_monitor.h 에 있음*/

/*path for shared memory,semaphore*/
#define SHM_NAME "/caafs_context"
#define SEM_NAME "/caafs_sema" /*semaphore name*/

#endif /*SHM_CONTEXT_H*/