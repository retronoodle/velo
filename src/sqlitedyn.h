/* The system SQLite library, loaded at runtime so velo needs nothing extra to build or run.
   Only the calls the agent pane uses are resolved. POSIX only. */
#ifndef SQLITEDYN_H
#define SQLITEDYN_H

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

/* Values from the SQLite ABI, which is stable. */
#define SQLD_OK 0
#define SQLD_ROW 100
#define SQLD_DONE 101
#define SQLD_OPEN_READONLY 0x1
#define SQLD_OPEN_READWRITE 0x2
#define SQLD_OPEN_CREATE 0x4

typedef struct {
    int (*open_v2)(const char *, sqlite3 **, int, const char *);
    int (*close_v2)(sqlite3 *);
    int (*busy_timeout)(sqlite3 *, int);
    int (*exec)(sqlite3 *, const char *, int (*)(void *, int, char **, char **), void *, char **);
    int (*prepare_v2)(sqlite3 *, const char *, int, sqlite3_stmt **, const char **);
    int (*bind_text)(sqlite3_stmt *, int, const char *, int, void (*)(void *));
    int (*step)(sqlite3_stmt *);
    const unsigned char *(*column_text)(sqlite3_stmt *, int);
    long long (*column_int64)(sqlite3_stmt *, int);
    double (*column_double)(sqlite3_stmt *, int);
    int (*finalize)(sqlite3_stmt *);
} SqliteApi;

/* The loaded library, or NULL when it isn't installed. Loads on the first call. */
const SqliteApi *sqlitedyn_get(void);

#endif
