#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef enum allocator_fit_mode {
    ALLOCATOR_FIT_MODE_FIRST,
    ALLOCATOR_FIT_MODE_BEST,
    ALLOCATOR_FIT_MODE_WORST
} allocator_fit_mode;

typedef void *(*allocate_implementation)(void *buffer, size_t block_size);
typedef void (*deallocate_implementation)(void *buffer, void *to_deallocate);

typedef enum allocator_block_state {
    ALLOCATOR_BLOCK_STATE_ANCILLARY,
    ALLOCATOR_BLOCK_STATE_OCCUPIED
} allocator_block_state;

typedef void *allocator_context;
typedef void *allocator_block;

#define MIN_BLOCK 32
#define MAX_HANDLES 64

typedef struct block_header {
    size_t size;
    struct block_header *next_free;
    void *owner;
    allocator_block_state state;
} block_header;

typedef struct allocator {
    void *init_context;
    deallocate_implementation deallocate;
    size_t data_offset;
    size_t data_size;
    block_header *free_list;
    allocator_fit_mode fit_mode;
} allocator;

static size_t round_up_pow2(size_t x) {
    size_t p = MIN_BLOCK;
    while (p < x) p *= 2;
    return p;
}

static size_t block_offset(const allocator *a, const block_header *b) {
    return (size_t)((uintptr_t)b - ((uintptr_t)a + a->data_offset));
}

static block_header *header_at(const allocator *a, size_t offset) {
    return (block_header *)((char *)a + a->data_offset + offset);
}

static void list_remove(allocator *a, block_header *target) {
    block_header **link = &a->free_list;
    while (*link && *link != target) link = &(*link)->next_free;
    if (*link) *link = target->next_free;
}

static block_header *find_free_at(allocator *a, size_t offset, size_t size) {
    block_header *b;
    for (b = a->free_list; b; b = b->next_free)
        if (b->size == size && block_offset(a, b) == offset) return b;
    return NULL;
}

static block_header *find_free_block(allocator *a, size_t size) {
    block_header *best = NULL;
    block_header *b;

    for (b = a->free_list; b; b = b->next_free) {
        if (b->size < size) continue;
        if (a->fit_mode == ALLOCATOR_FIT_MODE_FIRST) return b;
        if (!best ||
            (a->fit_mode == ALLOCATOR_FIT_MODE_BEST && b->size < best->size) ||
            (a->fit_mode == ALLOCATOR_FIT_MODE_WORST && b->size > best->size))
            best = b;
    }
    return best;
}

int allocator_init(allocator_context init_context, allocator_context *to_init,
    allocate_implementation allocate, deallocate_implementation deallocate,
    size_t available_space_size, allocator_fit_mode initial_fit_mode) {
    allocator *a;
    block_header *first;
    size_t data_offset, data_size;

    if (!to_init || !allocate || !deallocate || !available_space_size ||
        initial_fit_mode > ALLOCATOR_FIT_MODE_WORST) return -1;

    data_offset = (sizeof(allocator) + MIN_BLOCK - 1) / MIN_BLOCK * MIN_BLOCK;
    data_size = round_up_pow2(available_space_size);
    a = allocate(init_context, data_offset + data_size);
    if (!a) return -1;

    a->init_context = init_context;
    a->deallocate = deallocate;
    a->data_offset = data_offset;
    a->data_size = data_size;
    a->free_list = NULL;
    a->fit_mode = initial_fit_mode;

    first = header_at(a, 0);
    first->size = data_size;
    first->next_free = NULL;
    first->owner = a;
    first->state = ALLOCATOR_BLOCK_STATE_ANCILLARY;
    a->free_list = first;
    *to_init = a;
    return 0;
}

int allocator_deinit(allocator_context *to_deinit) {
    allocator *a;
    if (!to_deinit || !*to_deinit) return -1;
    a = *to_deinit;
    a->deallocate(a->init_context, a);
    *to_deinit = NULL;
    return 0;
}

