#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MIN_BLOCK 32u
#define HEADER_SIZE 32u

typedef struct Block
{
    size_t size;
    struct Block *next;
    int free;
} Block;

enum
{
    FIT_FIRST,
    FIT_BEST,
    FIT_WORST
};

typedef struct Allocator
{
    void *memory;
    size_t data_offset;
    size_t data_size;
    Block *free_list;
    int fit;
} Allocator;

typedef struct
{
    char *id;
    char *name;
    char *surname;
    int day;
    int month;
    int year;
    long age_days;
} Person;

typedef struct PersonArray
{
    Allocator *allocator;
    Person *buffer;
    size_t size;
    size_t capacity;
} PersonArray;

static size_t round_up_power_of_two(size_t value)
{
    size_t result = MIN_BLOCK;
    while (result < value)
        result *= 2;
    return result;
}

static size_t block_offset(const Allocator *allocator, const Block *block)
{
    const char *data = (const char *)allocator->memory + allocator->data_offset;
    return (size_t)((const char *)block - data);
}

static void list_remove(Allocator *allocator, Block *target)
{
    Block **link = &allocator->free_list;
    while (*link && *link != target)
        link = &(*link)->next;
    if (*link)
        *link = target->next;
}

static Block *find_free_block(Allocator *allocator, size_t size)
{
    Block *best = NULL;
    Block *current;

    for (current = allocator->free_list; current; current = current->next)
    {
        if (current->size < size)
            continue;
        if (allocator->fit == FIT_FIRST)
            return current;
        if (!best ||
            (allocator->fit == FIT_BEST && current->size < best->size) ||
            (allocator->fit == FIT_WORST && current->size > best->size))
            best = current;
    }
    return best;
}

Allocator *allocator_create(size_t size, int fit)
{
    Allocator *allocator;
    Block *first;
    size_t data_offset;
    size_t data_size;
    size_t total_size;

    if (size == 0 || fit < FIT_FIRST || fit > FIT_WORST)
        return NULL;

    data_offset = (sizeof(Allocator) + MIN_BLOCK - 1) / MIN_BLOCK * MIN_BLOCK;
    data_size = round_up_power_of_two(size);
    total_size = data_offset + data_size;

    allocator = malloc(total_size);
    if (!allocator)
        return NULL;

    allocator->memory = allocator;
    allocator->data_offset = data_offset;
    allocator->data_size = data_size;
    allocator->free_list = NULL;
    allocator->fit = fit;

    first = (Block *)((char *)allocator->memory + data_offset);
    first->size = data_size;
    first->next = NULL;
    first->free = 1;
    allocator->free_list = first;
    return allocator;
}

void allocator_destroy(Allocator *allocator)
{
    if (allocator)
        free(allocator->memory);
}

int allocator_set_fit(Allocator *allocator, int fit)
{
    if (!allocator || fit < FIT_FIRST || fit > FIT_WORST)
        return -1;
    allocator->fit = fit;
    return 0;
}

static void *alloc_block(Allocator *allocator, size_t size)
{
    Block *block;
    size_t rounded;

    if (!allocator || size == 0)
        return NULL;

    rounded = round_up_power_of_two(size + HEADER_SIZE);
    block = find_free_block(allocator, rounded);
    if (!block)
        return NULL;

    list_remove(allocator, block);
    while (block->size / 2 >= rounded)
    {
        size_t half = block->size / 2;
        Block *right = (Block *)((char *)block + half);
        right->size = half;
        right->next = allocator->free_list;
        right->free = 1;
        allocator->free_list = right;
        block->size = half;
    }

    block->next = NULL;
    block->free = 0;
    return (char *)block + HEADER_SIZE;
}

static int block_in_free_list(const Allocator *allocator, const Block *target,
    size_t size)
{
    const Block *current;
    for (current = allocator->free_list; current; current = current->next)
        if (current == target && current->size == size)
            return 1;
    return 0;
}

