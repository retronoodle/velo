/* Runtime loading of SQLite. See sqlitedyn.h. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200809L
#endif

#include <stddef.h>

#include "sqlitedyn.h"

#ifdef _WIN32
const SqliteApi *sqlitedyn_get(void) { return NULL; }
#else
#include <dlfcn.h>

/* POSIX's way of turning dlsym's void * into a function pointer. */
#define LOAD(name) \
    do { *(void **)(&api.name) = dlsym(lib, "sqlite3_" #name); if (!api.name) ok = 0; } while (0)

const SqliteApi *sqlitedyn_get(void) {
    static SqliteApi api;
    static int state = 0;   /* 0 not tried, 1 loaded, -1 unavailable */
    if (state) return state > 0 ? &api : NULL;
    state = -1;

#ifdef __APPLE__
    void *lib = dlopen("libsqlite3.dylib", RTLD_NOW | RTLD_LOCAL);
#else
    void *lib = dlopen("libsqlite3.so.0", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!lib) return NULL;

    int ok = 1;
    LOAD(open_v2);
    LOAD(close_v2);
    LOAD(busy_timeout);
    LOAD(exec);
    LOAD(prepare_v2);
    LOAD(bind_text);
    LOAD(step);
    LOAD(column_text);
    LOAD(column_int64);
    LOAD(column_double);
    LOAD(finalize);
    if (!ok) {
        dlclose(lib);
        return NULL;
    }
    state = 1;
    return &api;
}
#endif