int allocator_malloc(allocator_context context, size_t block_size,
    allocator_block *result_target) {
    allocator *a;
    block_header *block;
    size_t rounded;

    if (!context || !result_target || !block_size) return -1;
    a = context;
    rounded = round_up_pow2(block_size + sizeof(block_header));
    block = find_free_block(a, rounded);
    if (!block) return -1;

    list_remove(a, block);
    while (block->size / 2 >= rounded) {
        size_t half = block->size / 2;
        block_header *right = (block_header *)((char *)block + half);
        right->size = half;
        right->next_free = a->free_list;
        right->owner = a;
        right->state = ALLOCATOR_BLOCK_STATE_ANCILLARY;
        a->free_list = right;
        block->size = half;
    }

    block->next_free = NULL;
    block->owner = a;
    block->state = ALLOCATOR_BLOCK_STATE_OCCUPIED;
    *result_target = (char *)block + sizeof(block_header);
    return 0;
}

int allocator_free(allocator_context context, allocator_block *to_deallocate) {
    allocator *a;
    block_header *block;
    uintptr_t data, pointer;
    size_t offset;

    if (!context || !to_deallocate || !*to_deallocate) return -1;
    a = context;
    data = (uintptr_t)a + a->data_offset;
    pointer = (uintptr_t)*to_deallocate;
    if (pointer < data + sizeof(block_header) ||
        pointer >= data + a->data_size) return -1;

    block = (block_header *)(pointer - sizeof(block_header));
    if (block->owner != a) return -1;
    if (block->state != ALLOCATOR_BLOCK_STATE_OCCUPIED) return -1;

    offset = (size_t)((uintptr_t)block - data);
    for (;;) {
        size_t size = block->size;
        size_t buddy_offset = offset ^ size;
        block_header *buddy;

        if (buddy_offset + size > a->data_size) break;
        buddy = find_free_at(a, buddy_offset, size);
        if (!buddy) break;
        list_remove(a, buddy);
        if (buddy_offset < offset) {
            offset = buddy_offset;
            block = buddy;
        }
        block->size = size * 2;
    }

    block->owner = a;
    block->state = ALLOCATOR_BLOCK_STATE_ANCILLARY;
    block->next_free = a->free_list;
    a->free_list = block;
    *to_deallocate = NULL;
    return 0;
}

int allocator_dump(allocator_context const custom_manager,
    void (*block_dump_callback)(allocator_context const custom_manager,
        void const *block_local_address_shift, size_t block_size,
        allocator_block_state block_state)) {
    allocator *a;
    size_t offset;

    if (!custom_manager || !block_dump_callback) return -1;
    a = (allocator *)custom_manager;
    for (offset = 0; offset < a->data_size;) {
        block_header *b = header_at(a, offset);
        block_dump_callback(custom_manager, (void const *)(uintptr_t)offset,
            b->size - sizeof(block_header), b->state);
        offset += b->size;
    }
    return 0;
}

int allocator_set_fit_mode(allocator_context target,
    allocator_fit_mode to_set) {
    if (!target || to_set > ALLOCATOR_FIT_MODE_WORST) return -1;
    ((allocator *)target)->fit_mode = to_set;
    return 0;
}

static void *std_allocate(void *buffer, size_t block_size) {
    allocator_block block = NULL;
    if (!buffer) return malloc(block_size);
    if (allocator_malloc(buffer, block_size, &block) != 0) return NULL;
    return block;
}

static void std_deallocate(void *buffer, void *to_deallocate) {
    allocator_block block = to_deallocate;
    if (!buffer) {
        free(to_deallocate);
        return;
    }
    allocator_free(buffer, &block);
}

typedef struct {
    char *id;
    char *name;
    char *surname;
    int day, month, year;
    long age_days;
} person;

typedef struct {
    allocator_context alloc;
    person *buffer;
    size_t capacity, size;
} person_array;

static long age_in_days(int day, int month, int year) {
    struct tm birth = { 0 };
    time_t now = time(NULL);
    struct tm *current = localtime(&now);
    struct tm today;
    double days;

    if (!current) return 0;
    today = *current;
    birth.tm_mday = day;
    birth.tm_mon = month - 1;
    birth.tm_year = year - 1900;
    birth.tm_hour = 12;
    birth.tm_isdst = -1;
    today.tm_hour = 12;
    today.tm_min = 0;
    today.tm_sec = 0;
    today.tm_isdst = -1;
    days = difftime(mktime(&today), mktime(&birth)) / 86400.0;
    return (long)(days >= 0 ? days + 0.5 : days - 0.5);
}

static void adt_free_block(person_array *a, void *pointer) {
    allocator_block block = pointer;
    if (pointer) allocator_free(a->alloc, &block);
}

