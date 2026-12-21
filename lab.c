#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef enum fit_mode {
    FIT_FIRST,
    FIT_BEST,
    FIT_WORST
} fit_mode;

typedef void *(*alloc_fn)(void *buffer, size_t sz);
typedef void (*dealloc_fn)(void *buffer, void *ptr);

typedef enum blk_state {
    BLK_FREE,
    BLK_BUSY
} blk_state;

typedef void *ctx_t;
typedef void *blk_t;

#define MIN_SZ 32
#define MAX_HND 64

typedef struct blk_hdr {
    size_t sz;
    void *owner;
    blk_state state;
} blk_hdr;

typedef struct mgr_t {
    void *init_ctx;
    dealloc_fn dealloc;
    size_t data_off;
    size_t data_sz;
    fit_mode fit_mode;
} mgr_t;

size_t round2(size_t x) {
    size_t p = MIN_SZ;
    while (p < x) p *= 2;
    return p;
}

blk_hdr *hdr_at(const mgr_t *mgr, size_t off) {
    return (blk_hdr *)((char *)mgr + mgr->data_off + off);
}

static blk_hdr *find_at(mgr_t *mgr, size_t off) {
    size_t cur = 0;
    while (cur < off) cur += hdr_at(mgr, cur)->sz;
    return cur == off ? hdr_at(mgr, off) : NULL;
}

blk_hdr *find_free(mgr_t *mgr, size_t sz) {
    blk_hdr *best = NULL;
    size_t off = 0;

    while (off < mgr->data_sz) {
        blk_hdr *blk = hdr_at(mgr, off);
        if (blk->state == BLK_FREE && blk->sz >= sz) {
            if (mgr->fit_mode == FIT_FIRST) return blk;
            if (!best ||
                (mgr->fit_mode == FIT_BEST && blk->sz < best->sz) ||
                (mgr->fit_mode == FIT_WORST && blk->sz > best->sz))
                best = blk;
        }
        off += blk->sz;
    }
    return best;
}

int m_init(ctx_t init_ctx, ctx_t *out,
    alloc_fn alloc, dealloc_fn dealloc,
    size_t space, fit_mode mode) {
    mgr_t *mgr;
    blk_hdr *first;
    size_t data_off, data_sz;

    if (!out || !alloc || !dealloc || !space) {
        return -1;
    }

    data_off = (sizeof(mgr_t) + MIN_SZ - 1) / MIN_SZ * MIN_SZ;
    data_sz = round2(space);
    mgr = alloc(init_ctx, data_off + data_sz);
    if (!mgr) return -1;

    mgr->init_ctx = init_ctx;
    mgr->dealloc = dealloc;
    mgr->data_off = data_off;
    mgr->data_sz = data_sz;
    mgr->fit_mode = mode;

    first = hdr_at(mgr, 0);
    first->sz = data_sz;
    first->owner = mgr;
    first->state = BLK_FREE;
    *out = mgr;
    return 0;
}

int m_deinit(ctx_t *out) {
    mgr_t *mgr;
    if (!out || !*out) return -1;
    mgr = *out;
    mgr->dealloc(mgr->init_ctx, mgr);
    *out = NULL;
    return 0;
}

int m_alloc(ctx_t ctx, size_t sz, blk_t *out) {
    mgr_t *mgr;
    blk_hdr *blk;
    size_t need;

    if (!ctx || !out) {
        return -1;
    }
    mgr = ctx;
    need = round2(sz + sizeof(blk_hdr));
    blk = find_free(mgr, need);
    if (!blk) return -1;

    while (blk->sz / 2 >= need) {
        size_t half = blk->sz / 2;
        blk_hdr *right = (blk_hdr *)((char *)blk + half);
        right->sz = half;
        right->owner = mgr;
        right->state = BLK_FREE;
        blk->sz = half;
    }

    blk->owner = mgr;
    blk->state = BLK_BUSY;
    *out = (char *)blk + sizeof(blk_hdr);
    return 0;
}