static int free_block(Allocator *allocator, void *pointer)
{
    char *data;
    Block *block;
    size_t offset;

    if (!allocator || !pointer)
        return -1;

    data = (char *)allocator->memory + allocator->data_offset;
    if ((char *)pointer < data + HEADER_SIZE ||
        (char *)pointer >= data + allocator->data_size)
        return -1;

    block = (Block *)((char *)pointer - HEADER_SIZE);
    offset = block_offset(allocator, block);
    if (block->free || block->size < MIN_BLOCK ||
        block->size > allocator->data_size ||
        (block->size & (block->size - 1)) != 0 ||
        offset % block->size != 0 ||
        offset + block->size > allocator->data_size)
        return -1;

    while (block->size < allocator->data_size)
    {
        size_t size = block->size;
        size_t buddy_offset = offset ^ size;
        Block *buddy;

        if (buddy_offset + size > allocator->data_size)
            break;
        buddy = (Block *)(data + buddy_offset);
        if (!block_in_free_list(allocator, buddy, size))
            break;

        list_remove(allocator, buddy);
        if (buddy_offset < offset)
        {
            offset = buddy_offset;
            block = buddy;
        }
        block->size = size * 2;
    }

    block->free = 1;
    block->next = allocator->free_list;
    allocator->free_list = block;
    return 0;
}

void *allocator_alloc(Allocator *allocator, size_t size)
{
    return alloc_block(allocator, size);
}

int allocator_release(Allocator *allocator, void *block)
{
    return free_block(allocator, block);
}

void allocator_stat(const Allocator *allocator)
{
    const char *data;
    size_t offset = 0;
    size_t occupied = 0;
    size_t free_bytes = 0;
    size_t largest_free = 0;

    if (!allocator)
        return;

    data = (const char *)allocator->memory + allocator->data_offset;
    while (offset < allocator->data_size)
    {
        const Block *block = (const Block *)(data + offset);
        size_t usable = block->size - HEADER_SIZE;
        if (block->free)
        {
            free_bytes += usable;
            if (usable > largest_free)
                largest_free = usable;
        }
        else
        {
            occupied += usable;
        }
        offset += block->size;
    }

    printf("Occupied: %zu bytes\n", occupied);
    printf("Free: %zu bytes\n", free_bytes);
    printf("Largest free block: %zu bytes\n", largest_free);
}

void allocator_dump(const Allocator *allocator)
{
    const char *data;
    size_t offset = 0;

    if (!allocator)
        return;

    data = (const char *)allocator->memory + allocator->data_offset;
    puts("Memory blocks [offset | usable size]:");
    while (offset < allocator->data_size)
    {
        const Block *block = (const Block *)(data + offset);
        printf("  [%4zu | %4zu] %s\n", offset, block->size - HEADER_SIZE,
            block->free ? "free" : "occupied");
        offset += block->size;
    }
}