static char *adt_strdup(allocator_context alloc, const char *text) {
    allocator_block block = NULL;
    if (allocator_malloc(alloc, strlen(text) + 1, &block) != 0) return NULL;
    strcpy((char *)block, text);
    return (char *)block;
}

static int adt_add(person_array *a, const char *id, const char *name,
    const char *surname, int day, int month, int year) {
    char *id_copy, *name_copy, *surname_copy;
    size_t position, i;
    long age;

    if (a->size == a->capacity) {
        size_t new_capacity = a->capacity ? a->capacity * 2 : 4;
        allocator_block new_buffer = NULL;
        person *grown;

        if (allocator_malloc(a->alloc, new_capacity * sizeof(person),
                &new_buffer) != 0) return -1;
        grown = new_buffer;
        if (a->buffer) {
            memcpy(grown, a->buffer, a->size * sizeof(person));
            adt_free_block(a, a->buffer);
        }
        a->buffer = grown;
        a->capacity = new_capacity;
    }

    id_copy = adt_strdup(a->alloc, id);
    name_copy = adt_strdup(a->alloc, name);
    surname_copy = adt_strdup(a->alloc, surname);
    if (!id_copy || !name_copy || !surname_copy) {
        adt_free_block(a, id_copy);
        adt_free_block(a, name_copy);
        adt_free_block(a, surname_copy);
        return -1;
    }

    age = age_in_days(day, month, year);
    position = a->size;
    for (i = 0; i < a->size; ++i) {
        if (a->buffer[i].age_days < age) {
            position = i;
            break;
        }
    }

    memmove(&a->buffer[position + 1], &a->buffer[position],
        (a->size - position) * sizeof(person));
    a->buffer[position].id = id_copy;
    a->buffer[position].name = name_copy;
    a->buffer[position].surname = surname_copy;
    a->buffer[position].day = day;
    a->buffer[position].month = month;
    a->buffer[position].year = year;
    a->buffer[position].age_days = age;
    a->size++;
    return 0;
}

static void adt_remove(person_array *a, const char *id) {
    size_t i = 0;
    while (i < a->size) {
        if (strcmp(a->buffer[i].id, id) == 0) {
            adt_free_block(a, a->buffer[i].id);
            adt_free_block(a, a->buffer[i].name);
            adt_free_block(a, a->buffer[i].surname);
            memmove(&a->buffer[i], &a->buffer[i + 1],
                (a->size - i - 1) * sizeof(person));
            a->size--;
        } else {
            i++;
        }
    }
}

static void adt_print(const person_array *a) {
    size_t i;
    printf("size=%zu capacity=%zu\n", a->size, a->capacity);
    for (i = 0; i < a->size; ++i) {
        const person *p = &a->buffer[i];
        printf("  id=%s, %s %s, %02d.%02d.%04d, age=%ld days\n", p->id,
            p->name, p->surname, p->day, p->month, p->year, p->age_days);
    }
}

static void adt_free(person_array *a) {
    size_t i;
    for (i = 0; i < a->size; ++i) {
        adt_free_block(a, a->buffer[i].id);
        adt_free_block(a, a->buffer[i].name);
        adt_free_block(a, a->buffer[i].surname);
    }
    adt_free_block(a, a->buffer);
    a->buffer = NULL;
    a->capacity = a->size = 0;
}

static void process_commands_file(person_array *a, const char *path) {
    FILE *file = fopen(path, "r");
    char line[512];

    if (!file) {
        printf("Could not open commands file: %s\n", path);
        return;
    }
    while (fgets(line, sizeof(line), file)) {
        char id[64], name[64], surname[64];
        int day, month, year;

        if (strncmp(line, "add ", 4) == 0) {
            if (sscanf(line + 4, "%63s %63s %63s %d.%d.%d", id, name,
                    surname, &day, &month, &year) == 6 &&
                adt_add(a, id, name, surname, day, month, year) != 0)
                puts("Could not add person");
        } else if (strncmp(line, "remove ", 7) == 0) {
            if (sscanf(line + 7, "%63s", id) == 1) adt_remove(a, id);
        }
    }
    fclose(file);
}

static int fit_mode_from_string(const char *text, allocator_fit_mode *mode) {
    if (strcmp(text, "first") == 0) *mode = ALLOCATOR_FIT_MODE_FIRST;
    else if (strcmp(text, "best") == 0) *mode = ALLOCATOR_FIT_MODE_BEST;
    else if (strcmp(text, "worst") == 0) *mode = ALLOCATOR_FIT_MODE_WORST;
    else return -1;
    return 0;
}