int m_free(ctx_t ctx, blk_t *out) {
    mgr_t *mgr;
    blk_hdr *blk;
    uintptr_t data, ptr;
    size_t off;

    if (!ctx || !out || !*out) return -1;
    mgr = ctx;
    data = (uintptr_t)mgr + mgr->data_off;
    ptr = (uintptr_t)*out;
    if (ptr < data + sizeof(blk_hdr) || ptr >= data + mgr->data_sz) return -1;

    blk = (blk_hdr *)(ptr - sizeof(blk_hdr));
    if (blk->owner != mgr) return -1;
    if (blk->state != BLK_BUSY) return -1;

    off = (size_t)((uintptr_t)blk - data);
    for (;;) {
        size_t sz = blk->sz;
        size_t buddy_off = off ^ sz;
        blk_hdr *buddy;

        // ищем двойника
        if (buddy_off + sz > mgr->data_sz) break;
        buddy = find_at(mgr, buddy_off);
        if (!buddy || buddy->state != BLK_FREE || buddy->sz != sz) break;
        if (buddy_off < off) {
            off = buddy_off;
            blk = buddy;
        }
        blk->sz = sz * 2;
    }

    blk->owner = mgr;
    blk->state = BLK_FREE;
    *out = NULL;
    return 0;
}

int m_dump(ctx_t const ctx,
    void (*cb)(ctx_t const ctx, void const *ptr,
        size_t sz, blk_state state)) {
    mgr_t *mgr;
    size_t off;

    if (!ctx || !cb) return -1;
    mgr = (mgr_t *)ctx;
    for (off = 0; off < mgr->data_sz;) {
        blk_hdr *blk = hdr_at(mgr, off);
        cb(ctx, (void const *)off, blk->sz - sizeof(blk_hdr), blk->state);
        off += blk->sz;
    }
    return 0;
}

int m_set_mode(ctx_t ctx, fit_mode mode) {
    if (!ctx || mode > FIT_WORST) return -1;
    ((mgr_t *)ctx)->fit_mode = mode;
    return 0;
}

static void *std_alloc(void *buffer, size_t sz) {
    blk_t blk = NULL;
    if (!buffer) return malloc(sz);
    if (m_alloc(buffer, sz, &blk) != 0) return NULL;
    return blk;
}

static void std_free(void *buffer, void *ptr) {
    blk_t blk = ptr;
    if (!buffer) {
        free(ptr);
        return;
    }
    m_free(buffer, &blk);
}

typedef struct {
    char *id;
    char *name;
    char *surname;
    int day, month, year;
    long age_days;
} rec;

typedef struct {
    ctx_t alloc;
    rec *buffer;
    size_t cap, sz;
} arr;

static long age_days(int day, int month, int year) {
    struct tm birth = { 0 };
    time_t now = time(NULL);
    struct tm *cur = localtime(&now);
    struct tm today;
    double days;

    if (!cur) return 0;
    today = *cur;
    birth.tm_mday = day;
    birth.tm_mon = month - 1;
    birth.tm_year = year - 1900;
    days = difftime(mktime(&today), mktime(&birth)) / 86400.0;
    return (long)(days >= 0 ? days + 0.5 : days - 0.5);
}

static void free_blk(arr *a, void *ptr) {
    blk_t blk = ptr;
    if (ptr) m_free(a->alloc, &blk);
}

static char *dup(ctx_t alloc, const char *text) {
    blk_t blk = NULL;
    if (m_alloc(alloc, strlen(text) + 1, &blk) != 0) return NULL;
    strcpy((char *)blk, text);
    return (char *)blk;
}

