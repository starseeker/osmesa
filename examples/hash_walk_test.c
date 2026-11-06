/* Public-domain regression for callbacks that remove hash entries. */
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif
#include "main/imports.h"
#include "main/hash.h"

/* The standalone hash test does not need a rendering context or log sink. */
void _mesa_problem(const __GLcontext *ctx, const char *format, ...)
{ (void) ctx; fprintf(stderr, "%s\n", format); abort(); }
void _mesa_debug(const __GLcontext *ctx, const char *format, ...)
{ (void) ctx; (void) format; }

struct walk_state {
    struct _mesa_HashTable *table;
    unsigned visited;
};

struct lookup_state {
    struct _mesa_HashTable *table;
    int value;
};

#ifdef _WIN32
static DWORD WINAPI
#else
static void *
#endif
modify_bucket(void *arg)
{
    struct lookup_state *state = (struct lookup_state *) arg;
    unsigned i;
    for (i = 0; i < 100000; i++) {
        _mesa_HashInsert(state->table, 1024, &state->value);
        _mesa_HashRemove(state->table, 1024);
    }
    return 0;
}

static int
check_concurrent_lookup(void)
{
    struct lookup_state state;
    unsigned i;
    int failed = 0;
#ifdef _WIN32
    HANDLE thread;
#else
    pthread_t thread;
#endif
    state.table = _mesa_NewHashTable();
    state.value = 42;
    if (!state.table) return 1;
    _mesa_HashInsert(state.table, 1, &state.value);
#ifdef _WIN32
    thread = CreateThread(NULL, 0, modify_bucket, &state, 0, NULL);
    if (!thread) return 1;
#else
    if (pthread_create(&thread, NULL, modify_bucket, &state)) return 1;
#endif
    for (i = 0; i < 200000; i++) {
        if (_mesa_HashLookup(state.table, 1) != &state.value)
            failed = 1;
    }
#ifdef _WIN32
    if (WaitForSingleObject(thread, INFINITE) != WAIT_OBJECT_0) return 1;
    CloseHandle(thread);
#else
    if (pthread_join(thread, NULL)) return 1;
#endif
    _mesa_HashRemove(state.table, 1);
    /* Force the slow free-key search, which already holds the table lock. */
    _mesa_HashInsert(state.table, ~0u - 1, &state.value);
    failed |= _mesa_HashFindFreeKeyBlock(state.table, 2) != 1;
    _mesa_HashRemove(state.table, ~0u - 1);
    _mesa_DeleteHashTable(state.table);
    puts("concurrent lookup and free-key search passed");
    return failed;
}

static void remove_entry(GLuint key, void *data, void *user)
{
    struct walk_state *state = (struct walk_state *) user;
    (void) data;
    state->visited++;
    _mesa_HashRemove(state->table, key);
    /* The callback may remove another entry in the same bucket as well. */
    if (key == 1)
        _mesa_HashRemove(state->table, 1024);
}

int main(void)
{
    struct walk_state state;
    int value = 1;
    if (check_concurrent_lookup()) return 1;
    state.table = _mesa_NewHashTable();
    state.visited = 0;
    if (!state.table) return 1;
    _mesa_HashInsert(state.table, 1, &value);
    _mesa_HashInsert(state.table, 1024, &value);
    _mesa_HashInsert(state.table, 2047, &value);
    _mesa_HashWalk(state.table, remove_entry, &state);
    if (_mesa_HashFirstEntry(state.table) != 0 ||
        state.visited < 2 || state.visited > 3) return 1;
    _mesa_DeleteHashTable(state.table);
    puts("hash walk removal passed");
    return 0;
}
