/* Mac stand-in (mac/spu_sim) */
#define spu_thread_throw_event(port, d0, d1) ((void)(port), (void)(d0), (void)(d1))
#define spu_thread_exit(x) ((void)(x))