static int add(arr *a, const char *id, const char *name,
    const char *surname, int day, int month, int year) {
    char *id_c, *name_c, *surname_c;
    size_t pos, i;
    long age;

    if (a->sz == a->cap) {
        size_t new_cap = a->cap ? a->cap * 2 : 4;
        blk_t new_buf = NULL;
        rec *p;

        // расширяем буфер
        if (m_alloc(a->alloc, new_cap * sizeof(rec), &new_buf) != 0)
            return -1;
        p = new_buf;
        if (a->buffer) {
            memcpy(p, a->buffer, a->sz * sizeof(rec));
            free_blk(a, a->buffer);
        }
        a->buffer = p;
        a->cap = new_cap;
    }

    id_c = dup(a->alloc, id);
    name_c = dup(a->alloc, name);
    surname_c = dup(a->alloc, surname);
    if (!id_c || !name_c || !surname_c) {
        free_blk(a, id_c);
        free_blk(a, name_c);
        free_blk(a, surname_c);
        return -1;
    }

    age = age_days(day, month, year);
    pos = a->sz;
    for (i = 0; i < a->sz; ++i) {
        if (a->buffer[i].age_days < age) {
            pos = i;
            break;
        }
    }

    // сдвигаем хвост
    memmove(&a->buffer[pos + 1], &a->buffer[pos],
        (a->sz - pos) * sizeof(rec));
    a->buffer[pos].id = id_c;
    a->buffer[pos].name = name_c;
    a->buffer[pos].surname = surname_c;
    a->buffer[pos].day = day;
    a->buffer[pos].month = month;
    a->buffer[pos].year = year;
    a->buffer[pos].age_days = age;
    a->sz++;
    return 0;
}

static void del(arr *a, const char *id) {
    size_t i = 0;
    while (i < a->sz) {
        if (strcmp(a->buffer[i].id, id) == 0) {
            free_blk(a, a->buffer[i].id);
            free_blk(a, a->buffer[i].name);
            free_blk(a, a->buffer[i].surname);
            memmove(&a->buffer[i], &a->buffer[i + 1],
                (a->sz - i - 1) * sizeof(rec));
            a->sz--;
        } else {
            i++;
        }
    }
}

void show(const arr *a) {
    size_t i;
    printf("size=%zu capacity=%zu\n", a->sz, a->cap);
    for (i = 0; i < a->sz; ++i) {
        const rec *p = &a->buffer[i];
        printf("  id=%s, %s %s, %02d.%02d.%04d, age=%ld days\n", p->id,
            p->name, p->surname, p->day, p->month, p->year, p->age_days);
    }
}

void clear(arr *a) {
    size_t i;
    for (i = 0; i < a->sz; ++i) {
        free_blk(a, a->buffer[i].id);
        free_blk(a, a->buffer[i].name);
        free_blk(a, a->buffer[i].surname);
    }
    free_blk(a, a->buffer);
    a->buffer = NULL;
    a->cap = a->sz = 0;
}

static void process_commands_file(arr *a, const char *path) {
    FILE *f = fopen(path, "r");
    char line[512];

    if (!f) {
        printf("Could not open commands file: %s\n", path);
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        char id[64], name[64], surname[64];
        int d, m, y;

        if (strncmp(line, "add ", 4) == 0) {
            if (sscanf(line + 4, "%63s %63s %63s %d.%d.%d", id, name,
                    surname, &d, &m, &y) == 6 &&
                add(a, id, name, surname, d, m, y) != 0)
                puts("Could not add person");
        } else if (strncmp(line, "remove ", 7) == 0) {
            if (sscanf(line + 7, "%63s", id) == 1) del(a, id);
        }
    }
    fclose(f);
}

static int fit_mode_from_string(const char *text, fit_mode *mode) {
    if (strcmp(text, "first") == 0) *mode = FIT_FIRST;
    else if (strcmp(text, "best") == 0) *mode = FIT_BEST;
    else if (strcmp(text, "worst") == 0) *mode = FIT_WORST;
    else return -1;
    return 0;
}

static void dump_callback(ctx_t const mgr, void const *ptr,
    size_t sz, blk_state state) {
    if (!mgr) return;
    printf("  [%4zu | %4zu] %c\n", (size_t)(uintptr_t)ptr, sz,
        state == BLK_BUSY ? 'O' : 'F');
}

static void print_dump(ctx_t mgr) {
    puts("blocks: (offset|size) state");
    puts("F=free O=occupied");
    m_dump(mgr, dump_callback);
}

