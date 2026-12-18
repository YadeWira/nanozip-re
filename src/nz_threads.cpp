#include "nz_threads.h"

#if defined(__GLIBC__)
#include <malloc.h>
#include <pthread.h>
#endif

namespace nzr {

void ConfigureProcessMemory() {
#if defined(__GLIBC__) && defined(M_ARENA_MAX)
    mallopt(M_ARENA_MAX, 4);
#endif
#if defined(__GLIBC__)
    // Each thread reserves the stack limit (8 MiB by default) of address space:
    // 384 MiB for the 48 threads `a -co` runs. Every method, the 294-file corpus
    // at -t8 and 100 MB inputs ran with 1 MiB stacks (`ulimit -s 1024`, which
    // the original itself does not survive); 2 MiB keeps twice that.
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) == 0) {
        if (pthread_attr_setstacksize(&attr, 2u << 20) == 0) (void)pthread_setattr_default_np(&attr);
        pthread_attr_destroy(&attr);
    }
#endif
}

}  // namespace nzr
