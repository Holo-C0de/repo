#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Allocator Allocator;
typedef struct PersonArray PersonArray;

enum
{
    FIT_FIRST,
    FIT_BEST,
    FIT_WORST
};

Allocator *allocator_create(size_t size, int fit);
void allocator_destroy(Allocator *allocator);
int allocator_set_fit(Allocator *allocator, int fit);
void allocator_dump(const Allocator *allocator);

PersonArray *person_array_create(Allocator *allocator);
int person_array_add(PersonArray *array, const char *id, const char *name,
    const char *surname, int day, int month, int year);
void person_array_remove(PersonArray *array, const char *id);
void person_array_print(const PersonArray *array);
void person_array_destroy(PersonArray *array);

static int parse_fit(const char *text)
{
    if (strcmp(text, "first") == 0)
        return FIT_FIRST;
    if (strcmp(text, "best") == 0)
        return FIT_BEST;
    if (strcmp(text, "worst") == 0)
        return FIT_WORST;
    return -1;
}

static void print_commands(void)
{
    puts("Commands:");
    puts("  add <id> <name> <surname> <dd.MM.yyyy>");
    puts("  remove <id>");
    puts("  print");
    puts("  dump");
    puts("  fit <first|best|worst>");
    puts("  help");
    puts("  quit");
}

static void print_usage(const char *program)
{
    printf("Usage: %s <memory_size> <first|best|worst>\n", program);
    print_commands();
}

int main(int argc, char **argv)
{
    Allocator *allocator;
    PersonArray *people;
    char line[256];
    size_t memory_size;
    int fit;

    if (argc != 3)
    {
        print_usage(argv[0]);
        return 1;
    }

    memory_size = (size_t)strtoull(argv[1], NULL, 10);
    fit = parse_fit(argv[2]);
    if (memory_size == 0 || fit < 0)
    {
        print_usage(argv[0]);
        return 1;
    }

    allocator = allocator_create(memory_size, fit);
    if (!allocator)
    {
        puts("Could not initialize memory manager");
        return 1;
    }

    people = person_array_create(allocator);
    if (!people)
    {
        allocator_destroy(allocator);
        return 1;
    }

    puts("Interactive mode. Type help for commands.");
    for (;;)
    {
        printf("> ");
        fflush(stdout);
        if (!fgets(line, sizeof(line), stdin))
            break;
        line[strcspn(line, "\r\n")] = '\0';

        if (strncmp(line, "add ", 4) == 0)
        {
            char id[64], name[64], surname[64];
            int day, month, year;
            if (sscanf(line + 4, "%63s %63s %63s %d.%d.%d", id, name,
                    surname, &day, &month, &year) != 6)
            {
                puts("Usage: add <id> <name> <surname> <dd.MM.yyyy>");
                continue;
            }
            if (person_array_add(people, id, name, surname, day, month, year) != 0)
                puts("Could not add person");
        }
        else if (strncmp(line, "remove ", 7) == 0)
        {
            char id[64];
            if (sscanf(line + 7, "%63s", id) != 1)
            {
                puts("Usage: remove <id>");
                continue;
            }
            person_array_remove(people, id);
        }
        else if (strcmp(line, "print") == 0)
        {
            person_array_print(people);
        }
        else if (strcmp(line, "dump") == 0)
        {
            allocator_dump(allocator);
        }
        else if (strncmp(line, "fit ", 4) == 0)
        {
            int new_fit = parse_fit(line + 4);
            if (new_fit < 0 || allocator_set_fit(allocator, new_fit) != 0)
                puts("Usage: fit <first|best|worst>");
        }
        else if (strcmp(line, "help") == 0)
        {
            print_commands();
        }
        else if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0)
        {
            break;
        }
        else if (line[0] != '\0')
        {
            puts("Unknown command. Type help.");
        }
    }

    person_array_destroy(people);
    allocator_destroy(allocator);
    return 0;
}