static void help(void) {
    puts("alloc N | free N | dump | mode first|best|worst | quit");
}

static void cli_loop(ctx_t mgr) {
    blk_t handles[MAX_HND] = { 0 };
    char line[512];
    size_t i;

    puts("Memory CLI. Type help for commands.");
    for (;;) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\r\n")] = '\0';

        if (strncmp(line, "alloc ", 6) == 0) {
            size_t sz = (size_t)strtoull(line + 6, NULL, 10);
            blk_t blk = NULL;

            if (m_alloc(mgr, sz, &blk) != 0) {
                puts("Could not allocate block");
                continue;
            }
            for (i = 0; i < MAX_HND && handles[i]; ++i) ;
            if (i == MAX_HND) {
                m_free(mgr, &blk);
                puts("No free handle slots");
                continue;
            }
            handles[i] = blk;
            printf("Allocated block #%zu\n", i);
        } else if (strncmp(line, "free ", 5) == 0) {
            size_t n = (size_t)strtoull(line + 5, NULL, 10);

            if (n >= MAX_HND || !handles[n]) {
                puts("No such block");
                continue;
            }
            if (m_free(mgr, &handles[n]) != 0) {
                puts("Could not free block");
                continue;
            }
            printf("Freed block #%zu\n", n);
        } else if (strcmp(line, "dump") == 0) {
            print_dump(mgr);
        } else if (strncmp(line, "mode ", 5) == 0) {
            fit_mode mode;
            if (fit_mode_from_string(line + 5, &mode) == 0 &&
                m_set_mode(mgr, mode) == 0)
                puts("fit mode set");
            else
                puts("bad mode");
        } else if (strcmp(line, "merge") == 0) {
            puts("free a block to trigger buddy merge");
        } else if (strcmp(line, "help") == 0) {
            help();
        } else if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0) {
            break;
        } else if (line[0] != '\0') {
            puts("Unknown command. Type help.");
        }
    }

    for (i = 0; i < MAX_HND; ++i)
        if (handles[i]) m_free(mgr, &handles[i]);
}

static void usage(const char *prog) {
    printf("usage: %s <memory> <first|best|worst> <file|->\n", prog);
}

int lab_run(int argc, char **argv) {
    size_t space;
    fit_mode mode;
    ctx_t mgr = NULL;
    blk_t s_blk = NULL;
    blk_t p_blk = NULL;
    arr a;
    int *nums;
    int count = 0, n;

    if (argc != 4) {
        usage(argv[0]);
        return 1;
    }
    space = (size_t)strtoull(argv[1], NULL, 10);
    if (!space || fit_mode_from_string(argv[2], &mode) != 0) {
        usage(argv[0]);
        return 1;
    }
    if (m_init(NULL, &mgr, std_alloc, std_free, space, mode) != 0)
        return 1;

    if (m_alloc(mgr, strlen("It works!") + 1, &s_blk) != 0) {
        m_deinit(&mgr);
        return 1;
    }
    strcpy((char *)s_blk, "It works!");

    if (m_alloc(mgr, 25 * sizeof(int), &p_blk) != 0) {
        m_deinit(&mgr);
        return 1;
    }
    nums = p_blk;
    for (n = 2; count < 25; ++n) {
        int prime = 1, divisor;
        for (divisor = 2; divisor * divisor <= n; ++divisor) {
            if (n % divisor == 0) {
                prime = 0;
                break;
            }
        }
        if (prime) nums[count++] = n;
    }

    a.alloc = mgr;
    a.buffer = NULL;
    a.cap = a.sz = 0;
    if (strcmp(argv[3], "-") == 0) cli_loop(mgr);
    else process_commands_file(&a, argv[3]);

    puts("\nADT data:");
    show(&a);
    puts("\nMemory after commands:");
    print_dump(mgr);

    clear(&a);
    m_free(mgr, &s_blk);
    m_free(mgr, &p_blk);
    puts("\nMemory after free:");
    print_dump(mgr);
    m_deinit(&mgr);
    return 0;
}