static void dump_callback(allocator_context const manager, void const *shift,
    size_t size, allocator_block_state state) {
    (void)manager;
    printf("  [%4zu | %4zu] %s\n", (size_t)(uintptr_t)shift, size,
        state == ALLOCATOR_BLOCK_STATE_OCCUPIED ? "occupied" : "free");
}

static void print_dump(allocator_context manager) {
    puts("Memory blocks [offset | usable size]:");
    allocator_dump(manager, dump_callback);
}

static void cli_help(void) {
    puts("Commands: alloc <size>, free <n>, dump, help, quit");
}

static void cli_loop(allocator_context manager) {
    allocator_block handles[MAX_HANDLES] = { 0 };
    char line[512];
    size_t i;

    puts("Memory CLI. Type help for commands.");
    for (;;) {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin)) break;
        line[strcspn(line, "\r\n")] = '\0';

        if (strncmp(line, "alloc ", 6) == 0) {
            size_t size = (size_t)strtoull(line + 6, NULL, 10);
            allocator_block block = NULL;

            if (allocator_malloc(manager, size, &block) != 0) {
                puts("Could not allocate block");
                continue;
            }
            for (i = 0; i < MAX_HANDLES && handles[i]; ++i) ;
            if (i == MAX_HANDLES) {
                allocator_free(manager, &block);
                puts("No free handle slots");
                continue;
            }
            handles[i] = block;
            printf("Allocated block #%zu\n", i);
        } else if (strncmp(line, "free ", 5) == 0) {
            size_t index = (size_t)strtoull(line + 5, NULL, 10);

            if (index >= MAX_HANDLES || !handles[index]) {
                puts("No such block");
                continue;
            }
            if (allocator_free(manager, &handles[index]) != 0) {
                puts("Could not free block");
                continue;
            }
            printf("Freed block #%zu\n", index);
        } else if (strcmp(line, "dump") == 0) {
            print_dump(manager);
        } else if (strcmp(line, "help") == 0) {
            cli_help();
        } else if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0) {
            break;
        } else if (line[0] != '\0') {
            puts("Unknown command. Type help.");
        }
    }

    for (i = 0; i < MAX_HANDLES; ++i)
        if (handles[i]) allocator_free(manager, &handles[i]);
}

static void print_usage(const char *program) {
    printf("Usage: %s <memory_size> <first|best|worst> <commands_file|->\n",
        program);
}

int lab_run(int argc, char **argv) {
    size_t space;
    allocator_fit_mode mode;
    allocator_context manager = NULL;
    allocator_block string_block = NULL;
    allocator_block primes_block = NULL;
    person_array adt;
    int *primes;
    int count = 0, n;

    if (argc != 4) {
        print_usage(argv[0]);
        return 1;
    }
    space = (size_t)strtoull(argv[1], NULL, 10);
    if (!space || fit_mode_from_string(argv[2], &mode) != 0) {
        print_usage(argv[0]);
        return 1;
    }
    if (allocator_init(NULL, &manager, std_allocate, std_deallocate, space,
            mode) != 0) return 1;

    if (allocator_malloc(manager, strlen("It works!") + 1, &string_block) != 0) {
        allocator_deinit(&manager);
        return 1;
    }
    strcpy((char *)string_block, "It works!");

    if (allocator_malloc(manager, 25 * sizeof(int), &primes_block) != 0) {
        allocator_deinit(&manager);
        return 1;
    }
    primes = primes_block;
    for (n = 2; count < 25; ++n) {
        int prime = 1, divisor;
        for (divisor = 2; divisor * divisor <= n; ++divisor) {
            if (n % divisor == 0) {
                prime = 0;
                break;
            }
        }
        if (prime) primes[count++] = n;
    }

    adt.alloc = manager;
    adt.buffer = NULL;
    adt.capacity = adt.size = 0;
    if (strcmp(argv[3], "-") == 0) cli_loop(manager);
    else process_commands_file(&adt, argv[3]);

    puts("\nADT data:");
    adt_print(&adt);
    puts("\nMemory after commands:");
    print_dump(manager);

    adt_free(&adt);
    allocator_free(manager, &string_block);
    allocator_free(manager, &primes_block);
    puts("\nMemory after free:");
    print_dump(manager);
    allocator_deinit(&manager);
    return 0;
}