static int valid_date(int day, int month, int year)
{
    static const int days_in_month[] =
        { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int max_day;

    if (year < 1 || month < 1 || month > 12 || day < 1)
        return 0;
    max_day = days_in_month[month - 1];
    if (month == 2 && (year % 400 == 0 || (year % 4 == 0 && year % 100 != 0)))
        max_day = 29;
    return day <= max_day;
}

static long days_from_civil(int year, int month, int day)
{
    long era;
    unsigned year_of_era;
    unsigned day_of_year;
    unsigned day_of_era;

    year -= month <= 2;
    era = (year >= 0 ? year : year - 399) / 400;
    year_of_era = (unsigned)(year - era * 400);
    day_of_year = (153u * (unsigned)(month + (month > 2 ? -3 : 9)) + 2u) / 5u +
        (unsigned)day - 1u;
    day_of_era = year_of_era * 365u + year_of_era / 4u - year_of_era / 100u +
        day_of_year;
    return era * 146097L + (long)day_of_era - 719468L;
}

static long today_days(void)
{
    time_t now = time(NULL);
    struct tm *local = localtime(&now);
    if (!local)
        return 0;
    return days_from_civil(local->tm_year + 1900, local->tm_mon + 1,
        local->tm_mday);
}

PersonArray *person_array_create(Allocator *allocator)
{
    PersonArray *array;

    if (!allocator)
        return NULL;
    array = malloc(sizeof(*array));
    if (!array)
        return NULL;
    array->allocator = allocator;
    array->buffer = NULL;
    array->size = 0;
    array->capacity = 0;
    return array;
}

static char *copy_string(Allocator *allocator, const char *text)
{
    char *copy = alloc_block(allocator, strlen(text) + 1);
    if (copy)
        strcpy(copy, text);
    return copy;
}

int person_array_add(PersonArray *array, const char *id, const char *name,
    const char *surname, int day, int month, int year)
{
    char *id_copy;
    char *name_copy;
    char *surname_copy;
    size_t position;
    size_t i;
    long age;

    if (!array || !id || !name || !surname || !valid_date(day, month, year))
        return -1;

    if (array->size == array->capacity)
    {
        size_t new_capacity = array->capacity ? array->capacity * 2 : 4;
        Person *new_buffer = alloc_block(array->allocator,
            new_capacity * sizeof(*new_buffer));
        if (!new_buffer)
            return -1;
        if (array->buffer)
        {
            memcpy(new_buffer, array->buffer, array->size * sizeof(*new_buffer));
            free_block(array->allocator, array->buffer);
        }
        array->buffer = new_buffer;
        array->capacity = new_capacity;
    }

    id_copy = copy_string(array->allocator, id);
    name_copy = copy_string(array->allocator, name);
    surname_copy = copy_string(array->allocator, surname);
    if (!id_copy || !name_copy || !surname_copy)
    {
        if (id_copy)
            free_block(array->allocator, id_copy);
        if (name_copy)
            free_block(array->allocator, name_copy);
        if (surname_copy)
            free_block(array->allocator, surname_copy);
        return -1;
    }

    age = today_days() - days_from_civil(year, month, day);
    position = array->size;
    for (i = 0; i < array->size; ++i)
    {
        if (array->buffer[i].age_days < age)
        {
            position = i;
            break;
        }
    }

    memmove(&array->buffer[position + 1], &array->buffer[position],
        (array->size - position) * sizeof(*array->buffer));
    array->buffer[position].id = id_copy;
    array->buffer[position].name = name_copy;
    array->buffer[position].surname = surname_copy;
    array->buffer[position].day = day;
    array->buffer[position].month = month;
    array->buffer[position].year = year;
    array->buffer[position].age_days = age;
    array->size++;
    return 0;
}

void person_array_remove(PersonArray *array, const char *id)
{
    size_t i = 0;

    if (!array || !id)
        return;
    while (i < array->size)
    {
        Person *person = &array->buffer[i];
        if (strcmp(person->id, id) == 0)
        {
            free_block(array->allocator, person->id);
            free_block(array->allocator, person->name);
            free_block(array->allocator, person->surname);
            memmove(&array->buffer[i], &array->buffer[i + 1],
                (array->size - i - 1) * sizeof(*array->buffer));
            array->size--;
        }
        else
        {
            i++;
        }
    }
}

void person_array_print(const PersonArray *array)
{
    size_t i;

    if (!array)
        return;
    printf("size=%zu capacity=%zu\n", array->size, array->capacity);
    for (i = 0; i < array->size; ++i)
    {
        const Person *person = &array->buffer[i];
        printf("  %s %s %s %02d.%02d.%04d age=%ld days\n", person->id,
            person->name, person->surname, person->day, person->month,
            person->year, person->age_days);
    }
}

void person_array_destroy(PersonArray *array)
{
    size_t i;

    if (!array)
        return;
    for (i = 0; i < array->size; ++i)
    {
        free_block(array->allocator, array->buffer[i].id);
        free_block(array->allocator, array->buffer[i].name);
        free_block(array->allocator, array->buffer[i].surname);
    }
    if (array->buffer)
        free_block(array->allocator, array->buffer);
    free(array);
}
