// pthread spin locks for the Mac (included before everything in test_engine's files).
#pragma once
#if defined(__APPLE__)
#include <pthread.h>
typedef pthread_mutex_t pthread_spinlock_t;
inline int pthread_spin_init(pthread_spinlock_t* l, int) { return pthread_mutex_init(l, nullptr); }
inline int pthread_spin_lock(pthread_spinlock_t* l) { return pthread_mutex_lock(l); }
inline int pthread_spin_unlock(pthread_spinlock_t* l) { return pthread_mutex_unlock(l); }
inline int pthread_spin_destroy(pthread_spinlock_t* l) { return pthread_mutex_destroy(l); }
#endif
